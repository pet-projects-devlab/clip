// What the extension makes of the Shell's reports, without a Shell.
import GLib from 'gi://GLib';

import {Watcher} from '../extension/watcher.js';
import {check, equal, run, sleep, test, until} from './harness.js';

// The parts of the Shell that the watcher sees.
class Shell {
    constructor() {
        this.app = null;
        this.formats = [];
        this.time = 10_000_000;
        this.logged = [];
        this.reports = [];
        this.failsNext = null;
    }
    watcher() {
        const watcher = new Watcher({
            mimetypes: () => {
                this.failIf('mimetypes');
                return this.formats;
            },
            isMemory: source => source.isMemory,
            app: () => {
                this.failIf('app');
                return this.app;
            },
            now: () => this.time,
            log: text => this.logged.push(text),
        });
        watcher.onChange = change => this.reports.push(change);
        return watcher;
    }
    failIf(name) {
        if (this.failsNext === name) {
            this.failsNext = null;
            throw new Error(`the Shell's ${name} failed`);
        }
    }
}

const program = (id, name) => ({id: `${id}.desktop`, name, windowClass: null});
const editor = program('org.example.Editor', 'Editor');
const vault = program('org.example.Vault', 'Vault');
const mail = program('org.example.Mail', 'Mail');
const ofProgram = {isMemory: false};
const ofMemory = {isMemory: true};
const second = 1_000_000;

// The changes of one turn of the main loop, and what is reported afterwards.
async function reported(shell, watcher, ...sources) {
    shell.reports = [];
    for (const source of sources)
        watcher.ownerChanged(source);
    equal(shell.reports.length, 0, 'reports before the end of the turn');
    await sleep(10);
    return shell.reports;
}
const change = values => ({changes: 1, present: false, refill: false, formats: ['text/plain'], programId: '', programName: '', recentIds: [], ...values});

test('Changes are told apart', async () => {
    const shell = new Shell();
    shell.formats = ['text/plain'];
    const watcher = shell.watcher();
    shell.app = editor;
    watcher.appChanged();
    const byEditor = {programId: 'org.example.Editor', programName: 'Editor', recentIds: ['org.example.Editor']};
    const cases = [
        ['ordinary change', [ofProgram], change(byEditor)],
        ['null, then a memory source in the same turn', [null, ofMemory], change({refill: true})],
        ['memory source in a later turn', [ofMemory], change({recentIds: ['org.example.Editor']})],
        ['copy that is over at once', [ofProgram, null, ofMemory], change({changes: 2, refill: true})],
        ['three copies in one turn', [ofProgram, ofProgram, ofProgram], change({changes: 3, ...byEditor})],
        ['refill, then a copy', [null, ofMemory, ofProgram], change({changes: 2, ...byEditor})],
    ];
    for (const [name, sources, expected] of cases)
        equal(await reported(shell, watcher, ...sources), [expected], name);

    // The clipboard is empty afterwards.
    shell.formats = [];
    equal(await reported(shell, watcher, null), [change({formats: []})], 'null alone');
    equal(await reported(shell, watcher, ofMemory), [change({formats: [], recentIds: ['org.example.Editor']})], 'memory source without formats');
    // "Gone" counts in its own turn only.
    shell.formats = ['image/png'];
    equal(await reported(shell, watcher, ofMemory), [change({formats: ['image/png'], recentIds: ['org.example.Editor']})], 'picture of the Shell after null in an earlier turn');

    shell.app = {id: 'window:12', name: 'Unknown', windowClass: 'xterm'};
    watcher.appChanged();
    shell.time += second;
    equal(await reported(shell, watcher, ofProgram),
        [change({formats: ['image/png'], programId: 'xterm', programName: 'xterm', recentIds: ['xterm']})], 'program without a desktop entry');
    shell.app = null;
    watcher.appChanged();
    shell.time += second;
    equal(await reported(shell, watcher, ofProgram), [change({formats: ['image/png']})], 'no window');
    watcher.stop();
});

test('Present content is told apart', async () => {
    const shell = new Shell();
    shell.app = editor;
    shell.formats = ['text/plain'];
    const watcher = shell.watcher();
    // The Shell does not say whose content it is. A refill always has exactly one format.
    watcher.start();
    equal(watcher.present(), change({present: true, refill: true}), 'one format from before the start');
    shell.formats = ['text/plain', 'text/html'];
    watcher.start();
    equal(watcher.present(), change({present: true, formats: shell.formats}), 'two formats from before the start');
    shell.formats = ['text/plain'];
    await reported(shell, watcher, ofProgram);
    equal(watcher.present(), change({present: true}), 'copy of a program');
    await reported(shell, watcher, null, ofMemory);
    equal(watcher.present(), change({present: true, refill: true}), 'refill');
    await reported(shell, watcher, ofMemory);
    equal(watcher.present(), change({present: true}), 'picture of the Shell');
    shell.formats = [];
    await reported(shell, watcher, null);
    equal(watcher.present(), null, 'nothing');
    watcher.stop();
});

