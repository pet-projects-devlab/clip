// Plays the recorder and `clip` for the extension: the bus name, the socket and the two sides of each interface.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {call, until} from './harness.js';

// Parsed only once, for the reason in gnome/extension/channel.js.
const RECORDER = Gio.DBusInterfaceInfo.new_for_xml(`<node><interface name="org.clip.Recorder1">
  <method name="Hello"><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="u" direction="out"/></method>
  <method name="Changed">
    <arg type="u" direction="in"/><arg type="b" direction="in"/><arg type="b" direction="in"/><arg type="as" direction="in"/>
    <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/>
  </method>
</interface></node>`);

const WINDOW = Gio.DBusInterfaceInfo.new_for_xml(`<node><interface name="org.clip.Window1">
  <method name="Hello"><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="u" direction="out"/></method>
  <method name="Pressed"><arg type="s" direction="in"/><arg type="(tisssbb)" direction="in"/></method>
  <method name="Active"><arg type="(tisssbb)" direction="in"/></method>
  <method name="Gone"><arg type="t" direction="in"/></method>
</interface></node>`);

const socketFolder = `${GLib.get_user_runtime_dir()}/clip`;

// A pipe as [reading stream, writing stream]. Both ends block, as those of a careless program do.
let pipes = 0;
export function pipe() {
    const file = Gio.File.new_for_path(`${GLib.get_user_runtime_dir()}/pipe-${GLib.uuid_string_random()}-${++pipes}`);
    GLib.spawn_sync(null, ['mkfifo', file.get_path()], null, GLib.SpawnFlags.SEARCH_PATH, null);
    const holder = file.open_readwrite(null); // else the next two would wait for each other
    const ends = [file.read(null), file.append_to(Gio.FileCreateFlags.NONE, null)];
    holder.close(null);
    file.delete(null);
    return ends;
}

// One end of a private connection: `name` on the bus, its socket, and what it offers at `path`. `theirs` are the path and
// the interface of the extension there.
class Peer {
    constructor({name, socket, info, path, theirs, interfaceNumber = 1}) {
        Object.assign(this, {busName: name, socketPath: `${socketFolder}/${socket}`, info, path, theirs, interfaceNumber});
        this.hellos = [];
        this.closed = 0;
        this.holdsBack = false; // reports are not answered
        this.unanswered = [];
    }

    listen() {
        GLib.mkdir_with_parents(socketFolder, 0o700);
        this.removeSocket();
        this.server = Gio.DBusServer.new_sync(`unix:path=${Gio.dbus_address_escape_value(this.socketPath)}`, Gio.DBusServerFlags.NONE, Gio.dbus_generate_guid(), null, null);
        this.server.connect('new-connection', (_server, connection) => {
            this.connection = connection;
            this.object = Gio.DBusExportedObject.wrapJSObject(this.info, this);
            this.object.export(connection, this.path);
            connection.connect('closed', () => ++this.closed);
            return true;
        });
        this.server.start();
    }
    removeSocket() {
        try {
            Gio.File.new_for_path(this.socketPath).delete(null);
        } catch {
            // There is none.
        }
    }
    takeName() {
        this.name = Gio.bus_own_name(Gio.BusType.SESSION, this.busName, Gio.BusNameOwnerFlags.NONE, null, null, null);
    }
    static async started(options) {
        const peer = new this(options);
        peer.listen();
        peer.takeName();
        await until(() => peer.hellos.length === 1, 'the extension says hello');
        return peer;
    }
    // As if the program had been killed.
    async stop() {
        if (this.name)
            Gio.bus_unown_name(this.name);
        this.name = 0;
        this.server.stop();
        this.removeSocket();
        if (this.connection && !this.connection.is_closed())
            await call(this.connection, 'close', 'close_finish', null);
    }

    HelloAsync([number, version], invocation) {
        this.hellos.push([number, version]);
        invocation.return_value(new GLib.Variant('(u)', [this.interfaceNumber]));
    }
    // Answers a report, or keeps it until answer().
    reported(invocation) {
        if (this.holdsBack)
            this.unanswered.push(invocation);
        else
            invocation.return_value(null);
    }
    answer() {
        this.holdsBack = false;
        for (const invocation of this.unanswered.splice(0))
            invocation.return_value(null);
    }

    // Calls a method of the extension with file descriptors and gives its result as a list.
    async ask(method, args = null, fds = []) {
        const list = Gio.UnixFDList.new_from_array(fds); // takes them over
        try {
            const [result] = await new Promise((resolve, reject) => this.connection.call_with_unix_fd_list(
                null, this.theirs.path, this.theirs.iface, method, args, null, Gio.DBusCallFlags.NONE, 30000, list, null,
                (connection, answer) => {
                    try {
                        resolve(connection.call_with_unix_fd_list_finish(answer));
                    } catch (error) {
                        reject(error);
                    }
                }));
            return result.deepUnpack();
        } finally {
            for (const fd of list.steal_fds())
                GLib.close(fd);
        }
    }
}

export class Partner extends Peer {
    constructor({interfaceNumber} = {}) {
        super({name: 'org.clip.Recorder', socket: 'extension.sock', info: RECORDER, path: '/org/clip/Recorder',
            theirs: {path: '/org/clip/Extension', iface: 'org.clip.Extension1'}, interfaceNumber});
        this.reports = []; // as objects
    }

    ChangedAsync([changes, present, refill, formats, programId, programName, recentIds], invocation) {
        this.reports.push({changes, present, refill, formats, programId, programName, recentIds});
        this.reported(invocation);
    }

    // The next report after those that were there.
    async next(before = this.reports.length, ms = 5000) {
        await until(() => this.reports.length > before, 'another report', ms);
        return this.reports.at(-1);
    }

    // Begins to read a format into a pipe; gives the promise of the result and the stream with the content.
    begin(format, spare = 0) {
        const [reading, writing] = pipe();
        const fds = [];
        for (let i = 0; i <= spare; ++i)
            fds.push(dup(writing.get_fd()));
        writing.close(null);
        return {result: this.ask('Read', new GLib.Variant('(sh)', [format, 0]), fds).then(([result]) => result), reading};
    }
    async read(format, spare = 0) {
        const {result, reading} = this.begin(format, spare);
        const memory = Gio.MemoryOutputStream.new_resizable();
        await call(memory, 'splice_async', 'splice_finish', reading, Gio.OutputStreamSpliceFlags.CLOSE_SOURCE | Gio.OutputStreamSpliceFlags.CLOSE_TARGET, 0, null);
        return {result: await result, data: memory.steal_as_bytes()};
    }
}

// The end of `clip`.
export class PlayedClip extends Peer {
    constructor({interfaceNumber} = {}) {
        super({name: 'org.clip.Clip', socket: 'window.sock', info: WINDOW, path: '/org/clip/Window',
            theirs: {path: '/org/clip/Desktop', iface: 'org.clip.Desktop1'}, interfaceNumber});
        this.said = []; // every message after the first, as {method, values}
        for (const method of ['Pressed', 'Active', 'Gone']) {
            this[`${method}Async`] = (values, invocation) => {
                this.said.push({method, values});
                this.reported(invocation);
            };
        }
    }
}

export function dup(fd) {
    const list = new Gio.UnixFDList();
    list.append(fd);
    return list.steal_fds()[0];
}

export const textOf = bytes => new TextDecoder().decode(bytes.toArray());
