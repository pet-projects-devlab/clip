// Calls GNOME Shell every 50 ms until its input ends, then prints the answer times in ms as a list.
import Gio from 'gi://Gio';
import GioUnix from 'gi://GioUnix';
import GLib from 'gi://GLib';

const loop = GLib.MainLoop.new(null, false);
const times = [];
const calls = GLib.timeout_add(GLib.PRIORITY_HIGH, 50, () => {
    const index = times.push(null) - 1; // null: no answer yet
    const start = GLib.get_monotonic_time();
    // Answered by the Shell's own JavaScript, not by a thread of GLib.
    Gio.DBus.session.call('org.gnome.Shell', '/org/gnome/Shell', 'org.gnome.Shell.Extensions', 'GetExtensionInfo',
        new GLib.Variant('(s)', ['clip@devlab.by']), null, Gio.DBusCallFlags.NONE, 60000, null, (bus, result) => {
            bus.call_finish(result);
            times[index] = (GLib.get_monotonic_time() - start) / 1000;
        });
    return GLib.SOURCE_CONTINUE;
});
const input = new Gio.DataInputStream({base_stream: GioUnix.InputStream.new(0, false)});
input.read_line_async(GLib.PRIORITY_DEFAULT, null, () => GLib.timeout_add(GLib.PRIORITY_DEFAULT, 300, () => {
    GLib.source_remove(calls); // a call made just before the end would have no answer
    GLib.timeout_add(GLib.PRIORITY_DEFAULT, 300, () => loop.quit());
    return GLib.SOURCE_REMOVE;
}));
loop.run();
print(JSON.stringify(times));
