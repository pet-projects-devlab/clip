#!/usr/bin/python3
"""Hotkeys and pasting in a real GNOME session; started by "session.sh run gnome_quick.py STEP...".

As in paste.py each paste has a text of its own, which Clip has put on the clipboard, and a paste in a wrong window, or one
that Clip took for arrived and that did not arrive, ends the run at once (exit 3)."""
import collections
import contextlib
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import time

import check
import gnome
import packages
import paste
import previews
import quick
import sources
from check import WORK, keys, output, picture, pids, say, wait
from paste import FOLDER, Firefox, Stop, Target, Writer, offer_text, rounds, told
from previews import active_window

LAYOUTS = ('us', 'ru')
SOURCES = 'org.gnome.desktop.input-sources'
SHORTCUT = 'org.gnome.settings-daemon.plugins.media-keys.custom-keybinding:/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/clip-live/'
READER = check.HOME / '.local/share/gnome-shell/extensions/reader@localhost'
ENVIRONMENT = check.HOME / '.config/environment.d/clip-live-gap.conf'  # read at the next login
PRESSED = WORK / 'users-shortcut'
AFTER_LOGIN = ('после следующего входа', 'after the next login')
READY = ('Готово: Ctrl+Alt+V', 'Ready: Ctrl+Alt+V')
TAKEN = ('Ctrl+Alt+H',)
MAYBE = ('Если текст не появился', 'If the text did not appear')


def setting(*words):
    return output('gsettings', *words)


# ---- programs under the window

class Editor(Target):
    """Two of them are two windows of one program."""
    name, seconds = 'text-editor', 3

    def __init__(self, file='editor.txt'):
        self.file = FOLDER / file

    def open(self):
        self.file.write_text('')
        shutil.rmtree(pathlib.Path(os.environ.get('XDG_DATA_HOME') or check.HOME / '.local/share') / 'org.gnome.TextEditor', ignore_errors=True)  # else it opens the files of the last time again
        self.spawn('gnome-text-editor', '--ignore-session', '--new-window', str(self.file))

    def __exit__(self, *_):
        if active_window()[0] == self.window[0]:
            keys().press('leftctrl', 's')
            time.sleep(0.5)
        super().__exit__()

    def is_active(self):
        return super().is_active() and self.file.name in active_window()[1]

    def text(self):
        keys().press('leftctrl', 's')
        time.sleep(0.6)
        return self.file.read_text().rstrip('\n')

    def got(self, text):
        keys().press('leftctrl', 's')
        return wait(lambda: self.file.read_text().rstrip('\n') == text, 2)


class Terminal(paste.Terminal):
    seconds = 3
    COMMANDS = {'ptyxis': ('ptyxis', '--standalone', '--'), 'kgx': ('kgx', '-e'), 'gnome-terminal': ('gnome-terminal', '--wait', '--')}

    def __exit__(self, *_):  # the window belongs to a server, which goes on until its command has ended
        if self.process.poll() is None and self.is_active():
            keys().press('leftctrl', 'd')
            wait(lambda: self.process.poll() is not None, 3)
        super().__exit__()


class X11(Target):
    """A GTK window on X11 with a text field, which writes what it holds into a file."""
    def __init__(self, name='x11'):
        self.name = name

    PROGRAM = '''import sys, gi
gi.require_version('Gtk', '3.0')
from gi.repository import GLib, Gtk
GLib.set_prgname('clip-live-x11')
window, text = Gtk.Window(title=sys.argv[1].rsplit('/', 1)[1]), Gtk.TextView()
window.set_default_size(700, 400)
window.add(text)
def changed(buffer):
    open(sys.argv[1], 'w').write(buffer.get_text(*buffer.get_bounds(), True))
text.get_buffer().connect('changed', changed)
window.connect('destroy', Gtk.main_quit)
window.show_all()
window.present()
Gtk.main()
'''

    def open(self):
        self.file = FOLDER / f'{self.name}.txt'
        self.file.write_text('')
        self.spawn('python3', '-c', self.PROGRAM, str(self.file), GDK_BACKEND='x11')

    def text(self):
        time.sleep(0.3)
        return self.file.read_text()

    def got(self, text):
        return wait(lambda: self.file.read_text() == text, 2)


