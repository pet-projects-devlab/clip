// The extension's side of the connection to `clip`, inside a headless GNOME Shell; the test plays `clip`.
import Gio from 'gi://Gio';

import {call, equal, run, sleep, test, until} from './harness.js';
import {PlayedClip} from './partner.js';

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

run(ARGV);
