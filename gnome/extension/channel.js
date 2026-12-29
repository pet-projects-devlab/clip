// SPDX-License-Identifier: GPL-2.0-or-later
// A private connection to one of Clip's two programs. Its name on the session bus tells only when to connect.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

// Changes only if working together would break between an older and a newer side. New methods do not change it.
const INTERFACE_NUMBER = 1;
const TRIES = 5;
const NEVER = 0x7fffffff; // a call without a time limit

export class Channel {
    // `who`: the program, for the log. `theirs`: path and interface of its object. `ours`: path, info and object, whose
    // methods are named as for Gio.DBusExportedObject. `info`: a Gio.DBusInterfaceInfo that is never given up. gjs has GLib
    // remember the methods under its address and never forget them; if another one got the same address, its methods would be
    // missing, and the memory of the Shell would be damaged. onWelcome() when the other side has the same interface, onEnd()
    // when a connection, or the attempt to make one, has ended.
    constructor({name, socket, who, theirs, ours, version, log, retryMs = 1000, onWelcome, onEnd}) {
        this._name = name;
        this._socket = socket;
        this._who = who;
        this._theirs = theirs;
        this._ours = ours;
        this._version = version;
        this._log = log;
        this._retryMs = retryMs;
        this._onWelcome = onWelcome;
        this._onEnd = onEnd;
        this._nameWatch = 0;
        this._retry = 0;
        this._cancellable = null; // of what belongs to the present program
        this._connection = null;
        this._closed = 0; // the handler of the connection's signal
        this._object = null;
        this._isWelcome = false;
    }

    start() {
        this._nameWatch = Gio.bus_watch_name(Gio.BusType.SESSION, this._name, Gio.BusNameWatcherFlags.NONE,
            this.guarded(() => {
                this._drop();
                this._connect(TRIES);
            }),
            this.guarded(() => this._drop()));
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

    get isWelcome() {
        return this._isWelcome;
    }

    // The process on the other side, 0 without a connection. The socket knows it, so nobody has to be believed.
    get pid() {
        return this._connection?.stream.get_socket().get_credentials().get_unix_pid() ?? 0;
    }

    // `answered` gets the answer; it is not called if there is none, or if the connection has ended meanwhile.
    call(method, values, answered) {
        const cancellable = this._cancellable;
        this._connection.call(null, this._theirs.path, this._theirs.iface, method, values, null, Gio.DBusCallFlags.NONE, NEVER,
            cancellable, this.guarded((connection, result) => {
                let answer;
                try {
                    answer = connection.call_finish(result);
                } catch (error) {
                    if (!cancellable.is_cancelled() && !connection.is_closed())
                        this._log(`${this._who} refused ${method}: ${error.message}`);
                    return;
                }
                if (!cancellable.is_cancelled())
                    answered(answer);
            }));
    }

    // For everything that the Shell or GLib calls: a fault here must not reach them.
    guarded(action) {
        return (...values) => {
            try {
                return action(...values);
            } catch (error) {
                this._log(`${error?.message ?? error}`);
                return undefined;
            }
        };
    }

    _connect(tries) {
        const cancellable = new Gio.Cancellable();
        this._cancellable = cancellable;
        const socket = GLib.build_filenamev([GLib.get_user_runtime_dir(), 'clip', this._socket]);
        Gio.DBusConnection.new_for_address(`unix:path=${Gio.dbus_address_escape_value(socket)}`,
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT, null, cancellable, this.guarded((_object, result) => {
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
                    this._connected(connection);
            }));
    }

    _tryAgain(tries, error) {
        this._drop();
        if (tries <= 1) {
            this._log(`no connection to ${this._who}: ${error.message}`);
            return;
        }
        this._retry = GLib.timeout_add(GLib.PRIORITY_DEFAULT, this._retryMs, this.guarded(() => {
            this._retry = 0;
            this._connect(tries - 1);
            return GLib.SOURCE_REMOVE;
        }));
    }

    _connected(connection) {
        this._connection = connection;
        this._closed = connection.connect('closed', this.guarded(() => {
            this._drop();
            this._connect(TRIES); // if the program has gone, its name goes too and ends this
        }));
        this._object = Gio.DBusExportedObject.wrapJSObject(this._ours.info, this._ours.object);
        this._object.export(connection, this._ours.path);
        this.call('Hello', new GLib.Variant('(us)', [INTERFACE_NUMBER, this._version]), answer => {
            this._isWelcome = answer.deepUnpack()[0] === INTERFACE_NUMBER;
            if (this._isWelcome)
                this._onWelcome();
        });
    }

    // Everything of the present connection, or of the one that is being made.
    _drop() {
        if (this._retry)
            GLib.source_remove(this._retry);
        this._retry = 0;
        this._isWelcome = false;
        this._onEnd(); // while it can still answer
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
    }
}
