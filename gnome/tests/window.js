// A window of a program. window.js ID [TITLE]; ends with its input.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GioUnix from 'gi://GioUnix';
import Gtk from 'gi://Gtk?version=4.0';

const [id, title = 'Window'] = ARGV;
GLib.set_prgname(id);
const app = new Gtk.Application({application_id: id, flags: Gio.ApplicationFlags.NON_UNIQUE});
app.connect('activate', () => {
    new Gtk.ApplicationWindow({application: app, title, default_width: 300, default_height: 200}).present();
    print('shown');
});
const input = new Gio.DataInputStream({base_stream: GioUnix.InputStream.new(0, false)});
input.read_line_async(GLib.PRIORITY_DEFAULT, null, () => app.quit());
app.run([]);
