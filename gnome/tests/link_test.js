// The connection between extension and recorder, without a Shell: the test plays both of its neighbours.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {Channel} from '../extension/channel.js';
import {Desktop} from '../extension/desktop.js';
import {Link} from '../extension/link.js';
import {Watcher} from '../extension/watcher.js';
import {call, check, equal, run, sleep, test, until} from './harness.js';
import {Partner, PlayedClip, textOf} from './partner.js';

const openFiles = () => {
    let count = 0;
    const files = Gio.File.new_for_path('/proc/self/fd').enumerate_children('standard::name', 0, null);
    while (files.next_file(null))
        ++count;
    files.close(null);
    return count;
};

// The extension with a clipboard that the test fills.
class Extension {
    constructor() {
        this.content = {'text/plain': 'first', 'text/html': '<b>first</b>'};
        this.logged = [];
        this.log = text => this.logged.push(text);
        this.watcher = new Watcher({
            mimetypes: () => Object.keys(this.content),
            isMemory: source => source.isMemory,
            app: () => null,
            now: () => GLib.get_monotonic_time(),
            log: this.log,
        });
        this.transfer = async (format, stream, cancellable) => {
            const data = this.content[format];
            if (data === 'silent') // as an X11 program that never answers: also cancelling brings nothing
                await new Promise(() => {});
            if (data === 'failing')
                throw new Error('the program has failed');
            if (data === 'drip') {
                for (;;) {
                    await call(stream, 'write_bytes_async', 'write_bytes_finish', new GLib.Bytes(new TextEncoder().encode('x')), 0, cancellable);
                    await sleep(100);
                }
            }
            await call(stream, 'splice_async', 'splice_finish', Gio.MemoryInputStream.new_from_bytes(new GLib.Bytes(new TextEncoder().encode(data))),
                Gio.OutputStreamSpliceFlags.NONE, 0, cancellable);
        };
        this.link = new Link({
            watcher: this.watcher,
            transfer: (format, stream, cancellable, done) => this.transfer(format, stream, cancellable).then(() => done(null), done),
            version: '1.2.3', log: this.log, retryMs: 50,
        });
        this.watcher.start();
        this.link.start();
    }
    copy(content) {
        this.content = content;
        this.watcher.ownerChanged({isMemory: false});
    }
    stop() {
        this.link.stop();
        this.watcher.stop();
    }
}

async function together(body, options) {
    const extension = new Extension();
    const partner = await Partner.started(options);
    try {
        await body(extension, partner);
    } finally {
        extension.stop();
        await partner.stop();
    }
}

test('Extension connects and reports', () => together(async (extension, partner) => {
    equal(partner.hellos, [[1, '1.2.3']], 'what the extension says first');
    await until(() => partner.reports.length === 1, 'the present content');
    equal([partner.reports[0].present, partner.reports[0].formats], [true, ['text/plain', 'text/html']], 'present content');
    const before = partner.reports.length;
    extension.copy({'text/plain': 'second'});
    const report = await partner.next(before);
    equal([report.changes, report.present, report.formats], [1, false, ['text/plain']], 'next copy');
    const {result, data} = await partner.read('text/plain');
    equal([result, textOf(data)], ['done', 'second'], 'content');
    equal(extension.logged, [], 'messages');
}));

test('Changes while the recorder does not answer', () => together(async (extension, partner) => {
    await until(() => partner.reports.length === 1, 'the present content');
    partner.holdsBack = true;
    extension.copy({'a/first': 'x'});
    await partner.next(1);
    for (let i = 1; i <= 1000; ++i) {
        extension.copy({[`a/${i}`]: 'x'});
        if (i % 100 === 0)
            await sleep(5);
    }
    await sleep(100);
    equal(partner.reports.length, 2, 'reports before the answer');
    partner.answer();
    const report = await partner.next(2);
    equal([report.changes, report.formats], [1000, ['a/1000']], 'the report after the answer');
    await sleep(100);
    equal(partner.reports.length, 3, 'reports in all');
}));

