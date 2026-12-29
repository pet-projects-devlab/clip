// The extension's side of the connection to `clip`, inside a headless GNOME Shell; the test plays `clip`.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk?version=4.0';

import {Program, ask, call, check, equal, run, setExtension, sleep, test, until} from './harness.js';
import {Offer} from './offer.js';
import {Partner, PlayedClip} from './partner.js';

const [CTRL, ALT, A, H, V] = [29, 56, 30, 35, 47];
const MARK = 'application/x-clip-entry';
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

async function openProgram(id, title = TITLE) {
    const program = new Program('gjs', '-m', 'window.js', id, title);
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

// Clip's small window over a program, with an entry on the clipboard: right before a choice. `program` notes the keys it gets.
async function withChoice(body, formats = {[MARK]: '7', 'text/plain': 'invented'}) {
    await withClip([EDITOR], async (clip, program) => {
        const entry = await Offer.of(formats);
        const number = (await activeWindow(clip))[0];
        const keys = [];
        const listen = async () => {
            for (let line; (line = await program.line()) !== null;)
                keys.push(line);
        };
        const listening = listen();
        const choose = async () => {
            const window = openWindow('Small — Clip', 400, 300);
            window.present();
            check(await show(clip, 'Small — Clip', true), 'the small window is there');
            await until(async () => await activeTitle() === 'Small — Clip', 'it has the keyboard');
            window.destroy();
        };
        const paste = (combination = 'ctrl-v') => clip.ask('Paste', new GLib.Variant('(tsu)', [number, combination, 3000]));
        // Nothing is held any more, and a letter is a letter.
        const typesLetter = async what => {
            equal(await helper('Held'), [0], `modifiers ${what}`);
            await activate(EDITOR);
            const before = keys.length;
            await press(A);
            await until(() => keys.length > before, `a letter ${what}`);
            equal(keys.at(-1), 'a', `the letter ${what}`);
        };
        try {
            await body({clip, program, keys, choose, paste, typesLetter});
        } finally {
            await helper('SetGap', '(s)', '');
            if (!entry.isClosed)
                await entry.close();
            program.end();
            await listening;
        }
    });
}

test('Class that is only a title', () => withClip([EDITOR], async clip => {
    const title = 'org.example.Letter';
    const program = await openProgram(title, title);
    await until(async () => (await activeWindow(clip))[4] === 'gjs-console', 'the process stands for its class');
    program.end();
    await until(async () => await active() === EDITOR, 'it has ended');
    check(!JSON.stringify(clip.said).includes(title), 'the title is in no message');
}));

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

    // The user can choose others, with a sign and with an F key.
    equal(await grab(clip, ['sign', '<Super><Control>bracketleft'], ['f', '<Super><Shift>F9']), ['sign', 'f'], 'granted with a sign and an F key');
    await press(125, CTRL, 26);
    await pressed('sign', 5);
    await press(125, 42, 67);
    await pressed('f', 6);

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
        await quiet(6, `with the ${name}`);
        await scene(end);
        await sleep(300);
    }
    await until(async () => await active() === EDITOR, 'the program has the keyboard again');
    await press(CTRL, ALT, V);
    await pressed('quick', 7);

    // One press, not ten, reaches a `clip` that does not answer.
    clip.holdsBack = true;
    for (let i = 0; i < 10; ++i)
        await press(CTRL, ALT, V);
    await quiet(8, 'while nobody answers');
    clip.answer();
    await sleep(100);
    await press(CTRL, ALT, V);
    await pressed('quick', 9);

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

test('Request without a choice is refused', () => withChoice(async ({clip, keys, choose, paste, typesLetter}) => {
    equal(await paste(), ['refused', 0], 'nothing of Clip has had the keyboard');
    await choose();
    for (const combination of ['ctrl-w', 'ctrl-alt-delete', '', 'V'])
        equal(await paste(combination), ['refused', 0], `keys "${combination}"`);
    const other = await Offer.of({'text/plain': 'of another program'});
    equal(await paste(), ['clipboard', 0], 'without the mark of Clip');
    await other.set({[MARK]: '7', 'text/plain': 'invented'});
    await sleep(3000);
    equal(await paste(), ['refused', 0], 'more than 3 seconds after the choice');
    equal(keys, [], 'keys that were pressed');

    await choose();
    const before = GLib.get_monotonic_time();
    const [result, pressedAt] = await paste();
    check(result === 'sent' && pressedAt > before && pressedAt < GLib.get_monotonic_time(), `a choice is served: ${result} at ${pressedAt}`);
    await choose();
    equal((await paste('ctrl-shift-v'))[0], 'sent', 'the second combination');
    await choose();
    equal((await paste('ctrl-shift-insert'))[0], 'sent', 'the third combination');
    await typesLetter('afterwards');
    equal(keys.filter(key => !/Control|Shift_/.test(key)), ['Ctrl+v', 'Ctrl+Shift+V', 'Ctrl+Shift+Insert', 'a'], 'what the program gets');
    equal(clip.closed, 0, 'connections that were closed');
    await other.close();
}));

