// Only for the tests: lets them look into the Shell and make it fail.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Shell from 'gi://Shell';
import St from 'gi://St';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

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
        for (const object of [this._selection, this._tracker])
            this._count(object);
        for (const name of ['timeout_add', 'idle_add'])
            this._countTimers(name);
        const remove = GLib.source_remove;
        GLib.source_remove = id => {
            this._timers.delete(id);
            return remove(id);
        };
        this._notifications = [];
        Main.messageTray.connect('source-added', (_tray, source) =>
            source.connect('notification-added', (_source, each) => this._notifications.push(each)));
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
        const window = global.get_window_actors().map(actor => actor.meta_window).find(each => each.get_wm_class() === id);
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
    FailNext(name) {
        this._selection[name] = () => {
            delete this._selection[name];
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
