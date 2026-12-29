// SPDX-License-Identifier: GPL-2.0-or-later
// Decides what a change of the clipboard is. Knows the Shell only by the functions it is given.
import GLib from 'gi://GLib';

const MAX_FORMATS = 100;
const MAX_FORMAT_LENGTH = 200;
// Formats that say how to treat the content. They reach the recorder however many others there are.
const MARKS = ['x-kde-passwordManagerHint', 'application/x-clip-entry', 'application/x-kde-onlyReplaceEmpty', 'application/x-kde-syncselection'];
const RECENT = 500_000; // microseconds

// Only what can be sent over D-Bus.
function namesFrom(formats) {
    const names = new Set();
    for (const name of formats) {
        if (names.size >= MAX_FORMATS && !MARKS.includes(name))
            continue;
        if (typeof name === 'string' && name.length > 0 && name.length <= MAX_FORMAT_LENGTH && name.isWellFormed() && !name.includes('\0'))
            names.add(name);
    }
    return [...names];
}

export function textFrom(value) {
    return typeof value === 'string' ? value.toWellFormed().replaceAll('\0', '') : '';
}

export class Watcher {
    // `shell` has mimetypes(), isMemory(source), now() in microseconds, log(text), and app(): the active program as
    // {id, name, windowClass, windowNames}, windowClass null if the program has a desktop entry, empty if it has no name of
    // its own; or null. windowNames are what its windows call themselves and what their processes run: the entry can have
    // another id, as with an AppImage. They go to recentIds only.
    constructor(shell) {
        this._shell = shell;
        this._active = null; // {id, name, ids}
        this._recent = []; // {id, until}: programs that were active
        this._changes = 0; // since the last report
        this._isGone = false; // the owner, in this turn of the main loop
        this._kind = null; // of the present content: {refill, programId, programName, recentIds}
        this._timer = 0;
        this.serial = 0; // of the present content
        this.onChange = () => {}; // with a change
        this.onOwner = () => {}; // at once, with whether there is a new one
    }

    // Looks at what is there already. The Shell does not say whose it is, but what it offers again itself always has
    // exactly one format.
    start() {
        this.appChanged();
        this._guarded(() => {
            this._kind = this._made(namesFrom(this._shell.mimetypes()).length === 1);
        });
    }

    stop() {
        this.onChange = () => {};
        this.onOwner = () => {};
        if (this._timer)
            GLib.source_remove(this._timer);
        this._timer = 0;
        this._recent = [];
    }

    get hasTimers() {
        return this._timer !== 0;
    }

    get remembered() {
        return this._recent.length;
    }

    appChanged() {
        this._guarded(() => {
            const now = this._shell.now();
            const before = this._active;
            this._active = null; // unless the next line succeeds
            const active = this._program();
            if (before && before.ids.join('\0') !== active?.ids.join('\0'))
                this._recent.push(...before.ids.map(id => ({id, until: now})));
            this._active = active;
            this._recent = this._recent.filter(({until}) => now - until <= RECENT);
        });
    }

    // To be called inside the handler of the signal: later another program may be active.
    ownerChanged(source) {
        ++this.serial;
        this._guarded(() => this.onOwner(source !== null));
        this._guarded(() => {
            if (!this._timer) {
                this._timer = GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
                    this._timer = 0;
                    this._guarded(() => this._report());
                    return GLib.SOURCE_REMOVE;
                });
            }
            if (source === null) {
                this._isGone = true;
                this._kind = this._made(false);
                return;
            }
            // A new content after a program has gone and before anything else could happen is the Shell's copy of the old one.
            const isMemory = this._shell.isMemory(source);
            const refill = isMemory && this._isGone;
            this._isGone = false;
            ++this._changes;
            this._kind = this._made(refill);
            if (refill)
                return;
            const now = this._shell.now();
            const recent = this._recent.filter(({until}) => now - until < RECENT).map(({id}) => id);
            this._kind.recentIds = [...new Set(recent)];
            const program = this._program();
            for (const id of program?.ids ?? []) {
                if (!this._kind.recentIds.includes(id))
                    this._kind.recentIds.push(id);
            }
            if (program && !isMemory) {
                this._kind.programId = program.id;
                this._kind.programName = program.name;
            }
        });
    }

    // The content as it is told to a recorder that has just come; null if there is none.
    present() {
        const formats = namesFrom(this._shell.mimetypes());
        return formats.length === 0 ? null : {...this._made(this._kind?.refill ?? true), changes: 1, present: true, formats};
    }

    _made(refill) {
        return {refill, programId: '', programName: '', recentIds: []};
    }

    _program() {
        const app = this._shell.app();
        if (!app)
            return null;
        const id = textFrom(app.windowClass ?? app.id?.replace(/\.desktop$/, ''));
        const ids = new Set([id, ...(app.windowNames ?? []).map(textFrom)].filter(name => name));
        return ids.size > 0 ? {id, name: textFrom(app.windowClass ?? app.name), ids: [...ids]} : null;
    }

    _report() {
        const formats = namesFrom(this._shell.mimetypes()); // if this fails, the changes count for the next report
        const changes = this._changes + (this._isGone ? 1 : 0);
        this._changes = 0;
        this._isGone = false;
        this.onChange({changes, present: false, ...this._kind, formats}, this.serial);
    }

    _guarded(action) {
        try {
            action();
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
        }
    }
}
