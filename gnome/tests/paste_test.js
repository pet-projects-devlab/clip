// The sequence of a paste with a played Shell and a played clock, which note every key.
import {PasteSequence} from '../extension/paste.js';
import {check, equal, run, test} from './harness.js';

const [TARGET, OWN, OTHER] = [7, 1, 9]; // windows

class PlayedShell {
    constructor(state) {
        Object.assign(this, {time: 0, timers: [], keys: [], held: new Set(), activated: [], logged: [], calls: 0,
            active: OWN, windows: [TARGET, OTHER], allowed: true, taken: false, normal: true, mark: true, modifiers: false, failing: null,
            delay: 0, watched: null, isX11: false, unasked: '', isStuck: false, arrived: [], swallowed: 0}, state);
        this.sequence = new PasteSequence({
            now: () => this.time * 1000,
            later: (ms, action) => this.at(this.time + ms, action),
            gapMs: () => 20,
            isAllowed: () => this.allowed,
            isTaken: (key, hasShift) => this.taken === `${key} ${hasShift}`,
            needsActivation: () => this.active === OWN || this.active === 0,
            activate: window => {
                this.activated.push(window);
                if (!this.windows.includes(window))
                    return false;
                this.active = window;
                return true;
            },
            isActive: window => this.active === window,
            isX11: () => this.isX11,
            isNormal: () => this.normal,
            hasMark: () => this.mark,
            hasModifiers: () => this.modifiers,
            watch: (key, hasShift, mayPass) => {
                if (this.taken === 'at the last moment')
                    return null;
                this.watched = {key, hasShift, mayPass};
                return () => {
                    this.watched = null;
                    if (this.isStuck)
                        throw new Error('giving it back fails');
                };
            },
            key: (code, isDown) => {
                if (this.failing?.includes(++this.calls))
                    throw new Error('the key fails');
                this.keys.push(`${isDown ? '+' : '-'}${code}@${this.time}`);
                if (code === this.watched?.key)
                    this.at(this.time + this.delay, () => this.handOver(isDown));
                if (isDown)
                    this.held.add(code);
                else
                    this.held.delete(code);
            },
            dropKeyboard: () => {
                this.keys.push(`dropped@${this.time}`);
                this.held.clear();
            },
            log: text => this.logged.push(text),
        });
    }
    at(time, action) {
        const timer = {time, action};
        this.timers.push(timer);
        return () => {
            this.timers = this.timers.filter(each => each !== timer);
        };
    }
    // The last key has come through the Shell, which asks about it unless `unasked` is "both" or "press".
    handOver(isDown) {
        const isAsked = this.watched && this.unasked !== 'both' && (this.unasked !== 'press' || !isDown);
        let passes = true;
        try {
            passes = !isAsked || this.watched.mayPass(isDown);
        } catch {
            passes = false; // as GJS takes it
        }
        if (!passes)
            ++this.swallowed;
        else if (isDown)
            this.arrived.push(this.active);
    }
    // The keyboard goes to another window, and the Shell says so.
    focus(window) {
        this.active = window;
        this.sequence.focusChanged();
    }
    run() {
        while (this.timers.length > 0) {
            const next = this.timers.toSorted((a, b) => a.time - b.time)[0];
            this.timers = this.timers.filter(each => each !== next);
            this.time = Math.max(this.time, next.time); // an event may take long
            next.action();
        }
    }
}

