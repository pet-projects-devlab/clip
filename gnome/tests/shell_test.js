// The extension inside a headless GNOME Shell; run-shell.sh starts both.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {ask, call, check, equal, run, sleep, test, until} from './harness.js';
import {Offer, readBack} from './offer.js';
import {Partner, textOf} from './partner.js';

const UUID = 'clip@devlab.by';
const bus = Gio.DBus.session;
const askShell = (iface, method, args) => ask(bus, 'org.gnome.Shell', '/org/gnome/Shell', iface, method, args);
const askHelper = (method, args) => ask(bus, 'org.gnome.Shell', '/org/clip/Test', 'org.clip.Test1', method, args);
const setExtension = on => askShell('org.gnome.Shell.Extensions', on ? 'EnableExtension' : 'DisableExtension', new GLib.Variant('(s)', [UUID]));

async function extension() {
    const [info] = await askShell('org.gnome.Shell.Extensions', 'GetExtensionInfo', new GLib.Variant('(s)', [UUID]));
    return info;
}

// The open files of the Shell.
function openFiles() {
    const files = Gio.File.new_for_path(`/proc/${GLib.getenv('CLIP_SHELL_PID')}/fd`).enumerate_children('standard::name', 0, null);
    let count = 0;
    while (files.next_file(null))
        ++count;
    files.close(null);
    return count;
}

class Program {
    constructor(...command) {
        this.process = Gio.Subprocess.new(command, Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE);
        this.output = new Gio.DataInputStream({base_stream: this.process.get_stdout_pipe()});
    }
    async line() {
        const [line] = await call(this.output, 'read_line_async', 'read_line_finish_utf8', GLib.PRIORITY_DEFAULT, null);
        return line;
    }
    retitle(title) {
        this.process.get_stdin_pipe().write_all(`${title}\n`, null);
    }
    end() {
        this.process.get_stdin_pipe().close(null);
    }
}

async function withPartner(body) {
    const partner = await Partner.started();
    const offers = [];
    const offer = async (...values) => {
        const before = partner.reports.length;
        offers.push(await Offer.of(...values));
        await partner.next(before);
        return offers.at(-1);
    };
    try {
        await body(partner, offer);
    } finally {
        for (const each of offers.filter(({isClosed}) => !isClosed))
            await each.close();
        await partner.stop();
    }
}

test('Shell loads the extension', async () => {
    const info = await extension();
    equal([info.state, info.error], [1, ''], 'state and error of the extension');
    const [version] = await askShell('org.freedesktop.DBus.Properties', 'Get', new GLib.Variant('(ss)', ['org.gnome.Shell', 'ShellVersion']));
    print(`    GNOME Shell ${version}`);
    check(info['shell-version'].includes(version.split('.')[0]), `${version} is in the extension's list`);

    const picture = Uint8Array.from({length: 300}, (_value, i) => i % 256);
    const offer = await Offer.of({'text/plain;charset=utf-8': 'Договор', 'application/x-bytes': picture});
    equal(textOf(await readBack('text/plain;charset=utf-8')), 'Договор', 'text');
    equal([...(await readBack('application/x-bytes')).toArray()], [...picture], 'bytes');
    await offer.close();
});

test('Supported GNOME versions', () => withPartner(async (partner, offer) => {
    equal((await extension()).state, 1, 'state of the extension');
    const bytes = Uint8Array.from({length: 100_000}, (_value, i) => (i * 7) % 256);
    await offer({'text/plain;charset=utf-8': 'Договор № 45', 'text/html': '<b>Договор</b>', 'image/png': bytes});
    const report = partner.reports.at(-1);
    equal([report.present, report.refill, report.formats.toSorted()], [false, false, ['image/png', 'text/html', 'text/plain;charset=utf-8']], 'report');
    const text = await partner.read('text/plain;charset=utf-8');
    equal([text.result, textOf(text.data)], ['done', 'Договор № 45'], 'text');
    const picture = await partner.read('image/png');
    equal([picture.result, picture.data.equal(new GLib.Bytes(bytes))], ['done', true], 'picture');
}));

test('Refill in the Shell', () => withPartner(async (partner, offer) => {
    const program = await offer({'text/plain;charset=utf-8': 'invented', 'x-kde-passwordManagerHint': 'secret'});
    await until(() => program.requests.includes('text/plain;charset=utf-8'), 'the Shell makes its own copy');
    await sleep(300);
    const before = partner.reports.length;
    await program.close();
    const report = await partner.next(before);
    equal([report.changes, report.refill, report.formats], [1, true, ['text/plain;charset=utf-8']], 'what the Shell offers again');
    // A recorder that starts now cannot tell from the format alone, but the extension has seen it.
    await askHelper('SetPicture', new GLib.Variant('(ay)', [new Uint8Array([1, 2, 3])]));
    const picture = await partner.next(before + 1);
    equal([picture.refill, picture.formats, picture.programId], [false, ['image/png'], ''], 'picture by the Shell itself');
    equal([...(await partner.read('image/png')).data.toArray()], [1, 2, 3], 'its content');
}));

