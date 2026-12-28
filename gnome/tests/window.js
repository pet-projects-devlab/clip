// A window of a program. window.js ID [TITLE]; each line of its input is a new title, and it ends with it. Prints "shown" and
// then every key that is pressed in it, with the modifiers that are held. TITLE "Alone": the shortcuts of the Shell are
// switched off while it has the keyboard.
import Gdk from 'gi://Gdk?version=4.0';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GioUnix from 'gi://GioUnix';
import Gtk from 'gi://Gtk?version=4.0';

const [id, firstTitle = 'Window'] = ARGV;
GLib.set_prgname(id);
const app = new Gtk.Application({application_id: id, flags: Gio.ApplicationFlags.NON_UNIQUE});
app.connect('activate', () => {
    const window = new Gtk.ApplicationWindow({application: app, title: firstTitle, default_width: 300, default_height: 200});
    const keys = new Gtk.EventControllerKey();
    const {CONTROL_MASK, SHIFT_MASK, ALT_MASK} = Gdk.ModifierType;
    keys.connect('key-pressed', (_keys, value, _code, state) => {
        print([[CONTROL_MASK, 'Ctrl'], [SHIFT_MASK, 'Shift'], [ALT_MASK, 'Alt']].filter(([mask]) => state & mask).map(([, name]) => name)
            .concat(Gdk.keyval_name(value)).join('+'));
        return true;
    });
    window.add_controller(keys);
    window.connect('notify::is-active', () => {
        if (firstTitle === 'Alone' && window.is_active)
            window.get_surface().inhibit_system_shortcuts(null);
    });
    window.present();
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
