// The extension's side of the connection to `clip`, inside a headless GNOME Shell; the test plays `clip`.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk?version=4.0';

import {Program, ask, call, check, equal, run, sleep, test, until} from './harness.js';
import {PlayedClip} from './partner.js';

const [CTRL, SHIFT, ALT, H, V] = [29, 42, 56, 35, 47];
const TITLE = 'Unique title 7f3a'; // of the windows of other programs
const [EDITOR, OTHER, THIRD] = ['org.example.Editor', 'org.example.Other', 'org.example.Third'];
const QUICK = ['quick', '<Control><Alt>v'], HISTORY = ['history', '<Control><Alt>h'];
const NONE = [0, 0, '', '', '', false, false];

const helper = async (method, type = null, ...values) =>
    (await ask(Gio.DBus.session, 'org.gnome.Shell', '/org/clip/Test', 'org.clip.Test1', method, type && new GLib.Variant(type, values)));
const active = async () => (await helper('Active'))[0];
const activeTitle = async () => (await helper('ActiveTitle'))[0];
const frame = async name => (await helper('Frame', '(s)', name))[0];
const scene = name => helper('Scene', '(s)', name);
const press = async (...codes) => {
    for (const code of codes)
        await helper('Key', '(ub)', code, true);
    for (const code of codes.toReversed())
        await helper('Key', '(ub)', code, false);
};
const take = async accelerator => (await helper('Take', '(s)', accelerator))[0];

const grab = async (clip, ...keys) => (await clip.ask('Grab', new GLib.Variant('(a(ss))', [keys])))[0];
const show = async (clip, title, isCentred) => (await clip.ask('Show', new GLib.Variant('(sb)', [title, isCentred])))[0];
const activeWindow = async clip => (await clip.ask('ActiveWindow'))[0];

async function openProgram(id) {
    const program = new Program('gjs', '-m', 'window.js', id, TITLE);
    equal(await program.line(), 'shown', `window of ${id}`);
    await until(async () => await active() === id, `${id} has the keyboard`, 20_000);
    return program;
}
const activate = async id => {
    check((await helper('Activate', '(s)', id))[0], `${id} is there`);
    await until(async () => await active() === id, `${id} has the keyboard`);
};

// Programs with one window each, the last one active, and `clip`.
async function withClip(ids, body) {
    await scene('desktop');
    const programs = [];
    for (const id of ids)
        programs.push(await openProgram(id));
    const clip = await PlayedClip.started();
    try {
        await body(clip, ...programs);
        check(!JSON.stringify(clip.said).includes(TITLE), 'no message holds the title of a window');
    } finally {
        await clip.stop();
        for (const program of programs)
            program.end();
        await until(async () => !ids.includes(await active()), 'the programs have ended');
    }
}

// Windows of this process, which plays `clip`.
function openWindow(title, width, height) {
    if (!Gtk.is_initialized()) {
        GLib.set_prgname('org.clip.Clip');
        Gtk.init();
    }
    return new Gtk.Window({title, default_width: width, default_height: height, decorated: false});
}

// Of the second screen.
async function setScale(scale) {
    const display = ['org.gnome.Mutter.DisplayConfig', '/org/gnome/Mutter/DisplayConfig', 'org.gnome.Mutter.DisplayConfig'];
    const [serial, monitors] = await ask(Gio.DBus.session, ...display, 'GetCurrentState');
    const modes = monitors.map(([[connector], all]) => [connector, all.find(each => each[6]['is-current'])]);
    const logical = modes.map(([connector, mode], i) => [i * 1280, 0, i === 1 ? scale : 1, 0, i === 0, [[connector, mode[0], {}]]]);
    await ask(Gio.DBus.session, ...display, 'ApplyMonitorsConfig',
        new GLib.Variant('(uua(iiduba(ssa{sv}))a{sv})', [serial, 1, logical, {}]));
    await sleep(500);
}

test('Clips come and go', async () => {
    for (let i = 0; i < 10; ++i) {
        const clip = new PlayedClip();
        // As the real one: the name first. Each other time the extension is faster than the socket.
        clip.takeName();
        if (i % 2 === 1)
            await sleep(100);
        clip.listen();
        await until(() => clip.hellos.length === 1, `the extension connects, time ${i + 1}`, 3000);
        equal(clip.hellos, [[1, 'test']], 'what the extension says first');
        await clip.stop();
    }

    const clip = await PlayedClip.started();
    let name = '';
    try {
        await clip.ask('Nothing');
    } catch (error) {
        name = Gio.DBusError.get_remote_error(error);
    }
    equal(name, 'org.freedesktop.DBus.Error.UnknownMethod', 'error of an unknown method');
    equal(clip.closed, 0, 'connections that were closed');
    await call(clip.connection, 'close', 'close_finish', null);
    await until(() => clip.hellos.length === 2, 'the extension connects again');
    await clip.stop();

    const other = await PlayedClip.started({interfaceNumber: 2});
    await sleep(200);
    equal([other.hellos.length, other.closed], [1, 0], 'greetings and ends with another interface');
    await other.stop();
});