test('Programs in the Shell', () => withPartner(async (partner, offer) => {
    await askHelper('HideOverview');
    const known = new Program('gjs', '-m', 'window.js', 'org.example.Editor', 'secret title');
    equal(await known.line(), 'shown', 'first window');
    let report;
    const copyFrom = async (id, format, windowName = id) => {
        await until(async () => (await askHelper('Active'))[0] === windowName, `the window of ${id} has the focus`, 20_000);
        await until(async () => {
            await offer({[format]: '1'});
            report = partner.reports.at(-1);
            return report.programId === id;
        }, `the window of ${id} is active`);
    };
    await copyFrom('org.example.Editor', 'a/one');
    await sleep(600); // the first window alone counts now
    await copyFrom('org.example.Editor', 'a/again');
    equal([report.programId, report.programName, report.recentIds], ['org.example.Editor', 'Invented Editor', ['org.example.Editor', 'gjs-console']], 'known program, with what its process runs');
    const packed = new Program('gjs', '-m', 'window.js', 'org.example.Packed', 'secret title');
    equal(await packed.line(), 'shown', 'window with an entry of another name');
    await copyFrom('packed-12ab', 'a/packed', 'org.example.Packed');
    check(report.recentIds.includes('org.example.Packed'), `the window's own name is among ${report.recentIds}`);
    packed.end();
    const unknown = new Program('gjs', '-m', 'window.js', 'org.example.Unknown', 'secret title');
    equal(await unknown.line(), 'shown', 'second window');
    await copyFrom('org.example.Unknown', 'a/two');
    equal(report.programName, 'org.example.Unknown', 'name of a program without a desktop entry');
    unknown.end();
    // A window whose class is its title.
    const title = 'org.example.Letter';
    const titled = new Program('gjs', '-m', 'window.js', title, title);
    equal(await titled.line(), 'shown', 'window named after its title');
    const copyFromTitled = async (format, isIt) => {
        await until(async () => (await askHelper('Active'))[0] === title, 'it has the focus', 20_000);
        await until(async () => {
            await offer({[format]: '1'});
            report = partner.reports.at(-1);
            return isIt();
        }, `${format} comes from it`);
    };
    await copyFromTitled('a/titled', () => report.recentIds.includes(title));
    equal([report.programId, report.programName], ['', ''], 'its title is no name');
    titled.retitle('another');
    await sleep(300);
    await sleep(600);
    await copyFromTitled('a/retitled', () => report.recentIds.includes(title));
    equal([report.programId, report.programName], ['', ''], 'nor is it later');
    titled.end();
    // The same of a program that Mono runs. Here it is gjs under these names.
    const folder = GLib.Dir.make_tmp('clip-mono-XXXXXX');
    const copy = (from, to) => Gio.File.new_for_path(from).copy(Gio.File.new_for_path(`${folder}/${to}`), Gio.FileCopyFlags.NONE, null, null);
    copy(GLib.file_read_link('/proc/self/exe'), 'mono-sgen');
    copy('window.js', 'Vault.exe');
    const mono = new Program(`${folder}/mono-sgen`, '-m', `${folder}/Vault.exe`, title, title, '-pw:hidden');
    equal(await mono.line(), 'shown', 'window of a program that Mono runs');
    await copyFromTitled('a/mono', () => report.programId === 'Vault');
    await sleep(600);
    await copyFromTitled('a/mono-again', () => report.programId === 'Vault');
    equal([report.programName, report.recentIds], ['Vault', ['Vault']], 'its name');
    check(!JSON.stringify(partner.reports).includes('hidden'), 'no report has another argument');
    mono.end();
    for (const file of ['mono-sgen', 'Vault.exe', ''])
        Gio.File.new_for_path(`${folder}/${file}`).delete(null);
    known.end();
    await until(async () => (await askHelper('Active'))[0] === '', 'no window has the focus', 20_000);
    await sleep(600);
    await offer({'a/three': '3'});
    report = partner.reports.at(-1);
    equal([report.programId, report.programName, report.recentIds], ['', '', []], 'no window');
    check(!JSON.stringify(partner.reports).includes('secret title'), 'no report has the title of a window');
}));

test('Fault in the Shell', () => withPartner(async (partner, offer) => {
    await askHelper('FailNext', new GLib.Variant('(s)', ['get_mimetypes']));
    const lost = await Offer.of({'a/lost': 'x'});
    await sleep(200);
    await offer({'a/next': 'x'});
    equal(partner.reports.at(-1).formats, ['a/next'], 'the copy after the fault');
    await lost.close();
}));

