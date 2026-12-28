// A window of a program. window.js ID [TITLE]; each line of its input is a new title, and it ends with it.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GioUnix from 'gi://GioUnix';
import Gtk from 'gi://Gtk?version=4.0';

const [id, firstTitle = 'Window'] = ARGV;
GLib.set_prgname(id);
const app = new Gtk.Application({application_id: id, flags: Gio.ApplicationFlags.NON_UNIQUE});
app.connect('activate', () => {
    new Gtk.ApplicationWindow({application: app, title: firstTitle, default_width: 300, default_height: 200}).present();
    print('shown');
});
const input = new Gio.DataInputStream({base_stream: GioUnix.InputStream.new(0, false)});
const readNext = () => input.read_line_async(GLib.PRIORITY_DEFAULT, null, (_input, result) => {
    const [title] = input.read_line_finish_utf8(result);
    if (title === null)
        return app.quit();
    app.active_window.title = title;
    readNext();
});
readNext();
app.run([]);
