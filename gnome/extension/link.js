// SPDX-License-Identifier: GPL-2.0-or-later
// The connection to clip-recorder: reports go to it one at a time, and it asks for one format at a time.
import Gio from 'gi://Gio';
import GioUnix from 'gi://GioUnix';
import GLib from 'gi://GLib';
import GLibUnix from 'gi://GLibUnix';

import {Channel} from './channel.js';

const EXTENSION = Gio.DBusInterfaceInfo.new_for_xml(`<node><interface name="org.clip.Extension1">
  <method name="Read"><arg type="s" direction="in"/><arg type="h" direction="in"/><arg type="s" direction="out"/></method>
  <method name="Cancel"/>
</interface></node>`);

function closeAll(fds) {
    for (const fd of fds) {
        try {
            GLib.close(fd);
        } catch {
            // It is closed all the same.
        }
    }
}

export class Link {
    // `transfer(format, stream, cancellable, done)` pours a format of the clipboard into the stream and then calls
    // done(error or null), or never.
    constructor({watcher, transfer, version, log, retryMs}) {
        this._watcher = watcher;
        this._transfer = transfer;
        this._log = log;
        this._channel = new Channel({
            name: 'org.clip.Recorder', socket: 'extension.sock', who: 'clip-recorder', version, log, retryMs,
            theirs: {path: '/org/clip/Recorder', iface: 'org.clip.Recorder1'},
            ours: {path: '/org/clip/Extension', info: EXTENSION, object: {
                ReadAsync: (values, invocation) => this._read(values, invocation),
                CancelAsync: (_values, invocation) => {
                    this._endTransfer('cancelled');
                    invocation.return_value(null);
                },
            }},
            onWelcome: () => {
                const present = this._watcher.present();
                if (present)
                    this._report(present, this._watcher.serial);
            },
            onEnd: () => {
                this._endTransfer('cancelled');
                this._reset();
            },
        });
        this._reset();
    }

    _reset() {
        this._isUnanswered = false; // a report
        this._waiting = null; // the next one, as {change, serial}
        this._known = {serial: -1, formats: []}; // the last report that the recorder has answered
        this._running = null; // the transfer
    }

    start() {
        this._watcher.onChange = (change, serial) => this._report(change, serial);
        this._watcher.onOwner = isNew => this._ownerChanged(isNew);
        this._channel.start();
    }

    stop() {
        this._channel.stop();
    }

    get isActive() {
        return this._channel.isActive;
    }

    _report(change, serial) {
        if (!this._channel.isWelcome)
            return;
        if (this._isUnanswered) {
            const changes = change.changes + (this._waiting?.change.changes ?? 0);
            this._waiting = {change: {...change, changes}, serial};
            return;
        }
        this._isUnanswered = true;
        const {changes, present, refill, formats, programId, programName, recentIds} = change;
        this._channel.call('Changed', new GLib.Variant('(ubbasssas)', [changes, present, refill, formats, programId, programName, recentIds]), () => {
            this._isUnanswered = false;
            this._known = {serial, formats};
            const next = this._waiting;
            this._waiting = null;
            if (next)
                this._report(next.change, next.serial);
        });
    }

    // If the program goes before the end, the rest is missing. If another one copies meanwhile, it goes on delivering.
    _ownerChanged(isNew) {
        if (this._running && this._running.isCut === undefined)
            this._running.isCut = !isNew;
    }

    _read([format, handle], invocation) {
        const fds = invocation.get_message().get_unix_fd_list()?.steal_fds() ?? [];
        const answer = result => invocation.return_value(new GLib.Variant('(s)', [result]));
        let stream;
        try {
            const refusal = this._running ? 'busy'
                : this._known.serial !== this._watcher.serial || !this._known.formats.includes(format) ? 'gone' : null;
            if (refusal) {
                closeAll(fds);
                answer(refusal);
                return;
            }
            const [fd] = fds.splice(handle, 1);
            closeAll(fds.splice(0));
            if (fd === undefined)
                throw new Error('the request has none');
            fds.push(fd);
            GLibUnix.set_fd_nonblocking(fd, true); // else a full pipe would stop the whole Shell
            stream = GioUnix.OutputStream.new(fd, true);
            fds.pop();
        } catch (error) {
            closeAll(fds);
            this._log(`no pipe from clip-recorder: ${error.message}`);
            answer('failed');
            return;
        }
        const transfer = {answer, stream, cancellable: new Gio.Cancellable()};
        this._running = transfer;
        const done = this._channel.guarded(error => {
            this._close(stream);
            if (this._running === transfer)
                this._endTransfer(transfer.isCut ? 'gone' : error ? 'failed' : 'done');
        });
        try {
            this._transfer(format, stream, transfer.cancellable, done);
        } catch (error) {
            done(error);
        }
    }

    // Does not wait for the Shell, because an X11 program that does not answer cannot be cancelled there.
    _endTransfer(result) {
        const transfer = this._running;
        this._running = null;
        if (!transfer)
            return;
        transfer.answer(result);
        if (result === 'cancelled') {
            transfer.cancellable.cancel();
            this._close(transfer.stream);
        }
    }

    // While something is being written this fails, but then the end of the transfer closes the stream.
    _close(stream) {
        stream.close_async(GLib.PRIORITY_DEFAULT, null, (_stream, result) => {
            try {
                stream.close_finish(result);
            } catch {
                // The descriptor is closed all the same, or will be.
            }
        });
    }
}