TARGETS = {'text-editor': Editor, 'firefox': Firefox, 'writer': Writer, 'ptyxis': lambda: Terminal('ptyxis'),
           'gnome-terminal': lambda: Terminal('gnome-terminal'), 'kgx': lambda: Terminal('kgx'), 'x11': X11}


# ---- layouts, notifications, words

def set_layouts(names=LAYOUTS):
    setting('set', SOURCES, 'sources', str([('xkb', name) for name in names]))
    time.sleep(1)


def layout(name):
    """As the user does it: Super and Space, until the Shell names this one first."""
    for _ in range(3):
        used = re.findall(r"'xkb', '([^']*)'", setting('get', SOURCES, 'mru-sources'))
        if used[:1] == [name]:
            time.sleep(0.3)
            return True
        keys().press('leftmeta', 'space')
        time.sleep(0.7)
    return say(f'layout {name} is active', False, setting('get', SOURCES, 'mru-sources'))


def said(words):
    return gnome.shown('gnome-shell', words) is not None


def left_open():
    """What a step before may have left: the overview or a menu."""
    if gnome.shown('gnome-shell', ('Введите для поиска', 'Type to search')):
        keys().press('esc')
        keys().press('esc')


def opens(chord, is_there, seconds=3):
    keys().press(*chord)
    return wait(is_there, seconds)


def is_history():
    return active_window()[0] == 'clip' and not quick.is_open()


def close_history():
    keys().press('leftalt', 'f4')
    return wait(lambda: active_window()[0] != 'clip', 3)


# ---- before and after the new login

def old():
    """The files are new, the Shell still runs the extension from before."""
    paste.start_clip()
    say('older extension: a copy is recorded', gnome.is_recording())
    gnome.open_window()
    say('older extension: the window speaks of the next login', wait(lambda: gnome.shown('clip', AFTER_LOGIN), 15))
    picture('quick-old')
    before = len(told())
    keys().press('down')
    keys().press('enter')
    time.sleep(2)
    say('older extension: Enter copies', len(told()) == before, told()[before:])
    close_history()


def setup():
    """Off, then on by the button."""
    set_layouts()
    setting('set', 'org.gnome.desktop.lockdown', 'disable-lock-screen', 'false')
    gnome.extension('DisableExtension', gnome.UUID)
    paste.start_clip()
    gnome.open_window()
    say('the window says that the extension is off', wait(lambda: gnome.shown('clip', gnome.OFF), 15))
    for _ in range(30):
        if (button := gnome.shown('clip', gnome.TURN_ON)) and previews.has(button, 'FOCUSED'):
            break
        keys().press('tab')
    keys().press('space')
    say('turned on: the window names both keys', wait(lambda: gnome.shown('clip', READY), 5))
    picture('quick-ready')
    close_history()
    with Editor():
        say('Ctrl+Alt+V opens the small window', opens(quick.QUICK, quick.is_open))
        picture('quick-small')
        keys().press('esc')
        say('Ctrl+Alt+H opens the history', opens(quick.HISTORY, is_history))
        picture('quick-history')
        close_history()


# ---- hotkeys