test('Every end of a reading', () => together(async (extension, partner) => {
    await until(() => partner.reports.length === 1, 'the present content');
    extension.copy({'a/good': 'good', 'a/failing': 'failing', 'a/drip': 'drip', 'a/large': 'x'.repeat(3_000_000)});
    await partner.next(1);
    await partner.read('a/good');
    const before = openFiles();
    const after = async what => {
        await until(() => openFiles() === before, `as many open files as before, after ${what}; ${before} before`, 2000);
    };
    equal((await partner.read('a/good')).result, 'done', 'complete');
    await after('a complete reading');
    equal((await partner.read('a/good', 3)).result, 'done', 'with more descriptors than needed');
    await after('superfluous descriptors');
    equal(await partner.ask('Read', new GLib.Variant('(sh)', ['a/good', 0])), ['failed'], 'without a descriptor');
    await after('no descriptor');
    equal((await partner.read('a/failing')).result, 'failed', 'failing program');
    await after('a failing program');
    equal((await partner.read('a/never-offered')).result, 'gone', 'format that is not there');
    await after('an unknown format');

    const slow = partner.begin('a/drip');
    await sleep(150);
    equal((await partner.read('a/good')).result, 'busy', 'second reading at the same time');
    await partner.ask('Cancel');
    equal(await slow.result, 'cancelled', 'cancelled reading');
    slow.reading.close(null);
    await after('cancelling');
    await partner.ask('Cancel'); // nothing runs
    equal((await partner.read('a/good')).result, 'done', 'the reading after it');

    // A reader that has stopped reading. The pipe is full long before the end.
    const stuck = partner.begin('a/large');
    await sleep(200);
    await partner.ask('Cancel');
    equal(await stuck.result, 'cancelled', 'reading with a full pipe');
    stuck.reading.close(null);
    await after('a full pipe');

    // One that has gone.
    const left = partner.begin('a/large');
    left.reading.close(null);
    equal(await left.result, 'failed', 'reader that has gone');
    await after('a reader that has gone');
    equal((await partner.read('a/large')).data.get_size(), 3_000_000, 'size of a large content');
    await after('a large content');
}));

test('Program that never answers', () => together(async (extension, partner) => {
    await until(() => partner.reports.length === 1, 'the present content');
    extension.copy({'a/silent': 'silent', 'a/good': 'good'});
    await partner.next(1);
    const silent = partner.begin('a/silent');
    await sleep(50);
    await partner.ask('Cancel');
    equal(await silent.result, 'cancelled', 'result');
    silent.reading.close(null);
    equal((await partner.read('a/good')).result, 'done', 'the reading after it');
}));

test('Content that changes around a reading', () => together(async (extension, partner) => {
    await until(() => partner.reports.length === 1, 'the present content');
    extension.copy({'text/plain': 'old'});
    await partner.next(1);
    partner.holdsBack = true;
    extension.copy({'text/plain': 'new'});
    await until(() => partner.reports.length === 3, 'the report of the new content');
    equal((await partner.read('text/plain')).result, 'gone', 'before the report is answered');
    partner.answer();
    await sleep(50);
    equal(textOf((await partner.read('text/plain')).data), 'new', 'after the answer');

    // Another copy during a transfer: the first one is still whole.
    extension.copy({'text/plain': 'x'.repeat(3_000_000)});
    await partner.next();
    const first = partner.begin('text/plain');
    await sleep(50);
    extension.copy({'text/plain': 'other'});
    const memory = Gio.MemoryOutputStream.new_resizable();
    await call(memory, 'splice_async', 'splice_finish', first.reading, Gio.OutputStreamSpliceFlags.CLOSE_TARGET, 0, null);
    equal([await first.result, memory.get_data_size()], ['done', 3_000_000], 'replaced during the transfer');

    // The program goes during the transfer.
    await until(() => partner.reports.at(-1).formats.length === 1, 'the other copy');
    await sleep(50);
    extension.copy({'text/plain': 'x'.repeat(3_000_000)});
    await partner.next();
    const cut = partner.begin('text/plain');
    await sleep(50);
    extension.watcher.ownerChanged(null);
    const rest = Gio.MemoryOutputStream.new_resizable();
    await call(rest, 'splice_async', 'splice_finish', cut.reading, Gio.OutputStreamSpliceFlags.CLOSE_TARGET, 0, null);
    equal(await cut.result, 'gone', 'program that goes during the transfer');
}));

test('Method that does not exist', () => together(async (extension, partner) => {
    let name = '';
    try {
        await partner.ask('Paste');
    } catch (error) {
        name = Gio.DBusError.get_remote_error(error);
    }
    equal(name, 'org.freedesktop.DBus.Error.UnknownMethod', 'error');
    const before = partner.reports.length;
    extension.copy({'text/plain': 'after it'});
    await partner.next(before);
    equal(textOf((await partner.read('text/plain')).data), 'after it', 'the next copy');
}));