test('Extension stops between the keys', () => withChoice(async ({clip, keys, choose, paste, typesLetter}) => {
    // The first key is seen late, because the Shell is still busy with the window that has closed: up to 2.5 s with five Shells at once.
    await helper('SetGap', '(s)', '4000');
    for (const [last, what] of [['Control_L', 'after Ctrl'], ['Ctrl+v', 'after V']]) {
        await choose();
        keys.length = 0;
        const answer = paste().catch(() => {}); // the connection ends
        await until(() => keys.at(-1) === last, `the keys ${what}`, 10_000);
        await helper('Hold', '(i)', 5000); // the keys are released, but the Shell has not dealt with that yet
        await setExtension(false);
        await helper('Hold', '(i)', 0);
        await until(async () => (await helper('Held'))[0] === 0, `nothing is held ${what}`, 100);
        await answer;
        equal((await helper('Counts'))[1], 0, `timers of the extension ${what}`); // so no further key can come
        await sleep(200);
        equal(keys.at(-1), last, `last key ${what}`);
        await typesLetter(what);
        await until(async () => (await helper('Keyboards'))[0] === 0, `no keyboard of the extension ${what}`);
        const before = clip.hellos.length;
        await setExtension(true);
        await until(() => clip.hellos.length > before, 'the extension is back');
    }
}));

test('Paste function fails inside the Shell', () => withChoice(async ({clip, keys, choose, paste, typesLetter}) => {
    const partner = await Partner.started();
    const recorded = async what => {
        const before = partner.reports.length;
        const copy = await Offer.of({'a/copied': 'x'});
        await partner.next(before);
        await until(() => partner.reports.at(-1).formats[0] === 'a/copied', `a copy is reported after ${what}`);
        await copy.set({[MARK]: '7', 'text/plain': 'invented'});
        return copy;
    };
    const copies = [];
    await helper('FailNext', '(s)', 'grab_accelerator');
    equal(await grab(clip, QUICK, HISTORY), ['history'], 'granted when the first one fails');
    copies.push(await recorded('grab_accelerator'));
    equal(await grab(clip, QUICK, HISTORY), ['quick', 'history'], 'granted afterwards');

    const window = openWindow('Clip', 400, 300);
    window.present();
    await until(async () => await activeTitle() === 'Clip', 'the window');
    for (const name of ['list_all_windows', 'move_frame', 'get_current_time_roundtrip', 'activate']) {
        await activate(EDITOR);
        await helper('FailNext', '(s)', name);
        equal(await show(clip, 'Clip', true), false, `answer when ${name} fails`);
        copies.push(await recorded(name));
        check(await show(clip, 'Clip', true), `the next one after ${name}`);
    }
    window.destroy();

    for (const name of ['get_keybinding_action', 'get_mimetypes', 'grab_accelerator', 'allowKeybinding', 'create_virtual_device', 'notify_key']) {
        await choose();
        await sleep(100); // the report of the last copy
        keys.length = 0;
        if (name === 'create_virtual_device') { // as in the first paste of a login
            await setExtension(false);
            await setExtension(true);
            await until(() => clip.hellos.length === 2, 'the extension is back');
            await choose();
        }
        await helper('FailNext', '(s)', name);
        equal(await paste(), ['failed', 0], `answer when ${name} fails`);
        await typesLetter(`after ${name}`);
        copies.push(await recorded(name));
        await choose();
        equal((await paste())[0], 'sent', `the next one after ${name}`);
    }
    const log = new TextDecoder().decode(GLib.file_get_contents(GLib.getenv('CLIP_SHELL_LOG'))[1]);
    equal(log.split('fails for the test').length - 1, 11, 'faults in the log');
    check(!log.includes(TITLE) && !log.includes('invented'), 'the log has neither titles nor contents');
    for (const copy of copies)
        await copy.close();
    await partner.stop();
}), 80_000);