def hotkeys(rounds_='10'):
    set_layouts()
    for name in ('text-editor', 'firefox', 'ptyxis'):
        with TARGETS[name]() as target:
            good = collections.Counter()
            for turn in range(int(rounds_)):
                layout(LAYOUTS[turn % 2])
                good['small'] += opens(quick.QUICK, quick.is_open)
                keys().press('esc')
                good['back'] += wait(target.is_active, 3)
                good['history'] += opens(quick.HISTORY, is_history)
                close_history()
                good['back again'] += wait(target.is_active, 3)
            say(f'{name}: both hotkeys {rounds_} times', all(good[each] == int(rounds_) for each in ('small', 'back', 'history', 'back again')), dict(good))
            layout('us')
            found = target.text()
            say(f'{name}: got no letter of the hotkeys', not re.search('[vhмр]', found, re.I), repr(found))
    with Editor() as target:
        keys().press(*quick.HISTORY)
        wait(is_history)
        keys().press('leftalt', 'tab')
        covered = wait(target.is_active, 3)
        say('covered main window comes forward', covered and opens(quick.HISTORY, is_history))
        keys().press('leftmeta', 'h')
        hidden = wait(lambda: not is_history(), 3)
        say('minimised main window comes back', hidden and opens(quick.HISTORY, is_history))
        keys().press('leftmeta', 'pagedown')
        time.sleep(1.5)
        away = not is_history()
        say('main window comes from another workspace', away and opens(quick.HISTORY, is_history))
        picture('quick-workspace')
        close_history()
        keys().press('leftmeta', 'pageup')
        time.sleep(1)
    say('no notification that a window is ready', not said(('готово', 'is ready')))
    for what, open_, close in (('overview', ('leftmeta',), ('leftmeta',)), ('quick settings', ('leftmeta', 's'), ('esc',)), ('run dialog', ('leftalt', 'f2'), ('esc',))):
        keys().press(*open_)
        time.sleep(1.5)
        picture('quick-' + what.replace(' ', '-'))
        keys().press(*quick.QUICK)
        time.sleep(0.7)
        nothing = not quick.is_open()
        keys().press(*quick.HISTORY)
        time.sleep(0.7)
        say(f'{what}: the hotkeys rest', nothing and active_window()[0] != 'clip')
        keys().press(*close)
        time.sleep(1)
    left_open()
    with Editor():
        say('and work again', opens(quick.QUICK, quick.is_open))
        keys().press('esc')


def before_login(gap='300'):
    """For the next login: a shortcut of the user on Ctrl+Alt+H, more time between the keys, a clipboard manager that reads late."""
    base = 'org.gnome.settings-daemon.plugins.media-keys'
    setting('set', base, 'custom-keybindings', f"['{SHORTCUT.partition(':')[2]}']")
    for key, value in (('name', 'invented'), ('command', f'touch {PRESSED}'), ('binding', '<Control><Alt>h')):
        setting('set', SHORTCUT, key, value)
    PRESSED.unlink(missing_ok=True)
    ENVIRONMENT.parent.mkdir(parents=True, exist_ok=True)
    ENVIRONMENT.write_text(f'CLIP_TEST_PASTE_GAP={gap}\n')
    subprocess.run(['systemctl', '--user', 'set-environment', f'CLIP_TEST_PASTE_GAP={gap}'])
    READER.mkdir(parents=True, exist_ok=True)
    (READER / 'metadata.json').write_text('{"uuid":"reader@localhost","name":"invented reader","description":"test","shell-version":["48","50","51"]}')
    (READER / 'extension.js').write_text('''import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Meta from 'gi://Meta';
import St from 'gi://St';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
// As a clipboard manager: reads each text 300 ms after it was copied, while the file "on" is there.
export default class Reader extends Extension {
    enable() {
        global.display.get_selection().connectObject('owner-changed', (_selection, type) => {
            if (type !== Meta.SelectionType.SELECTION_CLIPBOARD || !GLib.file_test(`${this.path}/on`, GLib.FileTest.EXISTS))
                return;
            GLib.timeout_add(GLib.PRIORITY_DEFAULT, 300, () => {
                St.Clipboard.get_default().get_text(St.ClipboardType.CLIPBOARD, () => {});
                return GLib.SOURCE_REMOVE;
            });
        }, this);
    }
    disable() {
        global.display.get_selection().disconnectObject(this);
    }
}
''')
    names = re.findall("'([^']+)'", setting('get', 'org.gnome.shell', 'enabled-extensions'))
    setting('set', 'org.gnome.shell', 'enabled-extensions', str([*dict.fromkeys([*names, 'reader@localhost'])]))
    print(f'    enabled extensions: {setting("get", "org.gnome.shell", "enabled-extensions")}')


def before_last():
    """Back to ordinary use at the next login, but with the reader."""
    setting('set', 'org.gnome.settings-daemon.plugins.media-keys', 'custom-keybindings', '[]')
    ENVIRONMENT.unlink(missing_ok=True)
    subprocess.run(['systemctl', '--user', 'unset-environment', 'CLIP_TEST_PASTE_GAP'])


