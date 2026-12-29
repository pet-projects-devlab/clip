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
const ARRIVAL_STEP_MS = 5;
const ARRIVAL_MS = 1000; // for the last key, from its release to the window
// So long after the last key has gone to an X11 window, another one that gets the keyboard can get the key as well: the X
// server may deal with the change first. 66 ms have been seen.
const X11_MS = 150;

export class PasteSequence {
    // `shell` has now() in microseconds; later(ms, action), which gives a function that cancels it; gapMs(); isAllowed(),
    // whether the user has just used the asking program; isTaken(key, hasShift); activate(window), false if it has gone; isX11(window);
    // needsActivation(), whether no window or one of the asking program has the keyboard; isActive(window); isNormal(),
    // whether the Shell itself asks for nothing; hasMark(), of Clip on the clipboard; hasModifiers(), held down;
    // watch(key, hasShift, mayPass), which asks mayPass(isPress) each time before the Shell hands this combination to a window,
    // and gives a function that ends this, or null if somebody has the combination; key(code, isDown); dropKeyboard(), which releases
    // what it holds; log(text).
    constructor(shell) {
        this._shell = shell;
        // {window, combination, msLeft, begun, pressedAt, down, steps, cancelTimer, unwatch, isX11, fate, isOver, done}; fate: what became
        // of the last key when the Shell was about to hand it over; isOver: its release has come, too
        this._run = null;
    }

    get isRunning() {
        return this._run !== null;
    }

    // `done(result, pressedAt)` is called once, perhaps at once. "sent": the window got the last key; "unsure": nobody
    // knows who got it. With all others no window has got it.
    paste(window, keys, msLeft, done) {
        if (this._run) {
            done('busy', 0);
            return;
        }
        const combination = Object.hasOwn(COMBINATIONS, keys) ? COMBINATIONS[keys] : null;
        const {_shell: shell} = this;
        this._run = {
            window, combination, msLeft, begun: 0, pressedAt: 0, down: [], steps: [], cancelTimer: null, unwatch: null, isX11: false, fate: null, isOver: false, done,
        };
        this._guarded(() => {
            this._run.begun = shell.now();
            this._run.isX11 = shell.isX11(window);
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
            this._finish(!this._run.pressedAt ? 'cancelled' : this._isLoose() ? 'unsure' : this._run.fate ?? 'unsure');
    }

    // Another window has the keyboard now, or none.
    focusChanged() {
        if (this._run?.down.length > 0 || this._run?.pressedAt) {
            this._guarded(() => {
                if (this._shell.isActive(this._run.window))
                    return;
                if (this._isLoose())
                    this._run.fate = 'unsure';
                if (this._run.pressedAt)
                    this._awaitArrival();
                else
                    this._finish('lost');
            });
        }
    }

    // Whether the last key has gone to the window and could still get into another one.
    _isLoose() {
        const {fate, isX11, pressedAt} = this._run;
        return fate === 'sent' && isX11 && this._shell.now() < pressedAt + X11_MS * 1000;
    }

    // What is wrong now, or null.
    _fault(withModifiers = true) {
        const {_shell: shell} = this;
        return !shell.isNormal() ? 'mode'
            : !shell.isActive(this._run.window) ? 'not-active'
                : !shell.hasMark() ? 'clipboard'
                    : withModifiers && shell.hasModifiers() ? 'keys-down' : null;
    }

    // The same when keys are down already: the answer to it.
    _lastFault() {
        const fault = this._fault(false);
        return fault && fault !== 'clipboard' ? 'lost' : fault;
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
        this._run.unwatch = this._shell.watch(key, modifiers.includes(SHIFT), isPress => this._mayPass(isPress));
        if (!this._run.unwatch) {
            this._finish('taken');
            return;
        }
        this._run.steps = [
            ...modifiers.map(code => () => this._key(code, true)),
            () => {
                const fault = this._lastFault();
                if (fault) {
                    this._finish(fault);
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
            this._awaitArrival();
        else
            this._later(this._shell.gapMs(), () => this._next());
    }

    // The keys take a moment from here to the window, longer on a busy computer, and the keyboard can go elsewhere meanwhile.
    // So the last word is said here. Called from inside the Shell, for the press, perhaps again while it is repeated, and
    // for the release.
    _mayPass(isPress) {
        const {_run: run} = this;
        if (!run?.pressedAt)
            return true; // the user's own
        if (!isPress) {
            run.fate ??= 'unsure'; // some window has got the press without a question
            run.isOver = true;
        } else if (!run.fate) {
            try {
                run.fate = this._lastFault() ?? 'sent';
            } catch (error) {
                this._shell.log(`${error?.message ?? error}`);
                run.fate = 'lost';
            }
            if (run.fate === 'sent')
                run.pressedAt = this._shell.now(); // nothing asked for before can come from the window
        }
        return run.fate === 'sent' || run.fate === 'unsure';
    }

    // Releases what is still down and waits until it is known what became of the last key.
    _awaitArrival() {
        const {_run: run} = this;
        run.cancelTimer?.();
        run.steps = [];
        this._release(run.down);
        const until = this._shell.now() + ARRIVAL_MS * 1000;
        // Once more after the time is up: the Shell may have stood still, and the key waits behind this.
        const look = isUp => {
            if (run.isOver || isUp) {
                if (this._isLoose()) {
                    this._unwatch(run);
                    this._later(run.pressedAt / 1000 + X11_MS - this._shell.now() / 1000, () => look(isUp));
                } else {
                    this._finish(run.fate ?? 'unsure');
                }
                return;
            }
            const isLast = this._shell.now() >= until;
            this._later(ARRIVAL_STEP_MS, () => look(isLast));
        };
        look(false);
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
        const {_run: run} = this;
        this._run = null;
        run.cancelTimer?.();
        this._release(run.down);
        this._unwatch(run);
        run.done(result, run.pressedAt);
    }

    // Gives the combination back.
    _unwatch(run) {
        const {unwatch} = run;
        run.unwatch = null;
        try {
            unwatch?.();
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
        }
    }

    _release(down) {
        try {
            for (const code of down.splice(0).toReversed())
                this._shell.key(code, false);
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
            this._shell.dropKeyboard();
        }
    }

    _guarded(action) {
        try {
            action();
        } catch (error) {
            this._shell.log(`${error?.message ?? error}`);
            if (this._run)
                this._finish(this._run.pressedAt ? this._run.fate ?? 'unsure' : 'failed');
        }
    }
}
