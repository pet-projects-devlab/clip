// SPDX-License-Identifier: GPL-2.0-or-later
// Tells clip-recorder that the clipboard has changed and passes on the formats it asks for. GNOME shows the clipboard
// to no ordinary program. All rules are in clip-recorder; here is neither a copy nor a decision about one.
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

import {Desktop} from './desktop.js';
import {Link} from './link.js';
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
                grab: accelerator => this._grab(accelerator),
                release: action => this._release(action),
                isNormal: () => Main.actionMode === Shell.ActionMode.NORMAL,
                hasMark: () => this._selection.get_mimetypes(CLIPBOARD).includes(MARK),
                hasModifiers: () => (global.get_pointer()[2] & MODIFIERS) !== 0,
                // By the position of the key, as the Shell itself looks for its shortcuts.
                isTaken: (key, hasShift) => global.display.get_keybinding_action(key + 8, CONTROL_MASK | (hasShift ? SHIFT_MASK : 0)) !== Meta.KeyBindingAction.NONE,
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
        if (this._ownerHandler)
            this._selection.disconnect(this._ownerHandler);
        if (this._appHandler)
            this._tracker.disconnect(this._appHandler);
        this._ownerHandler = this._appHandler = 0;
        this._desktop?.stop();
        this._link?.stop();
        this._watcher?.stop();
        this._desktop = this._link = this._watcher = this._selection = this._tracker = null;
    }

    // The name of a program without a desktop entry would be the title of its window, which nobody may learn.
    _activeApp() {
        const app = this._tracker.focus_app;
        if (!app)
            return null;
        if (!app.is_window_backed())
            return {id: app.get_id(), name: app.get_name(), windowClass: null};
        return {id: '', name: '', windowClass: app.get_windows()[0]?.get_wm_class() ?? ''};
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
        global.display.ungrab_accelerator(action);
        Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.NONE);
    }

    _key(code, isDown) {
        this._keyboard ??= global.stage.context.get_backend().get_default_seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        this._keyboard.notify_key(GLib.get_monotonic_time(), code, isDown ? Clutter.KeyState.PRESSED : Clutter.KeyState.RELEASED);
    }

    // The Shell releases what is still held by it.
    _dropKeyboard() {
        this._keyboard?.run_dispose();
        this._keyboard = null;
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