// Nobody holds it, and the user's own reaches the window.
async function isFree(keys, what) {
    check(await take('<Control>v'), `Ctrl+V is nobody's ${what}`);
    await helper('GiveBack');
    await activate(EDITOR);
    keys.length = 0;
    await press(CTRL, V);
    await until(() => keys.includes('Ctrl+v'), `the user's Ctrl+V ${what}`);
}

test('Another window takes the keyboard before the last key arrives', () => withChoice(async ({keys, choose, paste, typesLetter}) => {
    const other = await openProgram(OTHER);
    const others = [];
    const listening = (async () => {
        for (let line; (line = await other.line()) !== null;)
            others.push(line);
    })();
    // The releases are late, too: on a busy computer up to a second. A key that stays held is a failure.
    const released = what => until(async () => (await helper('Held'))[0] === 0, `${what}: modifiers are released`);
    // The key is sent at 0, the keyboard moves at 20 and the key would arrive at 60.
    await helper('Delay', '(i)', 60);
    for (const combination of ['ctrl-v', 'ctrl-shift-v', 'ctrl-shift-insert']) {
        for (const id of [OTHER, 'overview']) {
            await activate(EDITOR);
            await choose();
            keys.length = others.length = 0;
            await helper('AfterV', '(si)', id, 20);
            const [result, pressedAt] = await paste(combination);
            check(result === 'lost' && pressedAt > 0, `${combination}, ${id}: ${result} at ${pressedAt}`);
            await sleep(200);
            const isPaste = key => /v$|V$|Insert$/.test(key);
            equal([keys.filter(isPaste), others.filter(isPaste)], [[], []], `${combination}, ${id}: pastes in the two windows`);
            await released(`${combination}, ${id}`);
            await scene('desktop');
        }
    }
    // Late, but into the right window.
    await activate(EDITOR);
    await choose();
    keys.length = 0;
    equal((await paste())[0], 'sent', 'a late key');
    await until(() => keys.includes('Ctrl+v'), 'the late key');
    await released('a late key');
    await helper('Delay', '(i)', 0);
    await typesLetter('afterwards');
    other.end();
    await listening;
}), 60_000);

test('Paste combination is free after every paste', () => withChoice(async ({clip, keys, choose, paste, typesLetter}) => {
    await choose();
    equal((await paste())[0], 'sent', 'success');
    await isFree(keys, 'after a success');

    await helper('Delay', '(i)', 60);
    await choose();
    await helper('AfterV', '(si)', 'overview', 20);
    equal((await paste())[0], 'lost', 'withheld');
    await helper('Delay', '(i)', 0);
    await scene('desktop');
    await isFree(keys, 'after a paste that was withheld');

    for (const name of ['allowKeybinding', 'notify_key']) {
        await choose();
        await helper('FailNext', '(s)', name);
        equal(await paste(), ['failed', 0], `fault in ${name}`);
        await isFree(keys, `after a fault in ${name}`);
    }

    await helper('Unasked', '(b)', true);
    await choose();
    keys.length = 0;
    const before = GLib.get_monotonic_time();
    equal((await paste())[0], 'unsure', 'nobody asks');
    check(GLib.get_monotonic_time() - before < 1_600_000, 'given up after 1 second');
    check(keys.includes('Ctrl+v'), 'it arrives all the same');
    await helper('Unasked', '(b)', false);
    await isFree(keys, 'after 1 second without a question');

    // Somebody else has it: no keys at all.
    check(await take('<Control>v'), 'taken by another extension');
    await choose();
    keys.length = 0;
    equal(await paste(), ['taken', 0], 'taken');
    await helper('GiveBack');
    equal(keys, [], 'keys when it is taken');

    await helper('SetGap', '(s)', '500');
    for (const last of ['Control_L', 'Ctrl+v']) {
        await choose();
        keys.length = 0;
        const answer = paste().catch(() => {}); // the connection ends
        await until(() => keys.at(-1) === last, `the keys up to ${last}`);
        await setExtension(false);
        await answer;
        await isFree(keys, `when the extension is off after ${last}`);
        const count = clip.hellos.length;
        await setExtension(true);
        await until(() => clip.hellos.length > count, 'the extension is back');
    }
    await typesLetter('at the end');
}), 60_000);

