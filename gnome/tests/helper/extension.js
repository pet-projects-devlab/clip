// Only for the tests: lets them look into the Shell and make it fail.
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';
import St from 'gi://St';
import System from 'system';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {getInputSourceManager} from 'resource:///org/gnome/shell/ui/status/keyboard.js';

const TEST = `<node><interface name="org.clip.Test1">
  <method name="SetPicture"><arg type="ay" direction="in"/></method>
  <method name="Counts"><arg type="i" direction="out"/><arg type="i" direction="out"/></method>
  <method name="FailNext"><arg type="s" direction="in"/></method>
  <method name="HideOverview"/>
  <method name="HasStarted"><arg type="b" direction="out"/></method>
  <method name="Active"><arg type="s" direction="out"/></method>
  <method name="Activate"><arg type="s" direction="in"/><arg type="b" direction="out"/></method>
  <method name="Notifications"><arg type="as" direction="out"/></method>
  <method name="ChooseNotification"/>
  <method name="ActivateInTurn"><arg type="as" direction="in"/><arg type="i" direction="in"/></method>
  <method name="ActiveTitle"><arg type="s" direction="out"/></method>
  <method name="Frame"><arg type="s" direction="in"/><arg type="(iiii)" direction="out"/></method>
  <method name="WorkArea"><arg type="i" direction="in"/><arg type="(iiii)" direction="out"/></method>
  <method name="MoveTo"><arg type="s" direction="in"/><arg type="i" direction="in"/></method>
  <method name="Minimise"><arg type="s" direction="in"/></method>
  <method name="Workspace"><arg type="i" direction="out"/></method>
  <method name="Scene"><arg type="s" direction="in"/></method>
  <method name="Key"><arg type="u" direction="in"/><arg type="b" direction="in"/></method>
  <method name="Held"><arg type="u" direction="out"/></method>
  <method name="SetGap"><arg type="s" direction="in"/></method>
  <method name="Keyboards"><arg type="i" direction="out"/></method>
  <method name="Take"><arg type="s" direction="in"/><arg type="b" direction="out"/></method>
  <method name="TakenPresses"><arg type="i" direction="out"/></method>
  <method name="GiveBack"/>
  <method name="HasAction"><arg type="u" direction="in"/><arg type="b" direction="out"/></method>
  <method name="Layout"><arg type="s" direction="in"/><arg type="b" direction="out"/></method>
  <method name="OnFocus"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="i" direction="in"/></method>
  <method name="Delay"><arg type="i" direction="in"/></method>
  <method name="Hold"><arg type="i" direction="in"/></method>
  <method name="Unasked"><arg type="b" direction="in"/></method>
  <method name="AfterV"><arg type="s" direction="in"/><arg type="i" direction="in"/></method>
  <method name="Timeline"><arg type="as" direction="out"/></method>
  <method name="ReadLate"><arg type="i" direction="in"/></method>
  <method name="ReadFilesLate"><arg type="i" direction="in"/></method>
  <method name="Told"><arg type="as" direction="out"/></method>
  <method name="ClipboardText"><arg type="s" direction="out"/></method>
</interface></node>`;

const isClips = () => new Error().stack.includes('clip@devlab.by');

