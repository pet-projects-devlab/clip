// The extension inside a headless GNOME Shell; run-shell.sh starts both.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import {ask, check, equal, run, test} from './harness.js';
import {Offer, readBack} from './offer.js';

const UUID = 'clip@devlab.by';
const bus = Gio.DBus.session;
const askShell = (iface, method, args) => ask(bus, 'org.gnome.Shell', '/org/gnome/Shell', iface, method, args);

async function extension() {
    const [info] = await askShell('org.gnome.Shell.Extensions', 'GetExtensionInfo', new GLib.Variant('(s)', [UUID]));
    return info;
}

test('Shell loads the extension', async () => {
    const info = await extension();
    equal([info.state, info.error], [1, ''], 'state and error of the extension');
    const [version] = await askShell('org.freedesktop.DBus.Properties', 'Get', new GLib.Variant('(ss)', ['org.gnome.Shell', 'ShellVersion']));
    print(`    GNOME Shell ${version}`);
    check(info['shell-version'].includes(version.split('.')[0]), `${version} is in the extension's list`);

    const picture = Uint8Array.from({length: 300}, (_value, i) => i % 256);
    const offer = await Offer.of({'text/plain;charset=utf-8': 'Договор', 'application/x-bytes': picture});
    equal(new TextDecoder().decode(await readBack('text/plain;charset=utf-8')), 'Договор', 'text');
    equal([...await readBack('application/x-bytes')], [...picture], 'bytes');
    await offer.close();
});

run(ARGV);
