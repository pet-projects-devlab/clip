// SPDX-License-Identifier: GPL-2.0-or-later
// Tells clip-recorder that the clipboard has changed and passes on the formats it asks for. GNOME shows the clipboard
// to no ordinary program. All rules are in clip-recorder; here is neither a copy nor a decision about one.
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import System from 'system';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {Desktop} from './desktop.js';
import {Link} from './link.js';
import {runningProgram} from './process.js';
import {Watcher} from './watcher.js';

const {NORMAL, DIALOG, MODAL_DIALOG, UTILITY} = Meta.WindowType;
const {SHIFT_MASK, CONTROL_MASK, MOD1_MASK, MOD4_MASK, MOD5_MASK, SUPER_MASK} = Clutter.ModifierType;
const MODIFIERS = SHIFT_MASK | CONTROL_MASK | MOD1_MASK | MOD4_MASK | MOD5_MASK | SUPER_MASK; // not Caps Lock and Num Lock
const MARK = 'application/x-clip-entry';
const CLIPBOARD = Meta.SelectionType.SELECTION_CLIPBOARD;

export default class ClipExtension extends Extension {
    enable() {
        const log = text => console.warn(`${this.uuid}: ${text}`);
        this._selection = global.display.get_selection();
        this._tracker = Shell.WindowTracker.get_default();
        this._known = new WeakMap(); // window: {process, title}
        this._watcher = new Watcher({
            mimetypes: () => this._selection.get_mimetypes(CLIPBOARD),
            isMemory: source => source instanceof Meta.SelectionSourceMemory,
            app: () => this._activeApp(),
            now: () => GLib.get_monotonic_time(),
            log,
        });
        this._link = new Link({
            watcher: this._watcher,
            transfer: (...values) => this._transfer(...values),
            version: this.metadata['version-name'] ?? '',
            log,
        });
        this._desktop = new Desktop({
            shell: {
                display: global.display,
                activeWorkspace: () => global.workspace_manager.get_active_workspace(),
                isOrdinary: window => [NORMAL, DIALOG, MODAL_DIALOG, UTILITY].includes(window.get_window_type()),
                isX11: window => window.get_client_type() === Meta.WindowClientType.X11,
                programOf: window => {
                    const app = this._tracker.get_window_app(window);
                    return app && !app.is_window_backed() ? {id: app.get_id().replace(/\.desktop$/, ''), name: app.get_name()} : null;
                },
                classOf: window => { // or what its process runs, if the class is only its title
                    const {names, ownName} = this._look(window);
                    return ownName || names.at(-1);
                },
                grab: accelerator => this._grab(accelerator),
                release: action => this._release(action),
                isNormal: () => Main.actionMode === Shell.ActionMode.NORMAL,
                hasMark: () => this._selection.get_mimetypes(CLIPBOARD).includes(MARK),
                hasModifiers: () => (global.get_pointer()[2] & MODIFIERS) !== 0,
                // By the position of the key, as the Shell itself looks for its shortcuts.
                isTaken: (key, hasShift) => global.display.get_keybinding_action(key + 8, CONTROL_MASK | (hasShift ? SHIFT_MASK : 0)) !== Meta.KeyBindingAction.NONE,
                watch: (...values) => this._watch(...values),
                key: (code, isDown) => this._key(code, isDown),
                dropKeyboard: () => this._dropKeyboard(),
                gapMs: () => Number(GLib.getenv('CLIP_TEST_PASTE_GAP') ?? 20),
            },
            version: this.metadata['version-name'] ?? '',
            log,
        });
        this._ownerHandler = this._selection.connect('owner-changed', (_selection, type, source) => {
            if (type === CLIPBOARD)
                this._watcher.ownerChanged(source);
        });
        this._appHandler = this._tracker.connect('notify::focus-app', () => this._watcher.appChanged());
        this._watcher.start();
        this._link.start();
        this._desktop.start();
    }

    disable() {
        // Each of them also if one before has failed.
        for (const stop of [
            () => this._ownerHandler && this._selection.disconnect(this._ownerHandler),
            () => this._appHandler && this._tracker.disconnect(this._appHandler),
            () => this._desktop?.stop(),
            () => this._link?.stop(),
            () => this._watcher?.stop(),
        ]) {
            try {
                stop();
            } catch (error) {
                console.warn(`${this.uuid}: ${error?.message ?? error}`);
            }
        }
        this._ownerHandler = this._appHandler = 0;
        this._desktop = this._link = this._watcher = this._selection = this._tracker = this._known = this._keyboard = null;
    }

