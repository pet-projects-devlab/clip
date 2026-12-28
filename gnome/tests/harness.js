// A small test runner for gjs: the tests follow one another, and a check that fails throws.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

const tests = [];

// A test that takes longer than `ms` has failed.
export function test(name, body, ms = 40000) {
    tests.push({name, body, ms});
}

// The names in objects may come in any order.
const inOrder = (_name, value) => value !== null && typeof value === 'object' && !Array.isArray(value)
    ? Object.fromEntries(Object.entries(value).toSorted(([a], [b]) => a < b ? -1 : 1)) : value;

export function equal(actual, expected, what = 'value') {
    const [a, e] = [actual, expected].map(value => JSON.stringify(value, inOrder));
    if (a !== e)
        throw new Error(`${what}: got ${a}, expected ${e}`);
}

export function check(condition, what) {
    if (!condition)
        throw new Error(`not so: ${what}`);
}

export function sleep(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}

// Waits until the condition holds, and fails if it does not in this time.
export async function until(condition, what, ms = 5000) {
    const end = GLib.get_monotonic_time() + ms * 1000;
    while (!await condition()) {
        if (GLib.get_monotonic_time() > end)
            throw new Error(`not within ${ms} ms: ${what}`);
        await sleep(5);
    }
}

// `begin` is a method NAME_async or NAME of the object, and its result comes from the method `finish`.
export function call(object, begin, finish, ...values) {
    return new Promise((resolve, reject) => object[begin](...values, (_object, result) => {
        try {
            resolve(object[finish](result));
        } catch (error) {
            reject(error);
        }
    }));
}

// Calls a method on a bus and gives its results as a list.
export async function ask(bus, name, path, iface, method, args = null, fds = null, ms = 10000) {
    const [result, back] = await new Promise((resolve, reject) => bus.call_with_unix_fd_list(
        name, path, iface, method, args, null, Gio.DBusCallFlags.NONE, ms, fds, null, (_bus, answer) => {
            try {
                resolve(bus.call_with_unix_fd_list_finish(answer));
            } catch (error) {
                reject(error);
            }
        }));
    const values = result.recursiveUnpack();
    if (back)
        values.fds = back.steal_fds(); // get() would leave a second copy open
    return values;
}

export const askShell = (iface, method, args) => ask(Gio.DBus.session, 'org.gnome.Shell', '/org/gnome/Shell', iface, method, args);
// As GNOME does it for the lock screen.
export const setExtension = on => askShell('org.gnome.Shell.Extensions', on ? 'EnableExtension' : 'DisableExtension',
    new GLib.Variant('(s)', ['clip@devlab.by']));

// A program with its input and output; it ends with its input.
export class Program {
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

function inTime(promise, ms) {
    return new Promise((resolve, reject) => {
        const timer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            reject(new Error(`no end within ${ms} ms`));
            return GLib.SOURCE_REMOVE;
        });
        promise.then(resolve, reject).finally(() => {
            const source = GLib.MainContext.default().find_source_by_id(timer);
            source?.destroy();
        });
    });
}

// Runs the tests with these names, or all of them, and ends the program.
export function run(names) {
    const loop = GLib.MainLoop.new(null, false);
    let failed = 0;
    const all = async () => {
        const unknown = names.filter(name => !tests.some(each => each.name === name));
        if (unknown.length > 0) {
            printerr(`No such test: ${unknown.join(', ')}`);
            failed = 1;
            return;
        }
        for (const {name, body, ms} of tests.filter(each => names.length === 0 || names.includes(each.name))) {
            const start = GLib.get_monotonic_time();
            try {
                await inTime(body(), ms);
                print(`ok ${name} (${Math.round((GLib.get_monotonic_time() - start) / 1000)} ms)`);
            } catch (error) {
                ++failed;
                print(`FAILED ${name}\n    ${error}\n${error.stack}`);
            }
        }
    };
    all().finally(() => loop.quit());
    loop.run();
    System.exit(failed === 0 ? 0 : 1);
}
