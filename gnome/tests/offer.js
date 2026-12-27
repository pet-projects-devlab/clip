// Puts formats on the clipboard without a window, as a program for remote desktops does.
import Gio from 'gi://Gio';
import GioUnix from 'gi://GioUnix';
import GLib from 'gi://GLib';
import GLibUnix from 'gi://GLibUnix';

import {ask, call, sleep} from './harness.js';

const NAME = 'org.gnome.Mutter.RemoteDesktop';
const PATH = '/org/gnome/Mutter/RemoteDesktop';
const SESSION = `${NAME}.Session`;

class Session {
    // Each has a connection of its own, so that it can go like a program that ends.
    async open(options = {}) {
        this.bus = await new Promise((resolve, reject) => Gio.DBusConnection.new_for_address(
            GLib.getenv('DBUS_SESSION_BUS_ADDRESS'),
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, null, null,
            (_object, result) => {
                try {
                    resolve(Gio.DBusConnection.new_for_address_finish(result));
                } catch (error) {
                    reject(error);
                }
            }));
        this.bus.set_exit_on_close(false);
        [this.path] = await ask(this.bus, NAME, PATH, NAME, 'CreateSession');
        await this.ask('Start');
        await this.ask('EnableClipboard', new GLib.Variant('(a{sv})', [options]));
    }
    ask(method, args = null) {
        return ask(this.bus, NAME, this.path, SESSION, method, args);
    }
    async close() {
        await call(this.bus, 'close', 'close_finish', null);
    }
}

const namesOf = formats => ({'mime-types': new GLib.Variant('as', Object.keys(formats))});
const bytesOf = data => typeof data === 'string' ? new TextEncoder().encode(data) : data;

// `formats`: names with a text or bytes. `ways`: names with 'silent', which are never answered, or with 'drip', which
// give a byte every half second.
export class Offer extends Session {
    static async of(formats, ways = {}) {
        const offer = new Offer();
        offer.requests = []; // the names that somebody has asked for
        await offer.open();
        offer.bus.signal_subscribe(NAME, SESSION, 'SelectionTransfer', offer.path, null, Gio.DBusSignalFlags.NONE,
            (_bus, _sender, _path, _iface, _signal, args) => {
                const [name, serial] = args.deepUnpack();
                offer.answer(name, serial).catch(error => {
                    if (!offer.isClosed)
                        printerr(`offer.js: ${name}: ${error.message}`);
                });
            });
        await offer.set(formats, ways);
        return offer;
    }
    async set(formats, ways = {}) {
        this.formats = formats;
        this.ways = ways;
        await this.ask('SetSelection', new GLib.Variant('(a{sv})', [namesOf(formats)]));
    }
    async answer(name, serial) {
        this.requests.push(name);
        if (this.ways[name] === 'silent')
            return;
        const data = bytesOf(this.formats[name]);
        const answer = await this.ask('SelectionWrite', new GLib.Variant('(u)', [serial]));
        const fd = answer.fds[answer[0]];
        GLibUnix.set_fd_nonblocking(fd, true); // GNOME 51 gives one that would stop this whole program when it is full
        const stream = GioUnix.OutputStream.new(fd, true);
        for (let i = 0; this.ways[name] === 'drip' && !this.isClosed; ++i) {
            await call(stream, 'write_bytes_async', 'write_bytes_finish', new GLib.Bytes(data.slice(i % data.length, i % data.length + 1)), 0, null);
            await sleep(500);
        }
        await call(stream, 'splice_async', 'splice_finish', Gio.MemoryInputStream.new_from_bytes(new GLib.Bytes(data)),
            Gio.OutputStreamSpliceFlags.CLOSE_TARGET, 0, null);
        await this.ask('SelectionWriteDone', new GLib.Variant('(ub)', [serial, true]));
    }
    async close() {
        this.isClosed = true;
        await super.close();
    }
}

// Reads one format as another program would.
export async function readBack(name) {
    const session = new Session();
    await session.open();
    try {
        const answer = await session.ask('SelectionRead', new GLib.Variant('(s)', [name]));
        const memory = Gio.MemoryOutputStream.new_resizable();
        await call(memory, 'splice_async', 'splice_finish', GioUnix.InputStream.new(answer.fds[answer[0]], true),
            Gio.OutputStreamSpliceFlags.CLOSE_SOURCE | Gio.OutputStreamSpliceFlags.CLOSE_TARGET, 0, null);
        return memory.steal_as_bytes();
    } finally {
        await session.close();
    }
}