    // The name of a program without a desktop entry would be the title of its window, which nobody may learn. The class
    // can be the title too, as with Mono, whose programs are therefore known by their process alone.
    _activeApp() {
        const app = this._tracker.focus_app;
        if (!app)
            return null;
        const windows = app.get_windows().slice(0, 10).map(window => this._look(window));
        const windowNames = [...new Set(windows.flatMap(({names}) => names))];
        if (!app.is_window_backed())
            return {id: app.get_id(), name: app.get_name(), windowClass: null, windowNames};
        return {id: '', name: '', windowClass: windows[0]?.ownName ?? '', windowNames};
    }

    // The process is looked up once, when the window becomes active: it may close right after copying.
    _look(window) {
        const windowClass = window.get_wm_class() ?? '';
        const known = this._known.get(window) ?? {process: runningProgram(window.get_pid()), title: null};
        this._known.set(window, known);
        if (windowClass && windowClass.toLowerCase() === window.get_title()?.toLowerCase())
            known.title = windowClass; // remembered, because titles change
        const {process} = known;
        const ownName = process.isRunByMono ? process.name : known.title === windowClass ? '' : windowClass;
        return {names: process.isRunByMono ? [process.name] : [windowClass, process.name], ownName};
    }

    // Works only while neither the overview nor a menu nor a dialog of the Shell is open.
    _grab(accelerator) {
        const action = global.display.grab_accelerator(accelerator, Meta.KeyBindingFlags.IGNORE_AUTOREPEAT);
        if (action === Meta.KeyBindingAction.NONE) // somebody has it
            return 0;
        try {
            Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.NORMAL);
        } catch (error) {
            global.display.ungrab_accelerator(action);
            throw error;
        }
        return action;
    }

    _release(action) {
        try {
            global.display.ungrab_accelerator(action);
        } finally {
            Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.NONE);
        }
    }

    // The Shell asks before it hands a combination that somebody has grabbed to the window with the keyboard. So this one
    // is grabbed for a moment, and each time `mayPass` says whether it goes on to the window. Nothing else is touched.
    _watch(key, hasShift, mayPass) {
        const {display, window_manager: manager} = global;
        const action = display.grab_accelerator(`<Control>${hasShift ? '<Shift>' : ''}0x${(key + 8).toString(16)}`,
            Meta.KeyBindingFlags.IGNORE_AUTOREPEAT | Meta.KeyBindingFlags.TRIGGER_RELEASE);
        if (action === Meta.KeyBindingAction.NONE)
            return null;
        const name = Meta.external_binding_name_for_action(action);
        let handler = 0;
        const end = () => {
            try {
                this._release(action);
            } finally {
                if (handler)
                    manager.disconnect(handler);
            }
        };
        try {
            Main.wm.allowKeybinding(name, Shell.ActionMode.ALL); // else the Shell itself says yes for us
            handler = manager.connect('filter-keybinding', (_manager, binding) =>
                binding.get_name() === name && mayPass(Clutter.get_current_event()?.type() === Clutter.EventType.KEY_PRESS));
        } catch (error) {
            end();
            throw error;
        }
        return end;
    }

    _key(code, isDown) {
        this._keyboard ??= global.stage.context.get_backend().get_default_seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        this._keyboard.notify_key(GLib.get_monotonic_time(), code, isDown ? Clutter.KeyState.PRESSED : Clutter.KeyState.RELEASED);
    }

    // After a fault: the Shell releases what is still held by the keyboard when nobody needs it any more. Never with
    // run_dispose(): keys can still wait in the input thread of the Shell, which then crashes, and the session with it.
    _dropKeyboard() {
        this._keyboard = null;
        System.gc();
    }

    _transfer(format, stream, cancellable, done) {
        this._selection.transfer_async(CLIPBOARD, format, -1, stream, cancellable, (selection, result) => {
            try {
                selection.transfer_finish(result);
                done(null);
            } catch (error) {
                done(error);
            }
        });
    }
}