// Such as a viewer of another computer. GNOME Settings is the one program that may do so without being asked about.
test('Window without the shortcuts of the Shell', () => withClip([EDITOR], async (clip, editor) => {
    const program = await openProgram('org.gnome.Settings', 'Alone');
    const copy = await Offer.of({[MARK]: '7', 'text/plain': 'invented'});
    const number = (await activeWindow(clip))[0];
    const lines = [[], []];
    const listening = [program, editor].map(async (each, i) => {
        for (let line; (line = await each.line()) !== null;)
            lines[i].push(line);
    });
    const choose = async () => {
        await activate('org.gnome.Settings');
        const window = openWindow('Small — Clip', 400, 300);
        window.present();
        check(await show(clip, 'Small — Clip', true), 'the small window is there');
        await until(async () => await activeTitle() === 'Small — Clip', 'it has the keyboard');
        window.destroy();
        lines[0].length = lines[1].length = 0;
    };
    const paste = () => clip.ask('Paste', new GLib.Variant('(tsu)', [number, 'ctrl-v', 3000]));
    await choose();
    equal((await paste())[0], 'unsure', 'the Shell does not ask');
    check(lines[0].includes('Ctrl+v'), 'the key arrives');
    // The keyboard goes to an ordinary window before the key arrives: there the Shell asks.
    await choose();
    await helper('Delay', '(i)', 60);
    await helper('AfterV', '(si)', EDITOR, 20);
    equal((await paste())[0], 'lost', 'the keyboard has moved');
    await sleep(200);
    equal(lines.flat().filter(key => key === 'Ctrl+v'), [], 'pastes in the two windows');
    await helper('Delay', '(i)', 0);
    // It has got the key without a question, and the release of the key goes to the ordinary window.
    await choose();
    await helper('SetGap', '(s)', '100');
    await helper('AfterV', '(si)', EDITOR, 20);
    equal((await paste())[0], 'unsure', 'the keyboard has moved after the key');
    await helper('SetGap', '(s)', '');
    equal([lines[0].includes('Ctrl+v'), lines[1].includes('Ctrl+v')], [true, false], 'the window that got the key');
    program.end();
    await copy.close();
    await listening[0];
    editor.end();
    await listening[1];
}));

test('Quick paste is switched off and on', () => withChoice(async ({clip, keys, choose, paste, typesLetter}) => {
    const pressed = () => clip.said.filter(({method}) => method === 'Pressed').length;
    const isOn = async count => {
        await until(() => clip.hellos.length === count, 'the extension connects', 3000);
        equal(await grab(clip, QUICK, HISTORY), ['quick', 'history'], 'granted');
    };
    // The helper sees only what the extension does after it has come itself.
    await setExtension(false);
    await setExtension(true);
    await isOn(2);
    await choose();
    equal((await paste())[0], 'sent', 'a paste before');

    const window = openWindow('Small — Clip', 400, 300);
    window.present();
    check(await show(clip, 'Small — Clip', true), 'the small window');
    for (const code of [CTRL, ALT, V])
        await helper('Key', '(ub)', code, true);
    await until(() => pressed() === 1, 'the hotkey');
    show(clip, 'There is no such window', true).catch(() => {}); // runs until the end
    await setExtension(false);
    await until(() => clip.closed === 2, 'the connection is closed');
    equal(await helper('Counts'), [0, 0], 'handlers and timers');
    await until(async () => (await helper('Keyboards'))[0] === 0, 'no keyboard is left');
    for (const [, accelerator] of [QUICK, HISTORY])
        check(await take(accelerator), `${accelerator} is free`);
    await helper('GiveBack');
    for (const code of [V, ALT, CTRL])
        await helper('Key', '(ub)', code, false);
    window.destroy();

    await setExtension(true);
    await isOn(3);
    await press(CTRL, ALT, V);
    await until(() => pressed() === 2, 'the hotkey works again');
    await choose();
    keys.length = 0;
    equal((await paste())[0], 'sent', 'a paste afterwards');
    await typesLetter('afterwards');
}));

run(ARGV);