test('Recorder with another interface', () => together(async (extension, partner) => {
    extension.copy({'text/plain': 'x'});
    await sleep(150);
    equal(partner.reports, [], 'reports');
    equal(partner.closed, 0, 'connections that were closed');
    equal((await partner.read('text/plain')).result, 'gone', 'reading');
}, {interfaceNumber: 2}));

test('Recorders come and go', async () => {
    const extension = new Extension();
    const first = await Partner.started();
    await until(() => first.reports.length === 1, 'the present content');
    await first.stop();
    extension.copy({'text/plain': 'nobody is there'});
    await sleep(50);
    const second = await Partner.started();
    await until(() => second.reports.length === 1, 'the present content for the second one');
    equal([second.reports[0].present, second.reports[0].changes], [true, 1], 'its report');

    // The connection breaks while a report is unanswered and a program delivers.
    extension.copy({'text/plain': 'drip', 'a/b': 'x'});
    await second.next(1);
    const slow = second.begin('text/plain');
    slow.result.catch(() => {});
    second.holdsBack = true;
    extension.copy({'text/plain': 'unanswered'});
    await second.next(2);
    await call(second.connection, 'close', 'close_finish', null);
    slow.reading.close(null);
    await until(() => second.hellos.length === 2, 'the extension connects again');
    second.holdsBack = false;
    second.unanswered = [];
    await until(() => second.reports.length === 4, 'the present content after the break');
    equal(second.reports.at(-1).present, true, 'it is present content');

    // The name is there before the socket.
    await second.stop();
    const late = new Partner();
    late.takeName();
    await sleep(120);
    late.listen();
    await until(() => late.hellos.length === 1, 'the extension tries again');

    late.holdsBack = true;
    extension.copy({'text/plain': 'drip', 'a/b': 'x'});
    await late.next();
    extension.stop(); // with an unanswered report
    extension.stop();
    await until(() => late.closed === 1, 'the connection is closed');
    check(!extension.link.isActive, 'nothing of the link is left');
    await late.stop();
    equal(extension.logged, [], 'messages');
});

// The connecting side has to ask the socket, because D-Bus tells only the other one.
test('Process on the other side', async () => {
    const partner = new Partner();
    partner.listen();
    partner.takeName();
    const [, own] = GLib.file_get_contents('/proc/self/stat');
    const channel = new Channel({
        name: 'org.clip.Recorder', socket: 'extension.sock', who: 'the test', version: '1', log: printerr, retryMs: 50,
        theirs: {path: '/org/clip/Recorder', iface: 'org.clip.Recorder1'},
        ours: {path: '/org/clip/Extension', info: Gio.DBusInterfaceInfo.new_for_xml('<node><interface name="org.clip.Extension1"/></node>'), object: {}},
        onWelcome: () => {}, onEnd: () => {},
    });
    equal(channel.pid, 0, 'before the connection');
    channel.start();
    await until(() => channel.isWelcome, 'the connection');
    equal(channel.pid, Number.parseInt(new TextDecoder().decode(own)), 'process');
    channel.stop();
    equal(channel.pid, 0, 'after the connection');
    await partner.stop();
});

// As when Clip starts again or the extension is switched off and on.
test('Methods are there after every new connection', () => together(async (_extension, partner) => {
    const display = {focus_window: null, connect: () => 1, disconnect: () => {}};
    const desktop = new Desktop({shell: {display}, version: '1.2.3', log: () => {}, retryMs: 50});
    desktop.start();
    const clip = await PlayedClip.started();
    const failed = [];
    try {
        for (let i = 1; i <= 40; ++i) {
            for (const [peer, method] of [[partner, 'Cancel'], [clip, 'ActiveWindow']]) {
                const before = peer.hellos.length;
                await call(peer.connection, 'close', 'close_finish', null);
                System.gc();
                await until(() => peer.hellos.length > before, `connection ${i} for ${method}`);
                await peer.ask(method).catch(error => failed.push(`${i}: ${error.message}`));
            }
        }
        equal(failed, [], 'calls that failed');
    } finally {
        desktop.stop();
        await clip.stop();
    }
}));

run(ARGV);