export default class ClipTestHelper extends Extension {
    // The Shell switches every extension that came later off and on again when it switches one off.
    enable() {
        if (this._object)
            return;
        this._handlers = 0;
        this._timers = new Set();
        this._selection = global.display.get_selection(); // kept, or the changes below would be lost
        this._tracker = Shell.WindowTracker.get_default();
        for (const object of [this._selection, this._tracker, global.display, global.window_manager])
            this._count(object);
        for (const name of ['timeout_add', 'idle_add'])
            this._countTimers(name);
        const remove = GLib.source_remove;
        GLib.source_remove = id => {
            this._timers.delete(id);
            return remove(id);
        };
        // The keys of the user.
        const seat = global.stage.context.get_backend().get_default_seat();
        this._countKeyboards(seat);
        this._keyboard = seat.create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);
        this._taken = new Set(); // the combinations of another extension
        this._takenPresses = 0;
        global.display.connect('accelerator-activated', (_display, action) => {
            if (this._taken.has(action))
                ++this._takenPresses;
            else
                this._note('hotkey');
        });
        // What a paste is made of, each with the window that has the keyboard at that moment.
        this._timeline = [];
        for (const name of ['grab_accelerator', 'ungrab_accelerator']) {
            const real = global.display[name];
            global.display[name] = (...values) => {
                if (isClips())
                    this._note(name.split('_')[0]);
                return real.apply(global.display, values);
            };
        }
        global.display.connect('notify::focus-window', () => this._note('focus'));
        const {activate} = Meta.Window.prototype;
        const helper = this;
        Meta.Window.prototype.activate = function (...values) {
            if (isClips())
                helper._note(`activate ${this.get_id()}`);
            return activate.apply(this, values);
        };
        this._notifications = [];
        Main.messageTray.connect('source-added', (_tray, source) =>
            source.connect('notification-added', (_source, each) => this._notifications.push(each)));
        // Of ordinary programs, also those that take the place of one before.
        this._told = [];
        const daemon = Main.notificationDaemon?._fdoNotificationDaemon;
        if (daemon) {
            const notify = daemon.NotifyAsync;
            daemon.NotifyAsync = (values, invocation) => {
                this._told.push(values[3]);
                return notify.call(daemon, values, invocation);
            };
        }
        this._object = Gio.DBusExportedObject.wrapJSObject(TEST, this);
        this._object.export(Gio.DBus.session, '/org/clip/Test');
    }
    disable() {}

    _count(object) {
        const {connect, disconnect} = object;
        const ids = new Set();
        object.connect = (...values) => {
            const id = connect.apply(object, values);
            if (isClips()) {
                ids.add(id);
                ++this._handlers;
            }
            return id;
        };
        object.disconnect = id => {
            if (ids.delete(id))
                --this._handlers;
            disconnect.call(object, id);
        };
    }
    // The extension's virtual ones.
    _countKeyboards(seat) {
        this._keyboards = [];
        this._seat = seat; // kept, or the change would be lost
        const create = seat.create_virtual_device;
        seat.create_virtual_device = type => {
            const keyboard = create.call(seat, type);
            if (isClips()) {
                // What is called here must not hold the keyboard: the engine remembers functions that it has called for
                // some time, and then the keyboard would seem to be needed.
                const own = new WeakRef(keyboard);
                this._keyboards.push(own);
                keyboard.notify_key = (time, code, state) => {
                    this._note(`${state === Clutter.KeyState.PRESSED ? 'down' : 'up'} ${code}`);
                    for (let i = 0; i < (this._ahead ?? 0); ++i)
                        this._pointer.notify_relative_motion(time, 0, 0);
                    const send = Clutter.VirtualInputDevice.prototype.notify_key; // or the one of FailNext
                    if (this._delay)
                        setTimeout(each => send.call(each, time, code, state), this._delay, own.deref());
                    else
                        send.call(own.deref(), time, code, state);
                };
            }
            return keyboard;
        };
    }
    _countTimers(name) {
        const add = GLib[name];
        GLib[name] = (...values) => {
            if (!isClips())
                return add(...values);
            const action = values.pop();
            const id = add(...values, () => {
                const goesOn = action();
                if (!goesOn)
                    this._timers.delete(id);
                return goesOn;
            });
            this._timers.add(id);
            return id;
        };
    }

    SetPicture(bytes) {
        St.Clipboard.get_default().set_content(St.ClipboardType.CLIPBOARD, 'image/png', new GLib.Bytes(bytes));
    }
    Counts() {
        return [this._handlers, this._timers.size];
    }
    // Long after it answers the first call, on a busy computer. Until then no window gets the focus, and ending it crashes it.
    HasStarted() {
        return !Main.layoutManager._startingUp;
    }
    // By the class of a window, which is the id of its program.
    Active() {
        return global.display.focus_window?.get_wm_class() ?? '';
    }
    Activate(id) {
        const window = this._window(id);
        window?.activate(global.get_current_time());
        return window !== undefined;
    }
    // The first at once, each other so many milliseconds after the one before.
    ActivateInTurn(ids, ms) {
        ids.forEach((id, i) => setTimeout(() => this.Activate(id), i * ms));
    }
    // All that have come, also those that have gone.
    Notifications() {
        return this._notifications.map(each => `${each.title}\n${each.body}`);
    }
    // As a click on the newest one.
    ChooseNotification() {
        this._notifications.at(-1).activate();
    }
    // By the class of a window or by its title.
    _window(name) {
        return global.display.list_all_windows().find(each => each.get_wm_class() === name || each.get_title() === name);
    }
    ActiveTitle() {
        return global.display.focus_window?.get_title() ?? '';
    }
    Frame(name) {
        const frame = this._window(name)?.get_frame_rect();
        return frame ? [frame.x, frame.y, frame.width, frame.height] : [0, 0, 0, 0];
    }
    WorkArea(monitor) {
        const area = global.workspace_manager.get_active_workspace().get_work_area_for_monitor(monitor);
        return [area.x, area.y, area.width, area.height];
    }
    MoveTo(name, monitor) {
        this._window(name).move_to_monitor(monitor);
    }
    Minimise(name) {
        this._window(name).minimize();
    }
    Workspace() {
        return global.workspace_manager.get_active_workspace_index();
    }
    Scene(name) {
        const {quickSettings} = Main.panel.statusArea;
        const goTo = index => global.workspace_manager.get_workspace_by_index(index).activate(global.get_current_time());
        const scenes = {
            overview: () => Main.overview.show(),
            desktop: () => Main.overview.hide(),
            menu: () => quickSettings.menu.open(false),
            'menu-off': () => quickSettings.menu.close(false),
            dialog: () => Main.openRunDialog(),
            'dialog-off': () => Main.runDialog.close(),
            'next-workspace': () => goTo(1), // there is always an empty one at the end
            'first-workspace': () => goTo(0),
        };
        scenes[name]();
    }
    Key(code, isDown) {
        this._keyboard.notify_key(GLib.get_monotonic_time(), code, isDown ? Clutter.KeyState.PRESSED : Clutter.KeyState.RELEASED);
    }
    // The modifiers that the Shell takes for held down.
    Held() {
        const {SHIFT_MASK, CONTROL_MASK, MOD1_MASK, MOD4_MASK, MOD5_MASK, SUPER_MASK} = Clutter.ModifierType;
        return global.get_pointer()[2] & (SHIFT_MASK | CONTROL_MASK | MOD1_MASK | MOD4_MASK | MOD5_MASK | SUPER_MASK);
    }
    // Between the keys of a paste, in ms; empty: as in ordinary use.
    SetGap(ms) {
        if (ms)
            GLib.setenv('CLIP_TEST_PASTE_GAP', ms, true);
        else
            GLib.unsetenv('CLIP_TEST_PASTE_GAP');
    }
    // Those that somebody still has.
    async KeyboardsAsync(_values, invocation) {
        System.gc();
        const {length} = this._keyboards.filter(each => each.deref());
        await null; // what deref() has given is kept until a promise is dealt with, so the next call would find it again
        invocation.return_value(new GLib.Variant('(i)', [length]));
    }
    Take(accelerator) {
        const action = global.display.grab_accelerator(accelerator, Meta.KeyBindingFlags.IGNORE_AUTOREPEAT);
        if (action === Meta.KeyBindingAction.NONE)
            return false;
        Main.wm.allowKeybinding(Meta.external_binding_name_for_action(action), Shell.ActionMode.ALL);
        this._taken.add(action);
        return true;
    }
    TakenPresses() {
        return this._takenPresses;
    }
    GiveBack() {
        for (const action of this._taken)
            global.display.ungrab_accelerator(action);
        this._taken.clear();
    }
    // Whether Ctrl+Alt with this key is anybody's shortcut.
    HasAction(code) {
        const {CONTROL_MASK, MOD1_MASK} = Clutter.ModifierType;
        return global.display.get_keybinding_action(code + 8, CONTROL_MASK | MOD1_MASK) !== Meta.KeyBindingAction.NONE;
    }
    // Switches to one of the keyboard layouts of the settings. False as long as the Shell does not know it yet.
    Layout(name) {
        const manager = getInputSourceManager();
        const source = Object.values(manager.inputSources).find(each => each.id === name);
        source?.activate(false);
        return source !== undefined && manager.currentSource === source;
    }
    // The keys of the extension reach the Shell so many ms later, as on a busy computer.
    Delay(ms) {
        this._delay = ms;
    }
    // So many events of a mouse wait before each key of the extension, in the part of the Shell that deals with them.
    Hold(events) {
        this._pointer ??= this._seat.create_virtual_device(Clutter.InputDeviceType.POINTER_DEVICE);
        this._ahead = events;
    }
    // The Shell does not ask the extension about its combination, and hands it to the window.
    Unasked(isSo) {
        const {wm} = Main;
        this._allow ??= wm.allowKeybinding;
        wm.allowKeybinding = isSo ? () => {} : this._allow;
    }
    // So many ms after the next V or Insert of the extension this window gets the keyboard, or the overview opens.
    AfterV(name, ms) {
        this._afterV = () => setTimeout(() => name === 'overview' ? this.Scene(name) : this.Activate(name), ms);
    }
    _note(what) {
        if (what === 'down 47' || what === 'down 110') {
            this._afterV?.();
            this._afterV = null;
        }
        const window = global.display.focus_window;
        const ms = GLib.get_monotonic_time() / 1000 % 1e6;
        this._timeline.push(`${ms.toFixed(1)} ${what} in ${window?.get_id() ?? 0} (${window?.get_title() ?? ''})`);
    }
    // Since the last call.
    Timeline() {
        return this._timeline.splice(0);
    }
    Told() {
        return this._told;
    }
    // So many ms after this window has got the keyboard for the next time: another one becomes active, or another program copies.
    OnFocus(name, what, value, ms) {
        const handler = global.display.connect('notify::focus-window', () => {
            if (!global.display.focus_window || global.display.focus_window !== this._window(name))
                return;
            global.display.disconnect(handler);
            setTimeout(() => {
                if (what === 'activate')
                    this.Activate(value);
                else
                    St.Clipboard.get_default().set_text(St.ClipboardType.CLIPBOARD, value);
            }, ms);
        });
    }
    // As a clipboard manager: reads what is copied, so many ms after each change; 0: not any more.
    ReadLate(ms) {
        this._readLate(ms, () => St.Clipboard.get_default().get_text(St.ClipboardType.CLIPBOARD, () => {}));
    }
    // As the icons on Ubuntu's desktop do.
    ReadFilesLate(ms) {
        this._readLate(ms, () => St.Clipboard.get_default().get_content(St.ClipboardType.CLIPBOARD, 'text/uri-list', () => {}));
    }
    _readLate(ms, read) {
        if (this._reader)
            this._selection.disconnect(this._reader);
        this._reader = ms ? this._selection.connect('owner-changed', (_selection, type, source) => {
            if (type === Meta.SelectionType.SELECTION_CLIPBOARD && source)
                setTimeout(read, ms);
        }) : 0;
    }
    ClipboardTextAsync(_values, invocation) {
        St.Clipboard.get_default().get_text(St.ClipboardType.CLIPBOARD, (_clipboard, text) =>
            invocation.return_value(new GLib.Variant('(s)', [text ?? ''])));
    }
    // The next call of this function of the Shell by the extension throws.
    FailNext(name) {
        const object = [this._selection, global.display, Main.wm, this._seat, Meta.Window.prototype, Clutter.VirtualInputDevice.prototype]
            .find(each => typeof each[name] === 'function');
        const real = object[name];
        object[name] = function (...values) {
            if (!isClips())
                return real.apply(this, values);
            object[name] = real;
            throw new Error(`${name} fails for the test`);
        };
    }
    // Also right after the start, when the Shell is still about to show it.
    HideOverviewAsync(_values, invocation) {
        const timer = setInterval(() => {
            if (Main.layoutManager._startingUp)
                return;
            if (Main.overview.visible) {
                Main.overview.hide();
                return;
            }
            clearInterval(timer);
            invocation.return_value(null);
        }, 50);
    }
}
