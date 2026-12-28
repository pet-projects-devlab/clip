// SPDX-License-Identifier: GPL-2.0-or-later
// The connection to `clip` itself, for its hotkeys, its windows and pasting. All rules are in `clip`.
import GLib from 'gi://GLib';

import {Channel} from './channel.js';
import {PasteSequence} from './paste.js';
import {textFrom} from './watcher.js';

const WINDOW = '(tisssbb)'; // number, process, program id, its name, window class, hidden from the taskbar, X11
const NO_WINDOW = [0, 0, '', '', '', false, false];
const SHOW_MS = 2000; // for a window to appear
const CHOICE = 3_000_000; // microseconds in which a choice of the user counts

const DESKTOP = `<node><interface name="org.clip.Desktop1">
  <method name="Grab"><arg type="a(ss)" direction="in"/><arg type="as" direction="out"/></method>
  <method name="Show"><arg type="s" direction="in"/><arg type="b" direction="in"/><arg type="b" direction="out"/></method>
  <method name="Paste">
    <arg type="t" direction="in"/><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="out"/><arg type="x" direction="out"/>
  </method>
  <method name="Cancel"/>
  <method name="ActiveWindow"><arg type="${WINDOW}" direction="out"/></method>
</interface></node>`;

export class Desktop {
    // `shell` has display, activeWorkspace(), isOrdinary(window), isX11(window), programOf(window) as {id, name} or null,
    // grab(accelerator), which gives a number or 0 if the combination is taken, release(number), and for the keys isNormal(),
    // hasMark(), hasModifiers(), isTaken(key, hasShift), key(code, isDown), dropKeyboard() and gapMs().
    constructor({shell, version, log, retryMs}) {
        this._shell = shell;
        this._log = log;
        this._channel = new Channel({
            name: 'org.clip.Clip', socket: 'window.sock', who: 'clip', version, log, retryMs,
            theirs: {path: '/org/clip/Window', iface: 'org.clip.Window1'},
            ours: {path: '/org/clip/Desktop', xml: DESKTOP, object: {
                GrabAsync: this._method('(as)', ([keys], answer) => answer(this._grab(keys))),
                ShowAsync: this._method('(b)', ([title, isCentred], answer) => this._show(title, isCentred, answer)),
                PasteAsync: this._method('(sx)', ([window, keys, msLeft], answer) => this._sequence.paste(window, keys, msLeft, answer)),
                CancelAsync: this._method('()', (_values, answer) => {
                    this._sequence.cancel();
                    answer();
                }),
                ActiveWindowAsync: this._method(`(${WINDOW})`, (_values, answer) => answer(this._active())),
            }},
            onWelcome: () => this._begin(),
            onEnd: () => this._end(),
        });
        this._handlers = []; // of the display, while `clip` is connected
        this._grabs = new Map(); // from the numbers to the words of `clip`
        this._isPressUnanswered = false;
        this._reported = new Map(); // from the numbers of windows to {window, handlers}
        this._isReportUnanswered = false;
        this._waiting = []; // reports, as {method, number, values}
        this._showing = null; // ends the Show that runs
        this._isOwnActive = false; // a window of `clip`
        this._ownUntil = -Infinity; // it was, until this time
        const now = () => GLib.get_monotonic_time();
        const {isNormal, hasMark, hasModifiers, isTaken, watch, key, dropKeyboard, gapMs, display} = shell;
        const windowOf = number => display.list_all_windows().find(each => each.get_id() === number);
        this._sequence = new PasteSequence({
            isNormal, hasMark, hasModifiers, isTaken, watch, key, dropKeyboard, gapMs, now, log,
            later: (ms, action) => {
                const timer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
                    action();
                    return GLib.SOURCE_REMOVE;
                });
                return () => GLib.source_remove(timer);
            },
            isAllowed: () => this._isOwnActive || now() - this._ownUntil <= CHOICE,
            needsActivation: () => !display.focus_window || this._isOwn(display.focus_window),
            activate: number => {
                const window = windowOf(number);
                window?.activate(display.get_current_time_roundtrip());
                return window !== undefined;
            },
            isActive: number => display.focus_window?.get_id() === number,
            isX11: number => {
                const window = windowOf(number);
                return window !== undefined && shell.isX11(window);
            },
        });
    }

    start() {
        this._channel.start();
    }

    stop() {
        try {
            this._sequence.stop(); // releases its keys as long as there is a keyboard
        } finally {
            try {
                this._channel.stop();
            } finally {
                this._shell.dropKeyboard();
            }
        }
    }

    _isOwn(window) {
        const {pid} = this._channel;
        return pid > 0 && window?.get_pid() === pid;
    }

    _method(type, action) {
        return (values, invocation) => {
            try {
                action(values, (...results) => invocation.return_value(new GLib.Variant(type, results)));
            } catch (error) {
                this._log(`${error?.message ?? error}`);
                invocation.return_dbus_error('org.clip.Error.Failed', 'a function of GNOME Shell has failed');
            }
        };
    }

    _begin() {
        const {display} = this._shell;
        this._handlers = [
            display.connect('accelerator-activated', this._channel.guarded((_display, action) => this._pressed(action))),
            display.connect('notify::focus-window', this._channel.guarded(() => this._focusChanged())),
        ];
        this._isOwnActive = this._isOwn(display.focus_window);
        this._report('Active', 0, [this._active()]);
    }

    _focusChanged() {
        this._sequence.focusChanged();
        const isOwn = this._isOwn(this._shell.display.focus_window);
        if (this._isOwnActive && !isOwn)
            this._ownUntil = GLib.get_monotonic_time();
        this._isOwnActive = isOwn;
        this._report('Active', 0, [this._active()]);
    }

    _end() {
        this._sequence.cancel();
        this._isOwnActive = false;
        this._ownUntil = -Infinity;
        for (const handler of this._handlers.splice(0))
            this._shell.display.disconnect(handler);
        this._showing?.(false);
        this._giveBack();
        this._isPressUnanswered = false;
        for (const number of [...this._reported.keys()])
            this._forget(number);
        this._isReportUnanswered = false;
        this._waiting = [];
    }

    // Replaces all combinations. Answers with the words of those that nobody else has.
    _grab(keys) {
        this._giveBack();
        for (const [word, accelerator] of keys) {
            const action = this._channel.guarded(() => this._shell.grab(accelerator))();
            if (action)
                this._grabs.set(action, word);
        }
        return [...this._grabs.values()];
    }

    _giveBack() {
        for (const action of this._grabs.keys())
            this._channel.guarded(() => this._shell.release(action))();
        this._grabs.clear();
    }

    _pressed(action) {
        if (!this._grabs.has(action) || this._isPressUnanswered)
            return;
        this._isPressUnanswered = true;
        this._channel.call('Pressed', new GLib.Variant(`(s${WINDOW})`, [this._grabs.get(action), this._active()]), () => {
            this._isPressUnanswered = false;
        });
    }

    // The window with the keyboard, as it is sent. Never its title. From now on `clip` is told when it goes.
    _active() {
        const window = this._shell.display.focus_window;
        if (!window || !this._shell.isOrdinary(window))
            return NO_WINDOW;
        const number = window.get_id();
        if (!this._reported.has(number)) {
            const gone = this._channel.guarded(() => {
                this._forget(number);
                this._report('Gone', number, [number]);
            });
            this._reported.set(number, {window, handlers: [
                window.connect('unmanaged', gone),
                window.connect('notify::minimized', this._channel.guarded(() => window.minimized && gone())),
            ]});
        }
        const program = this._shell.programOf(window);
        return [number, window.get_pid(), textFrom(program?.id), textFrom(program?.name), textFrom(this._shell.classOf(window)),
            window.is_skip_taskbar(), this._shell.isX11(window)];
    }

    _forget(number) {
        const {window, handlers} = this._reported.get(number);
        this._reported.delete(number);
        for (const handler of handlers)
            window.disconnect(handler);
    }

    // One after the other. While `clip` does not answer, only the newest of each kind waits, so nothing piles up here.
    _report(method, number, values) {
        this._waiting = this._waiting.filter(each => each.method !== method || each.number !== number);
        this._waiting.push({method, number, values});
        this._sendNext();
    }

    _sendNext() {
        if (this._isReportUnanswered || this._waiting.length === 0)
            return;
        this._isReportUnanswered = true;
        const {method, values} = this._waiting.shift();
        this._channel.call(method, new GLib.Variant(method === 'Gone' ? '(t)' : `(${WINDOW})`, values), () => {
            this._isReportUnanswered = false;
            this._sendNext();
        });
    }

    // Brings a window of the asking process to the user, also one that is just being opened.
    _show(title, isCentred, answer) {
        this._showing?.(false);
        const {display} = this._shell;
        const pid = this._channel.pid;
        const isOurs = window => window.get_pid() === pid && window.get_title() === title;
        const active = display.focus_window?.get_monitor() ?? -1;
        const monitor = active >= 0 ? active : display.get_current_monitor();

        const handlers = [];
        let timer = 0;
        const clear = () => {
            for (const [object, handler] of handlers.splice(0))
                object.disconnect(handler);
            if (timer)
                GLib.source_remove(timer);
            timer = 0;
        };
        const finish = isShown => {
            if (this._showing !== finish)
                return;
            this._showing = null;
            clear();
            answer(isShown);
        };
        this._showing = finish;
        // A fault or the end of the time ends it, too.
        const guarded = action => (...values) => {
            try {
                action(...values);
            } catch (error) {
                this._log(`${error?.message ?? error}`);
                finish(false);
            }
        };

        const take = guarded(window => {
            clear();
            const workspace = this._shell.activeWorkspace();
            if (!window.located_on_workspace(workspace))
                window.change_workspace(workspace);
            if (isCentred) {
                const frame = window.get_frame_rect();
                const area = window.get_work_area_for_monitor(monitor);
                // A window that is too large begins where the area does.
                const middle = (start, all, size) => start + Math.max(0, all - size >> 1);
                window.move_frame(true, middle(area.x, area.width, frame.width), middle(area.y, area.height, frame.height));
            }
            handlers.push([window, window.connect('unmanaged', guarded(() => finish(false)))]);
            // Inside the signal `shown` the window has no place in the stack yet, and Mutter complains.
            timer = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
                timer = 0;
                guarded(() => {
                    window.activate(display.get_current_time_roundtrip());
                    finish(true);
                })();
                return GLib.SOURCE_REMOVE;
            });
        });
        const watch = window => handlers.push([window, window.connect('shown', () => isOurs(window) && take(window))]);

        guarded(() => {
            const own = display.list_all_windows().filter(window => window.get_pid() === pid);
            // Hidden is a minimised window, too, and one on another workspace. They will never be shown by themselves.
            const there = own.find(window => isOurs(window) &&
                (!window.is_hidden() || window.minimized || !window.located_on_workspace(this._shell.activeWorkspace())));
            if (there) {
                take(there);
                return;
            }
            own.forEach(watch);
            handlers.push([display, display.connect('window-created', guarded((_display, window) => {
                if (window.get_pid() === pid)
                    watch(window);
            }))]);
            timer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SHOW_MS, () => {
                timer = 0;
                finish(false);
                return GLib.SOURCE_REMOVE;
            });
        })();
    }
}