const V = ['+29@30', '+47@50', '-47@70', '-29@90'];
// `events`: [ms, action], each before what the sequence does at that time. `end`: result, time, time of the last key.
// `arrived`: the windows that got the last key; the target if the result is "sent".
const ROWS = [
    {name: 'Ctrl+V', end: ['sent', 90, 50], keys: V},
    {name: 'Ctrl+Shift+V', combination: 'ctrl-shift-v', end: ['sent', 130, 70], keys: ['+29@30', '+54@50', '+47@70', '-47@90', '-54@110', '-29@130']},
    {name: 'Ctrl+Shift+Insert', combination: 'ctrl-shift-insert', end: ['sent', 130, 70], keys: ['+29@30', '+54@50', '+110@70', '-110@90', '-54@110', '-29@130']},
    {name: 'target already active', state: {active: TARGET}, end: ['sent', 90, 50], keys: V, activated: []},
    {name: 'no window active', state: {active: 0}, end: ['sent', 90, 50], keys: V},

    {name: 'client without a choice', state: {allowed: false}, end: ['refused', 0, 0], activated: []},
    {name: 'other keys', combination: 'ctrl-w', end: ['refused', 0, 0], activated: []},
    {name: 'name of a function as keys', combination: 'toString', end: ['refused', 0, 0], activated: []},
    {name: 'too much time asked for', msLeft: 3001, end: ['refused', 0, 0], activated: []},
    {name: 'shortcut on Ctrl+V', state: {taken: '47 false'}, end: ['taken', 0, 0], activated: []},
    {name: 'shortcut on Ctrl+Shift+Insert', combination: 'ctrl-shift-insert', state: {taken: '110 true'}, end: ['taken', 0, 0], activated: []},
    {name: 'shortcut on other keys', state: {taken: '47 true'}, end: ['sent', 90, 50], keys: V},
    {name: 'target has gone', state: {windows: [OTHER]}, end: ['gone', 0, 0]},

    {name: 'another program is active', state: {active: OTHER}, end: ['not-active', 1000, 0], activated: []},
    {name: 'overview, menu or dialog', state: {normal: false}, end: ['mode', 1000, 0]},
    {name: 'no mark of Clip', state: {mark: false}, end: ['clipboard', 1000, 0]},
    {name: 'modifier held', state: {modifiers: true}, end: ['keys-down', 1000, 0]},
    {name: 'the first fault counts', state: {normal: false, mark: false, modifiers: true}, end: ['mode', 1000, 0]},
    {name: 'modifier released in time', state: {modifiers: true}, events: [[600, shell => { shell.modifiers = false; }]],
        end: ['sent', 690, 650], keys: ['+29@630', '+47@650', '-47@670', '-29@690']},

    {name: 'another window while it settles', events: [[10, shell => shell.focus(OTHER)]], end: ['not-active', 30, 0]},
    {name: 'target closes while it settles', events: [[10, shell => { shell.windows = [OTHER]; shell.focus(OTHER); }]], end: ['not-active', 30, 0]},
    {name: 'dialog while it settles', events: [[10, shell => { shell.normal = false; }]], end: ['mode', 30, 0]},
    {name: 'another copy while it settles', events: [[10, shell => { shell.mark = false; }]], end: ['clipboard', 30, 0]},
    {name: 'modifier while it settles', events: [[10, shell => { shell.modifiers = true; }]], end: ['keys-down', 30, 0]},

    {name: 'another window after Ctrl', events: [[40, shell => shell.focus(OTHER)]], end: ['lost', 40, 0], keys: ['+29@30', '-29@40']},
    {name: 'target closes after Ctrl', events: [[40, shell => { shell.windows = [OTHER]; shell.focus(0); shell.focus(OTHER); }]],
        end: ['lost', 40, 0], keys: ['+29@30', '-29@40']},
    {name: 'another window after Shift', combination: 'ctrl-shift-v', events: [[60, shell => shell.focus(OTHER)]],
        end: ['lost', 60, 0], keys: ['+29@30', '+54@50', '-54@60', '-29@60']},
    {name: 'dialog after Ctrl', events: [[40, shell => { shell.normal = false; }]], end: ['lost', 50, 0], keys: ['+29@30', '-29@50']},
    {name: 'another copy after Ctrl', events: [[40, shell => { shell.mark = false; }]], end: ['clipboard', 50, 0], keys: ['+29@30', '-29@50']},
    {name: 'own Ctrl is no modifier of the user', events: [[40, shell => { shell.modifiers = true; }]], end: ['sent', 90, 50], keys: V},
    {name: 'the target is told once more that it is active', events: [[40, shell => shell.focus(TARGET)]], end: ['sent', 90, 50], keys: V},
    {name: 'another window after V', events: [[60, shell => shell.focus(OTHER)]], end: ['sent', 65, 50], keys: ['+29@30', '+47@50', '-47@60', '-29@60']},
    {name: 'another window after V with Shift', combination: 'ctrl-shift-v', events: [[80, shell => shell.focus(OTHER)]],
        end: ['sent', 85, 70], keys: ['+29@30', '+54@50', '+47@70', '-47@80', '-54@80', '-29@80']},
    {name: 'another window before V arrives', state: {delay: 30}, events: [[60, shell => shell.focus(OTHER)]],
        end: ['lost', 90, 50], keys: ['+29@30', '+47@50', '-47@60', '-29@60'], swallowed: 2},
    {name: 'another window before V arrives, with all keys up', state: {delay: 100}, events: [[95, shell => shell.focus(OTHER)]],
        end: ['lost', 170, 50], keys: V, swallowed: 2},
    {name: 'another window when V has arrived late', state: {delay: 30}, events: [[85, shell => shell.focus(OTHER)]],
        end: ['sent', 100, 80], keys: ['+29@30', '+47@50', '-47@70', '-29@85']},
    {name: 'dialog before V arrives', state: {delay: 30}, events: [[60, shell => { shell.normal = false; }]], end: ['lost', 100, 50], keys: V, swallowed: 2},
    {name: 'another copy before V arrives', state: {delay: 30}, events: [[60, shell => { shell.mark = false; }]], end: ['clipboard', 100, 50], keys: V, swallowed: 2},
    {name: 'a check fails when V arrives', state: {delay: 30}, events: [[60, shell => { Object.defineProperty(shell, 'mark', {get: () => { throw new Error('no clipboard'); }}); }]],
        end: ['lost', 100, 50], keys: V, swallowed: 2, faults: 1},
    {name: 'V is repeated', state: {delay: 30}, events: [[85, shell => shell.handOver(true)]], end: ['sent', 100, 80], keys: V, arrived: [TARGET, TARGET]},
    {name: 'V arrives late', state: {delay: 400}, end: ['sent', 470, 450], keys: V},
    {name: 'nobody asks about V', state: {unasked: 'both'}, end: ['unsure', 1095, 50], keys: V, arrived: [TARGET]},
    {name: 'nobody asks about V, only about its release', state: {unasked: 'press', delay: 30}, events: [[95, shell => shell.focus(OTHER)]],
        end: ['unsure', 100, 50], keys: V, arrived: [TARGET]},
    {name: 'the Shell stands still for longer than a second', state: {delay: 70}, events: [[100, shell => { shell.time = 2000; }]],
        end: ['sent', 2005, 2000], keys: V},
    {name: 'giving the combination back fails', state: {isStuck: true}, end: ['sent', 90, 50], keys: V, faults: 1},
    {name: 'somebody takes the combination at the last moment', state: {taken: 'at the last moment'}, end: ['taken', 30, 0]},
    {name: 'another window when only Ctrl is left', events: [[80, shell => shell.focus(OTHER)]], end: ['sent', 80, 50], keys: ['+29@30', '+47@50', '-47@70', '-29@80']},

    // The X server can deliver V after a change of the keyboard that came later.
    {name: 'X11 window', state: {isX11: true}, end: ['sent', 200, 50], keys: V},
    {name: 'X11, another window at once', state: {isX11: true}, events: [[51, shell => shell.focus(OTHER)]], end: ['unsure', 56, 50],
        keys: ['+29@30', '+47@50', '-47@51', '-29@51'], arrived: [TARGET]},
    {name: 'X11, another window and back', state: {isX11: true}, events: [[60, shell => shell.focus(OTHER)], [61, shell => shell.focus(TARGET)]],
        end: ['unsure', 65, 50], keys: ['+29@30', '+47@50', '-47@60', '-29@60'], arrived: [TARGET]},
    {name: 'X11, another window with all keys up', state: {isX11: true}, events: [[195, shell => shell.focus(OTHER)]], end: ['unsure', 195, 50], keys: V, arrived: [TARGET]},
    {name: 'X11, another window later', state: {isX11: true}, events: [[205, shell => shell.focus(OTHER)]], end: ['sent', 200, 50], keys: V},
    {name: 'X11, counted from the hand-over', state: {isX11: true, delay: 100}, events: [[295, shell => shell.focus(OTHER)]], end: ['unsure', 295, 150], keys: V, arrived: [TARGET]},
    {name: 'X11, another window before V arrives', state: {isX11: true, delay: 30}, events: [[60, shell => shell.focus(OTHER)]],
        end: ['lost', 90, 50], keys: ['+29@30', '+47@50', '-47@60', '-29@60'], swallowed: 2},
    {name: 'X11, stopped before it is certain', state: {isX11: true}, events: [[100, shell => shell.sequence.stop()]], end: ['unsure', 100, 50], keys: V, arrived: [TARGET]},

    {name: 'time is up while waiting', msLeft: 500, state: {modifiers: true}, end: ['late', 520, 0]},
    {name: 'time is up while it settles', msLeft: 100, state: {modifiers: true}, events: [[90, shell => { shell.modifiers = false; }]], end: ['late', 130, 0]},
    {name: 'no time left', msLeft: 0, end: ['late', 30, 0]},

    {name: 'cancelled while waiting', state: {modifiers: true}, events: [[500, shell => shell.sequence.cancel()]], end: ['cancelled', 500, 0]},
    {name: 'cancelled while it settles', events: [[10, shell => shell.sequence.cancel()]], end: ['cancelled', 10, 0]},
    {name: 'cancelled after Ctrl', events: [[40, shell => shell.sequence.cancel()]], end: ['cancelled', 40, 0], keys: ['+29@30', '-29@40']},
    {name: 'cancelled after V', events: [[60, shell => shell.sequence.cancel()]], end: ['sent', 90, 50], keys: V},
    {name: 'stopped while it settles', events: [[10, shell => shell.sequence.stop()]], end: ['cancelled', 10, 0]},
    {name: 'stopped after Ctrl, as by the lock screen', events: [[40, shell => { shell.normal = false; shell.sequence.stop(); }]],
        end: ['cancelled', 40, 0], keys: ['+29@30', '-29@40']},
    {name: 'stopped after V', events: [[60, shell => shell.sequence.stop()]], end: ['sent', 60, 50], keys: ['+29@30', '+47@50', '-47@60', '-29@60']},
    {name: 'stopped before V arrives', state: {delay: 30}, events: [[60, shell => shell.sequence.stop()]], end: ['unsure', 60, 50],
        keys: ['+29@30', '+47@50', '-47@60', '-29@60'], arrived: [TARGET]},

    {name: 'pressing Ctrl fails', state: {failing: [1]}, end: ['failed', 30, 0], keys: ['-29@30'], faults: 1},
    {name: 'pressing V fails', state: {failing: [2]}, end: ['unsure', 50, 50], keys: ['+29@30', '-47@50', '-29@50'], faults: 1},
    {name: 'releasing V fails', state: {failing: [3]}, end: ['sent', 70, 50], keys: ['+29@30', '+47@50', '-47@70', '-29@70'], faults: 1},
    {name: 'releasing fails twice', state: {failing: [3, 4]}, end: ['sent', 70, 50], keys: ['+29@30', '+47@50', 'dropped@70'], faults: 2},
    {name: 'a check fails', events: [[10, shell => { Object.defineProperty(shell, 'mark', {get: () => { throw new Error('no clipboard'); }}); }]],
        end: ['failed', 30, 0], faults: 1},
];