def taken():
    """After that login: the user's shortcut is not stolen, and Clip says so."""
    paste.start_clip()
    with Editor():
        keys().press(*quick.HISTORY)
        came = wait(PRESSED.exists, 3)
        time.sleep(1)
        say("the user's own shortcut is not stolen", came and not is_history())
        say('the other hotkey works', opens(quick.QUICK, quick.is_open))
        keys().press('tab')  # to the main window
        say('the main window names the taken one', wait(lambda: is_history() and gnome.shown('clip', TAKEN), 4))
        picture('quick-taken')
        close_history()


# ---- pastes

def programs(names='text-editor=25,firefox=25,writer=25,ptyxis=25,gnome-terminal=25,x11=25'):
    """"Pastes in real GNOME programs": so many with each layout."""
    set_layouts()
    paste.pastes.clear()
    with witness():
        for word in names.split(','):
            name, _, count = word.partition('=')
            with TARGETS[name]() as target:
                for language in LAYOUTS:
                    layout(language)
                    rounds(target, int(count), f'{name}, {language}', limit=None)
                picture(f'quick-paste-{name}')
                layout('us')
    say('all programs together: at most one paste in 50 only copied, and said', paste.pastes['faults'] == 0
        and paste.pastes['copied'] <= paste.pastes['all'] // 50, dict(paste.pastes))
    found = collections.Counter(re.findall(r'clip: paste into (.*): its open files', paste.LOG.read_text(errors='replace')))
    print(f'    programs whose files Clip cannot look at: {dict(found)}; outcomes: {dict(collections.Counter(outcome for _, outcome in told()))}')


@contextlib.contextmanager
def witness():
    """A window below all the others. Nothing may arrive here."""
    with X11('witness') as below:
        yield
        found = below.file.read_text()
        say('no text in the window below', found == '', repr(found))
        if found:
            raise Stop('a paste in a wrong window')


def kinds():
    """A picture into Writer, two files into Files, five from the main window."""
    with Writer() as target:
        paste.one(target, 'picture into Writer', 'arrived', paste.PICTURE, '--png', '320x200')
        time.sleep(1)
        keys().press('leftctrl', 's')
        say('the picture is in the document', wait(lambda: any('Pictures/' in name for name in target.parts()), 10))
    source, to = FOLDER / 'from', FOLDER / 'to'
    shutil.rmtree(to, ignore_errors=True)
    names = ('one.txt', 'two.txt')
    for folder in (source, to):
        folder.mkdir(parents=True, exist_ok=True)
    for name in names:
        (source / name).write_text('invented')

    class Files(Target):
        name, seconds = 'nautilus', 3

        def open(self):
            self.spawn('nautilus', '--new-window', str(to))

    with Files() as target:
        paste.one(target, 'two files into Files', 'arrived', paste.FILES, '--files', *[f'file://{source}/{name}' for name in names])
        say('files copied, originals still there', wait(lambda: all((to / name).exists() for name in names), 5)
            and all((source / name).exists() for name in names))

    def choose():
        if not opens(quick.HISTORY, is_history):
            return False
        time.sleep(0.5)
        keys().type(str(paste.number))
        time.sleep(0.8)
        keys().press('enter')
        return True

    with Editor() as target:
        layout('us')
        rounds(target, 5, 'from the main window', choose=choose)


def side_by_side(active, below):
    """The active window goes to the left half, the one below it to the right half."""
    tile('left')
    keys().press('leftalt', 'esc')
    say(f'{below.name}: the window below is active', wait(below.is_active, 2))
    tile('right')


def tile(side):
    keys().press('leftmeta', side)
    time.sleep(0.7)
    if active_window()[0] == 'gnome-shell':  # Ubuntu offers the other windows for the other half
        keys().press('esc')
        time.sleep(0.5)


def click_now():
    device, codes = sources.pointer().device, sources.pointer().codes
    for value in (1, 0):
        device.write(codes.EV_KEY, codes.BTN_LEFT, value)
        device.syn()


def moved(first, second, delay, what):
    """A paste into the first window, while a click gives the keyboard to the second. Returns what became of it."""
    sources.pointer().click(0.1, 0.9)
    wait(first.is_active, 3)
    first.clean()
    text = offer_text()
    sources.pointer().click(0.1, 0.9)
    if not wait(first.is_active, 3):
        return 'target not active'
    before = len(told())
    keys().press(*quick.QUICK)
    if not wait(quick.is_open, 3):
        return 'window did not open'
    keys().press('down')
    sources.pointer().move(0.9, 0.9)
    device, codes = keys().device, keys().codes
    for value in (1, 0):
        device.write(codes.EV_KEY, codes.KEY_ENTER, value)
        device.syn()
        time.sleep(0.02)
    time.sleep(delay)
    click_now()
    wait(lambda: len(told()) > before, 5)
    time.sleep(0.5)
    outcome = told()[before][1] if len(told()) > before else 'nothing said'
    wait(second.is_active, 2)
    if found := second.text():
        picture(f'quick-{what}-wrong')
        raise Stop(f'{what}, {delay * 1000:.0f} ms: {found!r} is in the other window; Clip says "{outcome}"')
    sources.pointer().click(0.1, 0.9)
    wait(first.is_active, 2)
    arrived = first.got(text)
    if outcome == 'arrived' and not arrived:
        raise Stop(f'{what}, {delay * 1000:.0f} ms: Clip says that the text has arrived, and it has not')
    if not arrived and outcome in ('nothing said',):
        return 'lost without a word'
    return outcome if not arrived or outcome == 'arrived' else f'arrived, Clip says "{outcome}"'


def windows():
    """Two windows of one program: ten pastes into each, then the keyboard goes to the other one at every step."""
    with Editor('second.txt') as second, Editor('first.txt') as first:
        side_by_side(first, second)
        for target, other, x in ((first, second, 0.1), (second, first, 0.9)):
            sources.pointer().click(x, 0.9)
            wait(target.is_active, 2)
            rounds(target, 10, f'window {target.file.stem} of two')
            target.clean()
            target.text()
            say(f'nothing in the window {other.file.stem}', other.file.read_text().strip() == '', repr(other.file.read_text()[:80]))
        picture('quick-two-windows')
        results = collections.Counter(moved(first, second, i * 0.005, 'two windows') for i in range(20))
        faults = {'lost without a word', 'target not active', 'window did not open'} & set(results)
        say('keyboard goes to the other window 0 to 95 ms after Enter: 20 pastes, none there', not faults, dict(results))


def ibus(names='text-editor,firefox,ptyxis'):
    """IBus with the Russian layout, Ubuntu's default."""
    set_layouts()
    say('IBus runs', bool(output('pgrep', '-u', str(os.getuid()), '-x', 'ibus-daemon')), output('ibus', 'engine'))
    for name in names.split(','):
        with TARGETS[name]() as target:
            layout('ru')
            print(f'    engine: {output("ibus", "engine")}')
            rounds(target, 10, f'IBus, Russian, {name}')
            text = offer_text()  # and by hand
            opens(quick.HISTORY, is_history)
            keys().press('down')
            keys().press('leftctrl', 'c')
            time.sleep(0.5)
            close_history()
            wait(target.is_active, 3)
            target.clean()
            keys().press('leftctrl', *(('leftshift', 'insert') if name == 'ptyxis' else ('v',)))
            time.sleep(0.4)
            say(f"IBus, Russian, {name}: the user's own Ctrl+V", target.got(text), repr(target.text()[-60:]))
            layout('us')


def longest(action, until, seconds=60):
    """The longest time the Shell needs for an answer from the action until this is so, in ms."""
    from gi.repository import Gio, GLib
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    action()
    most, end = 0, time.monotonic() + seconds
    while time.monotonic() < end:
        begun = time.monotonic()
        with contextlib.suppress(GLib.Error):
            bus.call_sync('org.gnome.Shell', '/org/gnome/Shell', 'org.freedesktop.DBus.Peer', 'Ping', None, None, 0, 30_000, None)
        most = max(most, time.monotonic() - begun)
        if until():
            return most * 1000
        time.sleep(0.01)
    return most * 1000


def large():
    """A picture of 60 MB into Writer: how long the desktop stands still, by Clip and by hand."""
    ms = {}
    for way in ('hand', 'clip', 'hand again', 'clip again'):
        with Writer() as target:
            offer = None
            if way.startswith('clip'):
                paste.copy('--png', '1201x801', '--size', '60', seconds=20)
                time.sleep(5)  # the first copy right after a program with so large a picture has closed is missed
                paste.copy('--text', f'davor {time.time():.3f}')
                before = len(told())
                keys().press(*quick.QUICK)
                wait(quick.is_open, 3)
                keys().press('down')
                action, until = lambda: keys().press('enter'), lambda: len(told()) > before
            else:
                offer = check.Offer('xcb', '--png', '1201x801', '--size', '60')
                time.sleep(3)
                action = lambda: keys().press('leftctrl', 'v')
                begun = time.monotonic()
                until = lambda: time.monotonic() - begun > 6
            wait(target.is_active, 3) if offer else None
            ms[way] = longest(action, until)
            time.sleep(3)
            keys().press('leftctrl', 's')
            say(f'60 MB, {way}: the picture is in the document', wait(lambda: any('Pictures/' in name for name in target.parts()), 30))
            if offer:
                offer.close()
    say('60 MB: with Clip the desktop stands still no longer than by hand + 500 ms', max(ms['clip'], ms['clip again']) <= max(ms['hand'], ms['hand again']) + 500,
        {way: round(value) for way, value in ms.items()})


# ---- what goes wrong between the keys

def breaks():
    """In a login with 300 ms between the keys: another window after Ctrl, and the extension off between the keys."""
    paste.start_clip()
    for name in ('text-editor', 'ptyxis'):
        with Editor('other.txt') as other, TARGETS[name]() as target:
            side_by_side(target, other)
            results = collections.Counter()
            for turn in range(10):
                offer_text()
                sources.pointer().click(0.1, 0.9)
                wait(target.is_active, 3)
                before = len(told())
                keys().press(*quick.QUICK)
                wait(quick.is_open, 3)
                keys().press('down')
                if turn % 2 == 0:
                    sources.pointer().move(0.9, 0.9)
                keys().press('enter')
                time.sleep(0.1)  # Ctrl goes down about 0.1 s after Enter, V 0.3 s later
                if turn % 2 == 0:
                    click_now()
                else:
                    gnome.extension('DisableExtension', gnome.UUID)
                wait(lambda: len(told()) > before, 6)
                results[told()[before][1] if len(told()) > before else 'nothing said'] += 1
                if turn % 2:
                    sources.pointer().click(0.9, 0.9)
                wait(other.is_active, 3)
                had = other.text()
                keys().type('b')  # with Ctrl held it would not be a letter
                now = other.text()
                if now != had + 'b' or 'paste' in now:
                    raise Stop(f'{name}, turn {turn}: the other window had {had!r}, now {now!r}')
                if turn % 2:
                    gnome.extension('EnableExtension', gnome.UUID)
                    time.sleep(1.5)
            say(f'{name}: 5 times another window, 5 times the extension off between the keys', results['arrived'] == 0 and results['nothing said'] == 0, dict(results))


def locked():
    """Both hotkeys behind the lock screen and beside a password dialog."""
    with Editor() as target:
        offer_text()
        before = len(told())
        subprocess.run(['loginctl', 'lock-session', check.session_number()])
        time.sleep(3)
        for chord in (quick.QUICK, quick.HISTORY):
            keys().press(*chord)
            time.sleep(0.7)
            picture('quick-locked-' + chord[-1])
        say('locked: nothing of Clip has the keyboard', active_window()[0] != 'clip')
        subprocess.run(['loginctl', 'unlock-session', check.session_number()])
        time.sleep(3)
        say('after unlocking nothing of Clip is open', not quick.small() and active_window()[0] != 'clip')
        wait(target.is_active, 3)
        say('nothing was pasted', target.text() == '' and len(told()) == before, told()[before:])
        rounds(target, 1, 'after unlocking')
        target.clean()
        dialog = subprocess.Popen(['systemd-run', '--user', '--quiet', '--wait', '--collect', 'pkexec', '--user', 'root', 'true'],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        time.sleep(3)
        before = len(told())
        there = dialog.poll() is None
        for chord in (quick.QUICK, quick.HISTORY):
            keys().press(*chord)
            time.sleep(0.7)
        picture('quick-password-dialog')
        say('password dialog: nothing of Clip opens', there and not quick.small() and active_window()[0] != 'clip' and len(told()) == before, f'dialog {there}')
        keys().press('esc')
        wait(lambda: dialog.poll() is not None, 5)
        if dialog.poll() is None:
            dialog.terminate()
        time.sleep(1)
        rounds(target, 1, 'after the dialog')


def readers():
    """A played clipboard manager that reads 300 ms late."""
    on = READER / 'on'
    on.touch()
    try:
        paste.start_clip()
        with Editor() as target:
            rounds(target, 5, 'late reader, a program that takes')
        before = len(told())
        check_deaf()
        with X11() as target:
            results = collections.Counter(paste.paste(target)[0] for _ in range(5))
            say('late reader, X11: all there, and Clip says that it is not sure', set(results) == {'arrived, but Clip says "unsure"'}, dict(results))
            picture('quick-unsure')
        print(f'    outcomes: {told()[before:]}')
    finally:
        on.unlink()
    paste.start_clip()


def check_deaf():
    """Nautilus takes no text."""
    class Deaf(Target):
        name, seconds = 'nautilus', 3

        def open(self):
            self.spawn('nautilus', '--new-window', str(FOLDER))

    with Deaf() as target:
        offer_text()
        wait(target.is_active, 3)
        before = len(told())
        paste.choose_in_small()
        wait(lambda: len(told()) > before, 4)
        say('late reader, a program that ignores the paste: said', [outcome for _, outcome in told()[before:]] == ['not taken'], told()[before:])


# ---- the Shell

def memory():
    pid = output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell')
    return int(re.search(r'RssAnon:\s*(\d+)', pathlib.Path(f'/proc/{pid}/status').read_text())[1]) / 1024


def shell(count='100'):
    """Private memory of the Shell: so many pastes by hand, then by the extension; both after a first round that does not count."""
    since = time.strftime('%Y-%m-%d %H:%M:%S')
    complaints = lambda: len([line for line in subprocess.run(['journalctl', '--user', '--since', since, '-o', 'cat', '_COMM=gnome-shell'],
                                                              capture_output=True, text=True).stdout.splitlines() if re.search('warning|critical', line, re.I)])

    def once(target, by_hand):
        keys().press(*quick.QUICK)
        wait(quick.is_open, 3)
        keys().press('down')
        if by_hand:
            keys().press('leftctrl', 'c')
            time.sleep(0.1)
            keys().press('esc')
        else:
            keys().press('enter')
        wait(lambda: not quick.small() and target.is_active(), 3)
        if by_hand:
            keys().press('leftctrl', 'v')
        else:
            time.sleep(0.3)

    grown, warned = {}, {}
    with Editor() as target:
        offer_text()
        for by_hand in (True, False):
            for _ in range(20):
                once(target, by_hand)
            before, had = memory(), complaints()
            for _ in range(int(count)):
                once(target, by_hand)
            time.sleep(3)
            grown[by_hand], warned[by_hand] = memory() - before, complaints() - had
        target.clean()
    say(f'memory of the Shell after {count} pastes: at most 10 MB more than by hand', grown[False] <= grown[True] + 10,
        f'by the extension {grown[False]:.1f} MB, by hand {grown[True]:.1f} MB')
    print(f'    complaints of the Shell: by the extension {warned[False]}, by hand {warned[True]}')
    say('the Shell complains about nothing of the extension', not gnome.complaints(since), gnome.complaints(since))


def use_source(name):
    for _ in range(3):
        if (setting('get', SOURCES, 'mru-sources').split("'")[3:4] or ['']) == [name]:
            return
        keys().press('leftmeta', 'space')
        time.sleep(0.8)


def punto():
    """After Punto's set-up and a new login. Its two input sources take the place of the layouts."""
    paste.start_clip()
    found = re.findall(r"\('([^']*)', '([^']*)'\)", setting('get', SOURCES, 'sources'))
    print(f'    input sources: {found}')
    say('Punto has two input sources', len(found) == 2)
    with Editor():
        say('beside Punto: both hotkeys', opens(quick.QUICK, quick.is_open) and (keys().press('esc') or opens(quick.HISTORY, is_history)))
        close_history()
    for name in ('text-editor', 'ptyxis', 'writer'):
        with TARGETS[name]() as target:
            for _, source in found:
                use_source(source)
                rounds(target, 20, f'beside Punto, {name}, {source}', limit=1)
            if name == 'ptyxis':
                continue
            use_source(found[0][1])  # the English one
            paste.paste(target)
            had = target.text()
            keys().type(' ghbdtn')
            keys().press('pause')
            time.sleep(0.8)
            now = target.text()
            say(f'{name}: after a paste Pause makes "привет" of the word', now.removeprefix(had).strip() == 'привет', repr(now[-40:]))


def history(count='25'):
    """Choices in the main window: by its hotkey, and by Tab in the small window, whose release goes to neither window."""
    def by_hotkey():
        return opens(quick.HISTORY, is_history)

    def by_tab():
        if not opens(quick.QUICK, quick.is_open):
            return False
        keys().press('tab')
        return wait(is_history, 3)

    def then_enter(open_window):
        def choose():
            if not open_window():
                return False
            time.sleep(0.5)
            keys().type(str(paste.number))
            time.sleep(0.8)
            keys().press('enter')
            return True
        return choose

    layout('us')
    with Editor() as target:
        rounds(target, int(count), 'from the main window', choose=then_enter(by_hotkey))
        rounds(target, int(count), 'from the main window after Tab', choose=then_enter(by_tab))


def update():
    """The files of Clip are renamed over the old ones, as a package does it. Not while the small window is open or Clip has an entry on the clipboard."""
    say('Clip runs', paste.start_clip('log=1,files-look=1000,files-settle=5000'))
    before = pids('clip')
    with Editor() as target:
        say('the small window opens', opens(quick.QUICK, quick.is_open))
        for name in packages.PROGRAMS:
            subprocess.run(['sudo', 'sh', '-c', f'cp -p /usr/bin/{name} /usr/bin/{name}.new && mv -f /usr/bin/{name}.new /usr/bin/{name}'], check=True)
        time.sleep(20)
        say('the old one stays while the small window is open', not packages.is_current() and pids('clip') == before and quick.is_open())
        keys().press('esc')
        packages.takes_over(before, 60)
        rounds(target, 5, 'after the update')


STEPS = {'history': history, 'update': update, 'old': old, 'setup': setup, 'hotkeys': hotkeys, 'before-login': before_login, 'taken': taken, 'before-last': before_last, 'programs': programs, 'kinds': kinds,
         'windows': windows, 'ibus': ibus, 'large': large, 'breaks': breaks, 'locked': locked, 'readers': readers, 'shell': shell, 'punto': punto,
         'start': lambda: say('Clip runs', paste.start_clip())}

if __name__ == '__main__':
    WORK.mkdir(exist_ok=True)
    FOLDER.mkdir(parents=True, exist_ok=True)
    previews.screen_reader()
    for word in sys.argv[1:]:
        step, _, value = word.partition('=')
        print(f'== {step}', flush=True)
        begun = time.monotonic()
        try:
            left_open()
            if step in ('hotkeys', 'history', 'update', 'programs', 'kinds', 'windows', 'ibus', 'large', 'breaks', 'locked', 'shell'):
                layout('us')
            STEPS[step](*([value] if value else []))
        except Stop as reason:
            say(f'STOP: {reason}; keep {paste.LOG} and the pictures, and report', False)
            sys.exit(3)
        except Exception as error:  # the time in the machine is short: the next step can still tell something
            say(step, False, f'{type(error).__name__}: {error}')
        print(f'   {step} took {time.monotonic() - begun:.0f} s', flush=True)
    sys.exit(check.failures != 0)
