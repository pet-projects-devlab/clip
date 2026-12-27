// SPDX-License-Identifier: GPL-2.0-or-later
// The connection to clip-recorder: reports go to it one at a time, and it asks for one format at a time.
import Gio from 'gi://Gio';
import GioUnix from 'gi://GioUnix';
import GLib from 'gi://GLib';
import GLibUnix from 'gi://GLibUnix';

const NAME = 'org.clip.Recorder';
const PATH = '/org/clip/Recorder';
const INTERFACE = 'org.clip.Recorder1';
// Changes only if recording between an older and a newer side would break. New methods do not change it.
const INTERFACE_NUMBER = 1;
const TRIES = 5;
const NEVER = 0x7fffffff; // a call without a time limit

const EXTENSION = `<node><interface name="org.clip.Extension1">
  <method name="Read"><arg type="s" direction="in"/><arg type="h" direction="in"/><arg type="s" direction="out"/></method>
  <method name="Cancel"/>
</interface></node>`;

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
    constructor({watcher, transfer, version, log, retryMs = 1000}) {
        this._watcher = watcher;
        this._transfer = transfer;
        this._version = version;
        this._log = log;
        this._retryMs = retryMs;
        this._nameWatch = 0;
        this._retry = 0;
        this._cancellable = null; // of what belongs to the present recorder
        this._connection = null;
        this._closed = 0; // the handler of the connection's signal
        this._object = null;
        this._reset();
    }

    _reset() {
        this._isWelcome = false; // the recorder has the same interface
        this._isUnanswered = false; // a report
        this._waiting = null; // the next one, as {change, serial}
        this._known = {serial: -1, formats: []}; // the last report that the recorder has answered
        this._running = null; // the transfer
    }

    start() {
        this._watcher.onChange = (change, serial) => this._report(change, serial);
        this._watcher.onOwner = isNew => this._ownerChanged(isNew);
        this._nameWatch = Gio.bus_watch_name(Gio.BusType.SESSION, NAME, Gio.BusNameWatcherFlags.NONE,
            this._guarded(() => {
                this._drop();
                this._connect(TRIES);
            }),
            this._guarded(() => this._drop()));
    }

    stop() {
        if (this._nameWatch)
            Gio.bus_unwatch_name(this._nameWatch);
        this._nameWatch = 0;
        this._drop();
    }

    get isActive() {
        return this._nameWatch !== 0 || this._retry !== 0 || this._connection !== null || this._cancellable !== null;
    }

    _connect(tries) {
        const cancellable = new Gio.Cancellable();
        this._cancellable = cancellable;
        const socket = GLib.build_filenamev([GLib.get_user_runtime_dir(), 'clip', 'extension.sock']);
        Gio.DBusConnection.new_for_address(`unix:path=${Gio.dbus_address_escape_value(socket)}`,
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT, null, cancellable, this._guarded((_object, result) => {
                let connection;
                try {
                    connection = Gio.DBusConnection.new_for_address_finish(result);
                } catch (error) {
                    if (!cancellable.is_cancelled())
                        this._tryAgain(tries, error);
                    return;
                }
                if (cancellable.is_cancelled())
                    connection.close(null, null);
                else
                    this._connected(connection, cancellable);
            }));
    }

    _tryAgain(tries, error) {
        this._drop();
        if (tries <= 1) {
            this._log(`no connection to clip-recorder: ${error.message}`);
            return;
        }
        this._retry = GLib.timeout_add(GLib.PRIORITY_DEFAULT, this._retryMs, this._guarded(() => {
            this._retry = 0;
            this._connect(tries - 1);
            return GLib.SOURCE_REMOVE;
        }));
    }

    _connected(connection, cancellable) {
        this._connection = connection;
        this._closed = connection.connect('closed', this._guarded(() => {
            this._drop();
            this._connect(TRIES); // if the recorder has gone, its name goes too and ends this
        }));
        this._object = Gio.DBusExportedObject.wrapJSObject(EXTENSION, {
            ReadAsync: (values, invocation) => this._read(values, invocation),
            CancelAsync: (_values, invocation) => {
                this._endTransfer('cancelled');
                invocation.return_value(null);
            },
        });
        this._object.export(connection, '/org/clip/Extension');
        this._call('Hello', new GLib.Variant('(us)', [INTERFACE_NUMBER, this._version]), cancellable, answer => {
            this._isWelcome = answer.deepUnpack()[0] === INTERFACE_NUMBER;
            if (!this._isWelcome)
                return;
            const present = this._watcher.present();
            if (present)
                this._report(present, this._watcher.serial);
        });
    }

    // Everything of the present connection, or of the one that is being made.
    _drop() {
        if (this._retry)
            GLib.source_remove(this._retry);
        this._retry = 0;
        this._endTransfer('cancelled');
        this._cancellable?.cancel();
        this._cancellable = null;
        const connection = this._connection;
        this._connection = null;
        if (connection) {
            connection.disconnect(this._closed);
            this._object.unexport();
            this._object = null;
            if (!connection.is_closed())
                connection.close(null, null); // without waiting for what is still to be sent
        }
        this._reset();
    }

    _call(method, values, cancellable, answered) {
        this._connection.call(null, PATH, INTERFACE, method, values, null, Gio.DBusCallFlags.NONE, NEVER, cancellable,
            this._guarded((connection, result) => {
                let answer;
                try {
                    answer = connection.call_finish(result);
                } catch (error) {
                    if (!cancellable.is_cancelled() && !connection.is_closed())
                        this._log(`clip-recorder refused ${method}: ${error.message}`);
                    return;
                }
                if (!cancellable.is_cancelled())
                    answered(answer);
            }));
    }

    _report(change, serial) {
        if (!this._isWelcome)
            return;
        if (this._isUnanswered) {
            const changes = change.changes + (this._waiting?.change.changes ?? 0);
            this._waiting = {change: {...change, changes}, serial};
            return;
        }
        this._isUnanswered = true;
        const {changes, present, refill, formats, programId, programName, recentIds} = change;
        this._call('Changed', new GLib.Variant('(ubbasssas)', [changes, present, refill, formats, programId, programName, recentIds]),
            this._cancellable, () => {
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
        const done = this._guarded(error => {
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

    // For everything that the Shell or GLib calls: a fault here must not reach them.
    _guarded(action) {
        return (...values) => {
            try {
                return action(...values);
            } catch (error) {
                this._log(`${error?.message ?? error}`);
                return undefined;
            }
        };
    }
}