test('Sequence of a paste', async () => {
    const wrong = [];
    for (const {name, combination = 'ctrl-v', msLeft = 3000, state = {}, events = [], end, keys = [], activated = [TARGET], faults = 0, swallowed = 0,
        arrived = end[0] === 'sent' ? [TARGET] : []} of ROWS) {
        const shell = new PlayedShell(state);
        const ends = [];
        for (const [ms, action] of events)
            shell.at(ms, () => action(shell));
        if (state.active === TARGET || state.active === OTHER)
            equal(activated, [], `${name}: nothing to activate`);
        shell.sequence.paste(TARGET, combination, msLeft, (result, pressedAt) => ends.push([result, shell.time, pressedAt / 1000]));
        shell.run();
        const seen = {ends, keys: shell.keys, activated: shell.activated, faults: shell.logged.length, held: shell.held.size, isRunning: shell.sequence.isRunning,
            arrived: shell.arrived, swallowed: shell.swallowed, watched: shell.watched};
        const expected = {ends: [end], keys, activated, faults, held: 0, isRunning: false, arrived, swallowed, watched: null};
        if (JSON.stringify(seen) !== JSON.stringify(expected))
            wrong.push(`${name}\n      got      ${JSON.stringify(seen)}\n      expected ${JSON.stringify(expected)}`);
    }
    check(wrong.length === 0, `every row\n    ${wrong.join('\n    ')}`);

    // The combination is not kept for as long as an X11 window is watched.
    const slow = new PlayedShell({isX11: true});
    let isFree = false;
    slow.at(100, () => { isFree = slow.watched === null; });
    slow.sequence.paste(TARGET, 'ctrl-v', 3000, () => {});
    slow.run();
    check(isFree, 'the combination is free while the window is watched');

    // A second request while the first one runs, and one after it.
    const shell = new PlayedShell({});
    const results = [];
    const paste = () => shell.sequence.paste(TARGET, 'ctrl-v', 3000, result => results.push(result));
    paste();
    shell.at(60, paste);
    shell.run();
    equal([results, shell.keys], [['busy', 'sent'], V], 'two at the same time');
    paste();
    shell.run();
    equal([results.length, shell.keys.length], [3, 8], 'one after the other');
});

run(ARGV);
