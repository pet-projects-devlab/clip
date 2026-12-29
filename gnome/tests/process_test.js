// What the extension finds out about a process, without a Shell.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {fileRunByMono, runningProgram} from '../extension/process.js';
import {check, equal, run, test, until} from './harness.js';

function read(commandLine, use = fileRunByMono) {
    const [file, stream] = Gio.File.new_tmp('clip-process-XXXXXX');
    stream.close(null);
    GLib.file_set_contents(file.get_path(), new TextEncoder().encode(commandLine.join('\0')));
    try {
        return use(file.get_path());
    } finally {
        file.delete(null);
    }
}

test('Command line of Mono in the extension', async () => {
    const cases = [
        [['/usr/bin/cli', '/usr/lib/keepass2/KeePass.exe', '-pw:hidden', 'Other.exe', ''], 'KeePass'],
        [['mono', '--debug', '--config', '/etc/some.exe', 'Сейф.EXE', ''], 'Сейф'],
        [['mono', ''], ''],
        [['mono', '--version', ''], ''],
        [['mono', '/usr/lib/KeeP'], ''], // cut
        [['mono', 'x'.repeat(100_000), ''], ''],
        [[''], ''],
    ];
    for (const [commandLine, expected] of cases)
        equal(read(commandLine), expected, commandLine.join(' ').slice(0, 80));
});

test('Process in the extension', async () => {
    const own = runningProgram(new Gio.Credentials().get_unix_pid());
    equal(own, {name: 'gjs-console', isRunByMono: false}, 'this one');
    const process = Gio.Subprocess.new(['cat'], Gio.SubprocessFlags.STDIN_PIPE);
    const pid = Number(process.get_identifier());
    await until(() => runningProgram(pid).name !== 'gjs-console', 'it has begun');
    check(runningProgram(pid).name !== '', 'another one is known');
    process.force_exit();
    process.wait(null);
    for (const nobody of [pid, 0, -1, undefined])
        equal(runningProgram(nobody), {name: '', isRunByMono: false}, `process ${nobody}`);

    const each = read(['/usr/bin/mono', '--debug', `/usr/lib/${'x'.repeat(60)}/KeePass.exe`, ''], file => {
        const begun = GLib.get_monotonic_time();
        for (let i = 0; i < 100; ++i)
            fileRunByMono(file);
        return (GLib.get_monotonic_time() - begun) / 100;
    });
    print(`    a command line of Mono takes ${each.toFixed(0)} microseconds`);
    check(each < 5000, 'the Shell does not wait for it');
});

run(ARGV);