test('Hotkeys for Clip', () => withClip([EDITOR], async (clip, editor) => {
    const presses = () => clip.said.filter(({method}) => method === 'Pressed').map(({values}) => values[0]);
    const pressed = async (word, count) => {
        await until(() => presses().length === count, `press ${count}`);
        equal(presses().at(-1), word, 'the word that comes back');
    };
    const quiet = async (count, what) => {
        await sleep(200);
        equal(presses().length, count, `presses ${what}`);
    };

    equal(await grab(clip, QUICK, ['Ж ничего; 7', HISTORY[1]]), ['quick', 'Ж ничего; 7'], 'granted');
    await press(CTRL, ALT, V);
    await pressed('quick', 1);
    const [, window] = clip.said.findLast(({method}) => method === 'Pressed').values;
    check(window[0] > 0, 'the window has a number');
    equal(window.slice(1), [Number(editor.process.get_identifier()), EDITOR, 'Invented Editor', EDITOR, false, false], 'active window');
    await press(CTRL, ALT, H);
    await pressed('Ж ничего; 7', 2);

    // Another set gives the first back.
    equal(await grab(clip, ['other', HISTORY[1]]), ['other'], 'second set');
    await press(CTRL, ALT, V);
    await quiet(2, 'of the combination that was given back');
    await press(CTRL, ALT, H);
    await pressed('other', 3);

    // Another extension has one. It keeps it.
    check(await take(QUICK[1]), 'the other extension gets what was given back');
    equal(await grab(clip, QUICK, HISTORY, ['nonsense', 'xyz']), ['history'], 'granted beside the other extension');
    await press(CTRL, ALT, V);
    await quiet(3, 'of what the other one has');
    equal(await helper('TakenPresses'), [1], 'presses that reach the other extension');
    await press(CTRL, ALT, H);
    await pressed('history', 4);
    await helper('GiveBack');

    // No pairs give all back.
    equal(await grab(clip), [], 'granted without pairs');
    for (const [, accelerator] of [QUICK, HISTORY])
        check(await take(accelerator), `${accelerator} is free`);
    await helper('GiveBack');

    equal(await grab(clip, QUICK, HISTORY), ['quick', 'history'], 'both again');
    for (const [name, end] of [['overview', 'desktop'], ['menu', 'menu-off'], ['dialog', 'dialog-off']]) {
        await scene(name);
        await sleep(300);
        await press(CTRL, ALT, V);
        await press(CTRL, ALT, H);
        await quiet(4, `with the ${name}`);
        await scene(end);
        await sleep(300);
    }
    await until(async () => await active() === EDITOR, 'the program has the keyboard again');
    await press(CTRL, ALT, V);
    await pressed('quick', 5);

    // One press, not ten, reaches a `clip` that does not answer.
    clip.holdsBack = true;
    for (let i = 0; i < 10; ++i)
        await press(CTRL, ALT, V);
    await quiet(6, 'while nobody answers');
    clip.answer();
    await sleep(100);
    await press(CTRL, ALT, V);
    await pressed('quick', 7);

    await clip.stop();
    await until(() => take(QUICK[1]), 'another extension gets the combination of a Clip that has gone', 1000);
    await helper('GiveBack');
}));