test('Open files of the Shell', () => withPartner(async (partner, offer) => {
    const content = {'a/good': 'x', 'a/drip': 'abc', 'a/large': new Uint8Array(3_000_000), 'a/silent': 'x'};
    await offer(content, {'a/drip': 'drip', 'a/silent': 'silent'});
    await partner.read('a/good');
    await sleep(300);
    const before = openFiles();
    const same = what => until(() => openFiles() <= before, `the Shell has no more open files after ${what}`, 3000);
    equal((await partner.read('a/good', 3)).result, 'done', 'complete');
    await same('a complete reading');
    equal((await partner.read('a/large')).result, 'done', 'large');
    await same('a large reading');
    equal((await partner.read('a/other')).result, 'gone', 'unknown format');
    await same('an unknown format');
    for (const name of ['a/drip', 'a/silent', 'a/large']) {
        const reading = partner.begin(name);
        await sleep(600);
        await partner.ask('Cancel');
        equal(await reading.result, 'cancelled', name);
        reading.reading.close(null);
        await same(`cancelling ${name}`);
    }
    const left = partner.begin('a/large');
    left.reading.close(null);
    equal(await left.result, 'failed', 'reader that has gone');
    await same('a reader that has gone');
}));

test('Extension is switched off and on', () => withPartner(async (partner, offer) => {
    // The helper sees only what the extension does after it has come itself.
    await setExtension(false);
    await until(() => partner.closed === 1, 'the first connection is closed');
    await setExtension(true);
    const handlers = 2;
    const isOn = () => until(async () => (await askHelper('Counts'))[0] === handlers && partner.hellos.length > partner.closed, 'the extension is on');
    await isOn();
    await offer({'a/drip': 'abc', 'a/b': 'x'}, {'a/drip': 'drip'});
    const slow = partner.begin('a/drip');
    await sleep(700);
    await setExtension(false);
    // The end of the connection may overtake the answer.
    equal(await slow.result.catch(() => 'cancelled'), 'cancelled', 'the running transfer');
    slow.reading.close(null);
    await until(() => partner.closed === 2, 'the connection is closed');
    equal(await askHelper('Counts'), [0, 0], 'handlers and timers');
    const reports = partner.reports.length;
    const other = await Offer.of({'text/plain': 'while it was off', 'text/html': 'x'});
    await sleep(300);
    equal(partner.reports.length, reports, 'reports while it is off');

    await setExtension(true);
    const present = await partner.next(reports);
    equal([present.present, present.refill, present.formats.length], [true, false, 2], 'what is there when it comes back');
    await offer({'text/plain': 'after it was on'});
    equal(textOf((await partner.read('text/plain')).data), 'after it was on', 'the next copy');
    await other.close();
    await isOn();
    // Twice in a row, also with nothing to undo.
    for (const on of [false, false, true, true])
        await setExtension(on);
    await until(async () => (await extension()).state === 1, 'the extension is active');
}));

test('Desktop answers during slow and large copies', () => withPartner(async (partner, offer) => {
    const during = async body => {
        const answers = new Program('gjs', '-m', 'answers.js');
        await sleep(300);
        await body();
        answers.end();
        const times = JSON.parse(await answers.line());
        check(times.length > 10 && times.every(time => time !== null), 'every call has an answer');
        return times;
    };
    const said = times => {
        const sorted = times.toSorted((a, b) => a - b);
        return `${times.length} calls, median ${sorted[times.length >> 1].toFixed(1)} ms, longest ${sorted.at(-1).toFixed(1)} ms`;
    };
    const calm = await during(() => sleep(4000));
    print(`    without a copy: ${said(calm)}`);
    await offer({'image/png': new Uint8Array(60 * 1024 * 1024), 'a/drip': 'abc'}, {'a/drip': 'drip'});
    await sleep(1000);
    const slow = await during(async () => {
        const reading = partner.begin('a/drip');
        await sleep(5000);
        await partner.ask('Cancel');
        await reading.result;
        reading.reading.close(null);
    });
    print(`    slow copy: ${said(slow)}`);
    const large = await during(async () => {
        const {result, data} = await partner.read('image/png');
        equal([result, data.get_size()], ['done', 60 * 1024 * 1024], 'large copy');
    });
    print(`    large copy: ${said(large)}`);
    for (const times of [slow, large])
        check(Math.max(...times) <= 200, 'each answer within 200 ms');
}), 80000);

test('Time for 63 MB', () => withPartner(async (partner, offer) => {
    await offer({'image/png': new Uint8Array(63 * 1024 * 1024).fill(65), 'a/b': 'x'});
    await sleep(3000); // the Shell has made its own copy
    const start = GLib.get_monotonic_time();
    const {result, data} = await partner.read('image/png');
    const ms = Math.round((GLib.get_monotonic_time() - start) / 1000);
    print(`    63 MB in ${ms} ms`);
    equal([result, data.get_size()], ['done', 63 * 1024 * 1024], 'result');
    check(ms <= 8000, 'at most 8 s');
}));

run(ARGV);