test('Recent programs', async () => {
    const recent = async (steps, ...sources) => {
        const shell = new Shell();
        shell.formats = ['text/plain'];
        const watcher = shell.watcher();
        watcher.start();
        for (const [app, ms] of steps) {
            shell.app = app;
            watcher.appChanged();
            shell.time += ms * 1000;
        }
        const [report] = await reported(shell, watcher, ...sources);
        watcher.stop();
        return [report.programId, report.recentIds.toSorted()];
    };
    const [e, v, m] = [editor, vault, mail].map(app => app.id.replace('.desktop', ''));
    const cases = [
        ['one until 499 ms before', [[vault, 900], [editor, 499]], [e, [e, v]]],
        ['one until 501 ms before', [[vault, 900], [editor, 501]], [e, [e]]],
        ['two changes within 200 ms', [[vault, 900], [mail, 100], [editor, 100]], [e, [e, m, v]]],
        ['two changes, one long ago', [[vault, 900], [mail, 600], [editor, 100]], [e, [e, m]]],
        ['no window in between', [[vault, 900], [null, 100], [editor, 100]], [e, [e, v]]],
        ['no window now', [[vault, 900], [null, 200]], ['', [v]]],
        ['no window for a long time', [[vault, 900], [null, 600]], ['', []]],
        ['the same again', [[editor, 900], [null, 100], [editor, 100]], [e, [e]]],
    ];
    for (const [name, steps, expected] of cases)
        equal(await recent(steps, ofProgram), expected, name);
    equal(await recent([[vault, 900], [editor, 100]], null, ofMemory), ['', []], 'refill');
    equal(await recent([[vault, 900], [editor, 100]], ofMemory), ['', [e, v]], 'memory source');

    // An entry of another name than the program's window, as that of an integrated AppImage.
    const packed = {...program('appimagekit_12ab-vault', 'Vault'), windowNames: ['org.example.Vault', '', 'appimagekit_12ab-vault', null]};
    equal(await recent([[packed, 900]], ofProgram), ['appimagekit_12ab-vault', ['appimagekit_12ab-vault', v]], 'names of the active window');
    equal(await recent([[packed, 900], [editor, 100]], ofProgram), [e, ['appimagekit_12ab-vault', e, v]], 'names of the window before');

    // One that has no name of its own is still compared.
    const [nameless, other] = ['Edit Entry', 'Letter'].map(title => ({id: '', name: '', windowClass: '', windowNames: [title]}));
    equal(await recent([[nameless, 900]], ofProgram), ['', ['Edit Entry']], 'window without a name of its own');
    equal(await recent([[nameless, 900], [other, 100]], ofProgram), ['', ['Edit Entry', 'Letter']], 'two of them');

    // Decided when the change comes, not when it is reported.
    const shell = new Shell();
    shell.formats = ['text/plain'];
    const watcher = shell.watcher();
    shell.app = vault;
    watcher.appChanged();
    watcher.ownerChanged(ofProgram);
    shell.app = editor;
    watcher.appChanged();
    shell.time += 3 * second;
    await sleep(10);
    equal([shell.reports[0].programId, shell.reports[0].recentIds], [v, [v]], 'program at the moment of the change');
    watcher.stop();

    // However often the window changes, only the last moments are kept.
    const many = shell.watcher();
    for (let i = 0; i < 1000; ++i) {
        shell.app = program(`org.example.P${i}`, 'P');
        many.appChanged();
        shell.time += 10_000;
    }
    check(many.remembered <= 60, `${many.remembered} programs are remembered`);
    many.stop();
});

test('Strange format names', async () => {
    const shell = new Shell();
    const watcher = shell.watcher();
    const names = async formats => {
        shell.formats = formats;
        return (await reported(shell, watcher, ofProgram))[0].formats;
    };
    equal(await names(['a/b', '', 'a/b', 'c/d']), ['a/b', 'c/d'], 'empty and repeated');
    equal(await names(['x'.repeat(200), 'y'.repeat(201), 'a/b']), ['x'.repeat(200), 'a/b'], 'long');
    const many = Array.from({length: 5000}, (_value, i) => `a/${i}`);
    equal(await names(many), many.slice(0, 100), 'very many');
    const marks = ['x-kde-passwordManagerHint', 'application/x-clip-entry', 'application/x-kde-syncselection', 'application/x-kde-onlyReplaceEmpty'];
    equal(await names([...many, ...marks]), [...many.slice(0, 100), ...marks], 'marks after very many');
    // What cannot be sent over D-Bus is left out: it would end the connection.
    equal(await names(['a\u0000b', '\ud800', null, 7, 'имя/тип']), ['имя/тип'], 'not to be sent');
    equal(new GLib.Variant('as', await names(['имя/тип'])).deepUnpack(), ['имя/тип'], 'over D-Bus');
    watcher.stop();
});

test('Fault inside the extension', async () => {
    const shell = new Shell();
    shell.formats = ['text/secret-name'];
    shell.app = editor;
    const watcher = shell.watcher();
    for (const name of ['mimetypes', 'app']) {
        shell.logged = [];
        shell.failsNext = name;
        await reported(shell, watcher, ofProgram);
        equal(shell.logged.length, 1, `messages when ${name} fails`);
        check(shell.logged[0].includes(`the Shell's ${name} failed`), shell.logged[0]);
        check(!shell.logged[0].includes('secret-name'), 'no format name is logged');
        // A report that was lost is counted, because the recorder takes a refill only if it has missed nothing.
        const [next, ...more] = await reported(shell, watcher, ofProgram);
        equal([next.changes, more.length], [name === 'mimetypes' ? 2 : 1, 0], `the next copy after ${name} has failed`);
    }
    shell.logged = [];
    shell.failsNext = 'app';
    watcher.appChanged();
    equal(shell.logged.length, 1, 'messages when the active program cannot be read');
    watcher.stop();
});

test('Watcher stops at once', async () => {
    const shell = new Shell();
    shell.formats = ['text/plain'];
    const watcher = shell.watcher();
    watcher.ownerChanged(ofProgram);
    watcher.stop();
    watcher.stop();
    await sleep(20);
    equal(shell.reports.length, 0, 'reports after the end');
    await until(() => !watcher.hasTimers, 'no timer is left');
});

run(ARGV);