test('Windows for Clip', () => withClip([EDITOR], async clip => {
    const complaints = () => new TextDecoder().decode(GLib.file_get_contents(GLib.getenv('CLIP_SHELL_LOG'))[1]).split('set_stack_position').length - 1;
    const area = async monitor => (await helper('WorkArea', '(i)', monitor))[0];
    const inMiddle = async (title, monitor) => {
        const [x, y, width, height] = await area(monitor);
        let last;
        await until(async () => {
            last = await frame(title);
            const [left, top, w, h] = last;
            return w > 0 && left === x + Math.max(0, width - w >> 1) && top === y + Math.max(0, height - h >> 1);
        }, `${title} is in the middle of ${[x, y, width, height]}`, 2000).catch(error => {
            throw new Error(`${error.message}; it is at ${last}`);
        });
    };
    const small = 'Small — Clip', main = 'Clip';
    const opened = async (monitor, width = 400, height = 300) => {
        await helper('MoveTo', '(si)', EDITOR, monitor);
        await activate(EDITOR);
        const window = openWindow(small, width, height);
        const answer = show(clip, small, true); // before there is a window
        window.present();
        check(await answer, 'the window was shown');
        await until(async () => await activeTitle() === small, 'it has the keyboard');
        await inMiddle(small, monitor);
        window.destroy();
        await until(async () => await activeTitle() !== small, 'it has gone');
    };
    const before = complaints();
    for (const monitor of [0, 1, 0, 1])
        await opened(monitor);
    equal(complaints(), before, 'complaints of Mutter');

    await helper('MoveTo', '(si)', EDITOR, 0); // what is on the second screen is on every workspace

    // The other window: covered, minimised, on another workspace. It is never moved.
    const window = openWindow(main, 500, 350);
    window.present();
    await until(async () => (await frame(main))[2] > 0 && await activeTitle() === main, 'the main window');
    const place = await frame(main);
    const broughtBack = async what => {
        check(await show(clip, main, false), `answer: ${what}`);
        await until(async () => await activeTitle() === main, `the keyboard: ${what}`);
        equal(await frame(main), place, `place: ${what}`);
    };
    await activate(EDITOR);
    await broughtBack('covered');
    window.minimize();
    await until(async () => await active() === EDITOR, 'it is minimised');
    await broughtBack('minimised');
    await scene('next-workspace');
    await until(async () => await activeTitle() === '', 'an empty workspace');
    await broughtBack('on another workspace');
    equal(await helper('Workspace'), [1], 'the workspace has stayed the same');
    await scene('first-workspace');
    window.destroy();
    await activate(EDITOR);

    // A second screen with scale 2, and one that is smaller than the window.
    await setScale(2);
    await opened(1);
    await opened(1, 900, 800);
    await opened(0);
    await setScale(1);

    // `clip` ends while a window is waited for.
    show(clip, small, true).catch(() => {});
    await sleep(100);
    const [, timers] = await helper('Counts');
    check(timers > 0, 'the extension waits');
    await clip.stop();
    await until(async () => (await helper('Counts'))[1] === 0, 'it waits no more', 1000);
}));

test('Reports about windows', () => withClip([EDITOR, OTHER, THIRD], async (clip, _editor, other, _third) => {
    // Without the moments in which no window has the keyboard, for each change of it can have one.
    const reports = () => clip.said.filter(({method, values}) => method === 'Gone' || (method === 'Active' && values[0][0] !== 0));
    const about = ({method, values}) => method === 'Gone' ? `gone ${names.get(values[0])}` : `active ${values[0][4]}`;
    const names = new Map();
    for (const id of [EDITOR, OTHER, THIRD])
        await helper('MoveTo', '(si)', id, 0); // what is on the second screen is on every workspace
    const note = () => reports().filter(({method}) => method === 'Active').forEach(({values: [window]}) => names.set(window[0], window[4]));
    let seen = 0;
    const next = async (...expected) => {
        await until(() => reports().length >= seen + expected.length, `${expected}; there is ${reports().slice(seen).map(about)}`);
        await sleep(100);
        note();
        equal(reports().slice(seen).map(about), expected, 'reports');
        seen += expected.length;
    };
    await next(`active ${THIRD}`);
    equal((await activeWindow(clip))[4], THIRD, 'active window');
    await activate(OTHER);
    await next(`active ${OTHER}`);
    await activate(EDITOR);
    await next(`active ${EDITOR}`);

    await helper('Minimise', '(s)', THIRD); // not the last one reported
    await next(`gone ${THIRD}`);
    await activate(THIRD);
    await next(`active ${THIRD}`);
    await activate(EDITOR);
    other.end();
    await next(`active ${EDITOR}`, `gone ${OTHER}`);

    await scene('next-workspace');
    await until(() => clip.said.at(-1).values[0]?.[0] === 0, 'no window');
    equal(clip.said.at(-1).values, [NONE], 'report about an empty workspace');
    equal(await activeWindow(clip), NONE, 'active window of an empty workspace');
    await scene('first-workspace');
    await activate(EDITOR);
    await next(`active ${EDITOR}`);

    // While `clip` does not answer.
    clip.holdsBack = true;
    await activate(THIRD);
    await until(() => clip.said.at(-1).values[0]?.[4] === THIRD || clip.unanswered.length === 1, 'the report that is not answered');
    const said = clip.said.length;
    await helper('Minimise', '(s)', EDITOR);
    await activate(EDITOR);
    await activate(THIRD);
    await helper('Minimise', '(s)', EDITOR);
    await sleep(200);
    equal(clip.said.length, said, 'messages meanwhile');
    equal((await activeWindow(clip))[4], THIRD, 'answer meanwhile');
    clip.answer();
    await until(() => clip.said.length === said + 2, 'the reports that have waited');
    await sleep(100);
    equal(clip.said.slice(said).map(about), [`active ${THIRD}`, `gone ${EDITOR}`], 'their order');
}));

test('Only own windows are brought forward', () => withClip([EDITOR, OTHER], async clip => {
    const place = await frame(EDITOR);
    for (const title of [TITLE, 'There is no such window']) {
        equal(await show(clip, title, true), false, `answer for "${title}"`);
        equal([await active(), await frame(EDITOR)], [OTHER, place], 'active window and place of the other one');
    }
}));

run(ARGV);
