// SPDX-License-Identifier: GPL-2.0-or-later
// Tells clip-recorder that the clipboard has changed and passes on the formats it asks for. GNOME shows the clipboard
// to no ordinary program. All rules are in clip-recorder; here is neither a copy nor a decision about one.
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import Shell from 'gi://Shell';

import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

import {Link} from './link.js';
import {runningProgram} from './process.js';
import {Watcher} from './watcher.js';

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
        this._ownerHandler = this._selection.connect('owner-changed', (_selection, type, source) => {
            if (type === CLIPBOARD)
                this._watcher.ownerChanged(source);
        });
        this._appHandler = this._tracker.connect('notify::focus-app', () => this._watcher.appChanged());
        this._watcher.start();
        this._link.start();
    }

    disable() {
        if (this._ownerHandler)
            this._selection.disconnect(this._ownerHandler);
        if (this._appHandler)
            this._tracker.disconnect(this._appHandler);
        this._ownerHandler = this._appHandler = 0;
        this._link?.stop();
        this._watcher?.stop();
        this._link = this._watcher = this._selection = this._tracker = this._known = null;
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
