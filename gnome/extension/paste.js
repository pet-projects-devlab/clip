// SPDX-License-Identifier: GPL-2.0-or-later
// Pastes into one window: checks that everything is right, twice, presses the keys and releases them whatever happens.
// Knows the Shell and the time only by the functions it is given.
const [CTRL, SHIFT] = [29, 54]; // positions on the keyboard, the same in every layout; the right Shift
const COMBINATIONS = {
    'ctrl-v': {modifiers: [CTRL], key: 47},
    'ctrl-shift-v': {modifiers: [CTRL, SHIFT], key: 47},
    'ctrl-shift-insert': {modifiers: [CTRL, SHIFT], key: 110},
};
const MOST_MS = 3000; // that may be left for a paste
const CHECK_MS = 1000; // for everything to become right
const AGAIN_MS = 20;
const SETTLE_MS = 30;

export class PasteSequence {
    // `shell` has now() in microseconds; later(ms, action), which gives a function that cancels it; gapMs(); isAllowed(),
    // whether the user has just used the asking program; isTaken(key, hasShift); activate(window), false if it has gone;
    // needsActivation(), whether no window or one of the asking program has the keyboard; isActive(window); isNormal(),
    // whether the Shell itself asks for nothing; hasMark(), of Clip on the clipboard; hasModifiers(), held down;
    // key(code, isDown); dropKeyboard(), which releases what it holds; log(text).
    constructor(shell) {
        this._shell = shell;
        this._run = null; // {window, combination, msLeft, begun, pressedAt, down, steps, cancelTimer, done}
    }

    get isRunning() {
        return this._run !== null;
    }

    // `done(result, pressedAt)` is called once, perhaps at once. Only "sent" means that the last key was pressed.
    paste(window, keys, msLeft, done) {
        if (this._run) {
            done('busy', 0);
            return;
        }
        const combination = Object.hasOwn(COMBINATIONS, keys) ? COMBINATIONS[keys] : null;
        const {_shell: shell} = this;
        this._run = {window, combination, msLeft, begun: 0, pressedAt: 0, down: [], steps: [], cancelTimer: null, done};
        this._guarded(() => {
            this._run.begun = shell.now();
            if (!combination || msLeft > MOST_MS || !shell.isAllowed())
                this._finish('refused');
            else if (shell.isTaken(combination.key, combination.modifiers.includes(SHIFT)))
                this._finish('taken');
            else if (shell.needsActivation() && !shell.activate(window))
                this._finish('gone');
            else
                this._check();
        });
    }

    // Before the last key nothing is pasted any more. After it the keys only have to be released, and that goes on.
    cancel() {
        if (this._run && !this._run.pressedAt)
            this._finish('cancelled');
    }

    // The extension stops: all at once.
    stop() {
        if (this._run)
            this._finish(this._run.pressedAt ? 'sent' : 'cancelled');
    }

    // Another window has the keyboard now, or none.
    focusChanged() {
        if (this._run?.down.length > 0) {
            this._guarded(() => {
                if (!this._shell.isActive(this._run.window))
                    this._finish(this._run.pressedAt ? 'sent' : 'lost');
            });
        }
    }

    // What is wrong now, or null.
    _fault(withModifiers = true) {
        const {_shell: shell} = this;
        return !shell.isNormal() ? 'mode'
            : !shell.isActive(this._run.window) ? 'not-active'
                : !shell.hasMark() ? 'clipboard'
                    : withModifiers && shell.hasModifiers() ? 'keys-down' : null;
    }

    _isLate() {
        return this._shell.now() - this._run.begun > this._run.msLeft * 1000;
    }

    _check() {
        const fault = this._fault();
        if (this._isLate())
            this._finish('late');
        else if (!fault)
            this._later(SETTLE_MS, () => this._begin());
        else if (this._shell.now() - this._run.begun >= CHECK_MS * 1000)
            this._finish(fault);
        else
            this._later(AGAIN_MS, () => this._check());
    }

    _begin() {
        const fault = this._isLate() ? 'late' : this._fault();
        if (fault) {
            this._finish(fault);
            return;
        }
        const {modifiers, key} = this._run.combination;
        this._run.steps = [
            ...modifiers.map(code => () => this._key(code, true)),
            () => {
                if (this._fault(false)) {
                    this._finish('lost');
                    return;
                }
                this._run.pressedAt = this._shell.now();
                this._key(key, true);
            },
            ...[key, ...modifiers.toReversed()].map(code => () => this._key(code, false)),
        ];
        this._next();
    }

    _next() {
        this._run.steps.shift()();
        if (!this._run)
            return;
        if (this._run.steps.length === 0)
            this._finish('sent');
        else
            this._later(this._shell.gapMs(), () => this._next());
    }

    _key(code, isDown) {
        const {down} = this._run;
        if (isDown)
            down.push(code); // first, so that it is released even if pressing it fails halfway
        this._shell.key(code, isDown);
        if (!isDown)
            down.splice(down.indexOf(code), 1);
    }

    _later(ms, action) {
        this._run.cancelTimer = this._shell.later(ms, () => {
            this._run.cancelTimer = null;
            this._guarded(action);
        });
    }

    // Releases the last key first, then the modifiers in turn.
    _finish(result) {
        const {down, pressedAt, cancelTimer, done} = this._run;
        this._run = null;
        cancelTimer?.();
        try {
            for (const code of down.toReversed())
                this._shell.key(code, false);
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
            this._shell.dropKeyboard();
        }
        done(result, pressedAt);
    }

    _guarded(action) {
        try {
            action();
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
            if (this._run)
                this._finish(this._run.pressedAt ? 'sent' : 'failed');
        }
    }
}
