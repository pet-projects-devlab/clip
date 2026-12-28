#!/usr/bin/python3
"""The small window and the hotkeys in a real Plasma session; started by "session.sh run quick.py STEP".

Every letter that is pressed while Clip is in front must end in Clip, every one pressed afterwards in the program. So
each program is asked at the end for its whole text, which may hold nothing but what was meant for it."""
import contextlib
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import time

import check
import previews
import sources
from check import WORK, Offer, keys, output, picture, pids, say, wait
from previews import active_window

QUICK, HISTORY = ('leftctrl', 'leftalt', 'v'), ('leftctrl', 'leftalt', 'h')
TITLES = ('Clip, быстрая вставка', 'Clip, quick paste')
EDITOR = 'kate' if shutil.which('kate') else 'kwrite'
FIREFOX = next((name for name in ('firefox', 'firefox-esr') if shutil.which(name)), None)
FOLDER = WORK / 'quick'


# ---- what is there

def of_clip():
    """The windows of Clip that are shown."""
    for program in previews.programs():
        if previews.name_of(program) == 'clip':
            with contextlib.suppress(Exception):
                for i in range(program.get_child_count()):
                    window = program.get_child_at_index(i)
                    if window and previews.has(window, 'SHOWING'):
                        yield window


def small():
    return next((window for window in of_clip() if previews.name_of(window).startswith(TITLES)), None)  # Qt 6.12 adds "— Clip"


def field(window):
    return next((item for item in previews.parts(window) if previews.has(item, 'EDITABLE')), None)


def has_keyboard(window):
    found = field(window)
    return bool(found) and previews.has(found, 'FOCUSED')


def is_open():
    window = small()
    return bool(window) and has_keyboard(window)


def kwin_says(script):
    """What a script gives back that KWin runs; `answer(...)` in it takes something JSON can hold."""
    from gi.repository import Gio, GLib
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    told, loop = [], GLib.MainLoop()

    def called(_bus, _sender, _path, _interface, _method, arguments, invocation):
        told.append(json.loads(arguments[0]))
        invocation.return_value(None)
        loop.quit()

    interface = Gio.DBusNodeInfo.new_for_xml(
        '<node><interface name="org.clip.Told"><method name="tell"><arg type="s" direction="in"/></method></interface></node>').interfaces[0]
    object_ = bus.register_object('/told', interface, called, None, None)
    file, name = FOLDER / 'kwin.js', f'clip-live-{time.monotonic_ns()}'
    FOLDER.mkdir(parents=True, exist_ok=True)
    file.write_text(f"const answer = said => callDBus('{bus.get_unique_name()}', '/told', 'org.clip.Told', 'tell', JSON.stringify(said));\n{script}")
    kwin = lambda path, method, *arguments: output('busctl', '--user', 'call', 'org.kde.KWin', path, *method.rsplit('.', 1), *arguments)
    number = kwin('/Scripting', 'org.kde.kwin.Scripting.loadScript', 'ss', str(file), name).split()[-1]
    kwin(f'/Scripting/Script{number}', 'org.kde.kwin.Script.run')
    GLib.timeout_add(3000, loop.quit)
    if not told:
        loop.run()
    kwin('/Scripting', 'org.kde.kwin.Scripting.unloadScript', 's', name)
    bus.unregister_object(object_)
    return told[0] if told else None


def place_fault():
    """What is wrong with how the small window stands on the desktop; empty if nothing. It must be a part of the desktop,
    as the panel is: no ordinary window that can be moved, no entry in the taskbar, above all others. The main window must be
    closed: a part of the desktop has no title by which KWin could tell them apart."""
    windows = kwin_says('const all = workspace.stackingOrder; answer(all.map((w, i) => ({pid: w.pid, taskbar: !w.skipTaskbar, moves: w.moveable, '
                        'covered: all.slice(i + 1).some(o => o.normalWindow && o.pid != w.pid)})));')
    if windows is None:
        return 'KWin gives no answer'
    own = [window for window in windows if window['pid'] in pids('clip')]
    if len(own) != 1:
        return f'{len(own)} windows of Clip'
    return ', '.join(what for key, what in (('taskbar', 'in the taskbar'), ('moves', 'an ordinary window'), ('covered', 'covered')) if own[0][key])


def is_typed(text):
    window = small()
    found = field(window) if window else None
    return bool(found) and previews.text_of(found) == text


def shown_texts(window):
    return [name for name in map(previews.name_of, previews.parts(window)) if name]


def clipboard():
    return subprocess.run(['timeout', '3', 'wl-paste', '-n'], capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout


def offer(*options):
    copy = Offer('wayland', *options)
    time.sleep(0.25)
    copy.close()


def fill():
    """More entries than the window lists, pictures and files among them. Each word stands for two entries."""
    FOLDER.mkdir(parents=True, exist_ok=True)
    (FOLDER / 'Прайс лист.txt').write_text('invented')
    before = check.size()
    for i in range(10, 34):
        offer('--text', f'wort{i} нижняя строка')
        offer('--text', f'wort{i} верхняя строка')
        if i % 8 == 0:
            offer('--png', f'{300 + i}x{120 + i}')
            offer('--files', f'file://{FOLDER}/%D0%9F%D1%80%D0%B0%D0%B9%D1%81%20%D0%BB%D0%B8%D1%81%D1%82.txt')
    say('entries for the small window', wait(lambda: check.size() >= before + 50, 10), f'{check.size() - before} new')


def start_clip():
    if not check.quit_clip():
        return False
    previews.screen_reader()
    with open(WORK / 'clip.log', 'a') as log:
        subprocess.Popen(['clip', '--background'], stdout=log, stderr=log, start_new_session=True,
                         env={**os.environ, 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'})
    came = wait(lambda: bool(pids('clip')) and bool(pids('clip-recorder')), 10)
    time.sleep(2)
    return came


# ---- programs under the window

class Program:
    """A program with a text; `expected` is all it may hold."""

    def __init__(self, name):
        self.name = name
        self.expected = 'start '
        FOLDER.mkdir(parents=True, exist_ok=True)
        if name == 'konsole':
            self.file = FOLDER / 'konsole.txt'
            self.file.write_text('')
            self.expected = ''
            script = FOLDER / 'konsole.sh'
            script.write_text(f'while IFS= read -rsn1 letter; do printf %s "${{letter:-<enter>}}" >> {self.file}; printf %s "$letter"; done')
            self.start(['konsole', '-e', 'bash', str(script)], 4)
        elif name == 'firefox':
            page = FOLDER / 'page.html'
            page.write_text('<meta charset="utf-8"><title>page</title><textarea autofocus style="width:95vw;height:90vh">start </textarea>')
            self.start([FIREFOX, '--new-window', f'file://{page}'], 12)
        elif name == 'writer':
            (FOLDER / 'writer.txt').write_text('start ')
            self.start(['soffice', '--norestore', '--writer', str(FOLDER / 'writer.txt')], 14)
            keys().press('esc')  # the welcome
        else:
            (FOLDER / 'editor.txt').write_text('start ')
            self.start([EDITOR, *(['-b', '-n'] if EDITOR == 'kate' else []), str(FOLDER / 'editor.txt')], 5)
        time.sleep(1)
        if name != 'konsole':
            keys().press('leftctrl', 'end')
        self.window = active_window()

    @staticmethod
    def start(command, seconds):
        check.start(*command, seconds=seconds)

    def is_active(self):
        return active_window()[0] == self.window[0] != ''

    def type(self, letter):
        keys().type(letter)
        self.expected += letter

    def text(self):
        time.sleep(0.3)
        if self.name == 'konsole':
            return self.file.read_text()
        keys().press('leftctrl', 'a')
        keys().press('leftctrl', 'c')
        time.sleep(0.7)
        keys().press('leftctrl', 'end')
        return clipboard().rstrip('\n') if self.name == 'writer' else clipboard()

    def close(self):
        for name in {'editor': (EDITOR,), 'writer': ('soffice',), 'firefox': (FIREFOX,)}.get(self.name, (self.name,)):
            subprocess.run(['pkill', '-KILL', '-u', str(os.getuid()), '-f', f'(^|/){name}'], capture_output=True)
        time.sleep(1.5)


def programs():
    return [name for name in ('editor', FIREFOX and 'firefox', shutil.which('soffice') and 'writer', shutil.which('konsole') and 'konsole') if name]


# ---- the steps

def choose(rounds='10'):
    """1: hotkey, letters at once, Down, Enter, and a letter for the program."""
    fill()
    opened, back, arrived, faults = [], [], 0, []
    words = iter([f'wort{i}' for i in range(10, 34)] * 2)
    names = programs()
    each = -(-int(rounds) // len(names))
    for name in names:
        program = Program(name)
        for turn in range(each):
            word = next(words)
            begin = time.monotonic()
            keys().press(*QUICK)
            came = wait(is_open, 3)
            took = time.monotonic() - begin
            if came:
                opened.append(took)
            faults += [fault] if (fault := place_fault()) else []
            keys().press('esc')
            wait(lambda: not small(), 2)
            wait(program.is_active, 2)
            # The same again, now with the letters at once, as somebody types who does not look.
            keys().press(*QUICK)
            keys().type(word)
            typed = wait(lambda: is_typed(word), 3)
            if name == names[0] and turn == 0:
                time.sleep(0.4)
                picture('quick-search')
            keys().press('down')
            begin = time.monotonic()
            keys().press('enter')
            returned = wait(lambda: not small() and program.is_active(), 3)
            took = time.monotonic() - begin
            if returned:
                back.append(took)
            held = clipboard()
            time.sleep(0.5)  # Enter pastes, too
            program.expected += f'{word} нижняя строка'
            program.type('z')
            good = came and typed and returned and held == f'{word} нижняя строка'
            arrived += good
            if not good:
                say(f'{name}, {word}', False, f'opened {came}, typed {typed}, program back {returned}, clipboard {held[:30]!r}')
        if name == names[0]:
            keys().press(*QUICK)
            keys().type('wort12')
            wait(lambda: is_typed('wort12'), 3)
            keys().hold('enter', 2)
            wait(program.is_active, 2)
            time.sleep(0.5)
            program.expected += 'wort12 верхняя строка'
        text = program.text()
        say(f'{name}: nothing but its own letters' + (', Enter was held once' if name == names[0] else ''), text == program.expected,
            f'{text!r}, expected {program.expected!r}')
        program.close()
    total = each * len(names)
    say('hotkey, letters, Down, Enter', arrived == total, f'{arrived} of {total}')
    say('each opening: part of the desktop, not in the taskbar', not faults, f'{total - len(faults)} of {total} {faults[:3]}')
    for what, times in (('key to keyboard in the small window', opened), ('Enter to keyboard in the program', back)):
        if times:
            print(f'    {what}, with 0.28 or 0.16 s for pressing the keys: middle {statistics.median(times):.2f} s, longest {max(times):.2f} s')


def look():
    """1: more than 32 entries, 12 whole rows, both themes, scrolled."""
    program = Program('editor')
    for theme, scheme in (('dark', 'BreezeDark'), ('light', 'BreezeLight')):
        subprocess.run(['plasma-apply-colorscheme', scheme], capture_output=True)
        time.sleep(2)
        keys().press(*QUICK)
        say(f'window over another program, {theme}', wait(is_open, 3))
        time.sleep(0.7)
        picture(f'quick-{theme}')
        if theme == 'light':
            wheel(-3)
            picture('quick-scrolled')
        keys().press('esc')
        time.sleep(0.5)
    program.close()


def wheel(steps):
    from evdev import UInput, ecodes
    sources.pointer().move(0.5, 0.5)
    device = UInput({ecodes.EV_REL: [ecodes.REL_X, ecodes.REL_Y, ecodes.REL_WHEEL], ecodes.EV_KEY: [ecodes.BTN_LEFT]}, name='clip-live-wheel')
    time.sleep(1.5)
    for _ in range(abs(steps)):
        device.write(ecodes.EV_REL, ecodes.REL_WHEEL, 1 if steps > 0 else -1)
        device.syn()
        time.sleep(0.15)
    time.sleep(0.5)
    device.close()


def paste():
    """2: Enter pastes."""
    program = Program('editor')
    keys().press(*QUICK)
    keys().type('wort20')
    wait(lambda: is_typed('wort20'), 3)
    keys().press('enter')
    wait(program.is_active, 3)
    time.sleep(0.5)
    picture('quick-pasted')
    text = program.text()
    say('Enter pastes the entry', text == 'start wort20 верхняя строка', repr(text))
    program.close()


def closing():
    """3: every way to close without a choice gives the keyboard back."""
    program = Program('editor')
    keys().press('leftmeta', 'pageup')  # as large as the screen, so that the click hits it
    before = Offer('wayland', '--text', 'stays on the clipboard')  # goes from the clipboard with its program
    ways = {'Esc': lambda: keys().press('esc'), 'a click beside it': lambda: sources.pointer().click(0.03, 0.5), 'the hotkey': lambda: keys().press(*QUICK)}
    for number, (way, close) in enumerate(ways.items(), 1):
        keys().press(*QUICK)
        came = wait(is_open, 3)
        time.sleep(0.3)
        fault = place_fault()
        say(f'opening {number}: part of the desktop, not in the taskbar', not fault, fault)
        picture(f'quick-opening-{number}')
        close()
        gone = wait(lambda: not small(), 2)
        say(f'closed by {way}', came and gone and wait(program.is_active, 3), f'opened {came}, closed {gone}, {active_window()[0]!r} is active')
        say('    and nothing was copied', clipboard() == 'stays on the clipboard')
        if not gone:
            keys().press('esc')
            time.sleep(0.5)
    before.close()
    program.close()


def history():
    """4: twelve times, from every state of the main window."""
    press = lambda: keys().press(*HISTORY) or True
    sources.forward([(f'Ctrl+Alt+H {i}', press) for i in (1, 2, 3, 4)])
    subprocess.run(['clip'], timeout=10)
    wait(lambda: active_window()[0] == 'clip', 3)
    keys().press('leftalt', 'f4')


def lock():
    """6: behind the lock screen nothing opens."""
    call = lambda method: output('busctl', '--user', 'call', 'org.freedesktop.ScreenSaver', '/ScreenSaver', 'org.freedesktop.ScreenSaver', method)
    program = Program('editor')
    keys().press(*QUICK)
    came = wait(is_open, 3)
    call('Lock')
    locked = wait(lambda: call('GetActive') == 'b true', 5)
    time.sleep(2)
    say('locked while the small window is open', came and locked)
    picture('locked')
    keys().press('esc')
    for name, chord in (('small window', QUICK), ('whole history', HISTORY)):
        keys().press(*chord)
        time.sleep(1.5)
        say(f'the hotkey for the {name} opens nothing behind the lock screen', call('GetActive') == 'b true' and not list(of_clip()), shown())
    picture('locked-after-the-hotkeys')
    seat = next((line.split()[0] for line in output('loginctl', 'list-sessions', '--no-legend').splitlines() if 'seat0' in line), '')
    subprocess.run(['loginctl', 'unlock-session', seat])
    say('unlocked, and no window has appeared', wait(lambda: call('GetActive') == 'b false', 5) and not wait(lambda: list(of_clip()), 2), shown())
    keys().press(*QUICK)
    say('afterwards the hotkey works again', wait(is_open, 3))
    keys().press('esc')
    program.close()


def shown():
    return [previews.name_of(window) for window in of_clip()]


def opens(chord):
    keys().press(*chord)
    if chord == QUICK:
        came = wait(is_open, 3)
        keys().press('esc')
        return came and wait(lambda: not small(), 2)
    came = wait(lambda: active_window()[0] == 'clip', 3)
    if came:
        keys().press('leftalt', 'f4')
        time.sleep(1)
    return came


def opens_nothing(chord):
    """For the whole time no window of Clip appears, whether with the keyboard or without."""
    before = len(shown())
    keys().press(*chord)
    appeared = wait(lambda: len(shown()) > before or is_open(), 1.5)
    if appeared:
        keys().press('esc')
    return not appeared


def write(file, *path, value):
    subprocess.run(['kwriteconfig6', '--notify', '--file', file, *[word for group in path[:-1] for word in ('--group', group)], '--key', path[-1], value])


def layouts():
    """7: with the Russian layout, then with Fcitx5."""
    write('kxkbrc', 'Layout', 'LayoutList', value='us,ru')
    write('kxkbrc', 'Layout', 'Use', value='true')
    subprocess.run(['dbus-send', '--session', '--type=signal', '/Layouts', 'org.kde.keyboard.reloadConfig'])
    time.sleep(2)
    layout = lambda *words: output('busctl', '--user', 'call', 'org.kde.keyboard', '/Layouts', 'org.kde.KeyboardLayouts', *words)
    layout('setLayout', 'u', '1')
    time.sleep(1)
    say('the Russian layout is active', layout('getLayout') == 'u 1', layout('getLayoutsList'))
    say('Russian layout: Ctrl+Alt+V', opens(QUICK))
    say('Russian layout: Ctrl+Alt+H', opens(HISTORY))
    keys().press(*QUICK)
    keys().type('ghfqc')
    say('Russian layout: letters are Russian', wait(lambda: is_typed('прайс'), 3))
    time.sleep(0.4)
    picture('quick-russian-search')
    keys().press('esc')
    layout('setLayout', 'u', '0')
    if not say('Fcitx5 is installed', bool(shutil.which('fcitx5'))):
        return
    write('kwinrc', 'Wayland', 'InputMethod', value='/usr/share/applications/org.fcitx.Fcitx5.desktop')
    subprocess.run(['busctl', '--user', 'call', 'org.kde.KWin', '/KWin', 'org.kde.KWin', 'reconfigure'], capture_output=True)
    running = wait(lambda: pids('fcitx5'), 8)
    time.sleep(3)
    say('Fcitx5 runs', running)
    say('Fcitx5: Ctrl+Alt+V', opens(QUICK))
    say('Fcitx5: Ctrl+Alt+H', opens(HISTORY))
    keys().press(*QUICK)
    keys().type('wort21')
    say('Fcitx5: letters arrive', wait(lambda: is_typed('wort21'), 3))
    keys().press('enter')
    time.sleep(0.5)
    say('Fcitx5: entry is on the clipboard', clipboard() == 'wort21 верхняя строка')


# ---- Plasma's own list of combinations

def plasma(method, signature, *arguments):
    return output('busctl', '--user', 'call', 'org.kde.kglobalaccel', '/kglobalaccel', 'org.kde.KGlobalAccel', method, signature, *arguments)


def combination(action, code=None, component='org.clip.Clip'):
    """Sets it as the settings page does, or says what is set now. 0 removes it."""
    names = ('4', component, action, component, action)
    if code is None:
        return plasma('shortcut', 'as', *names)
    return plasma('setForeignShortcut', 'asai', *names, '1', str(code))


SHIFT, CTRL, ALT, META = 0x02000000, 0x04000000, 0x08000000, 0x10000000


def settings():
    """8: one combination is changed and one removed; both stay so after a new start."""
    window = check.start('systemsettings', 'kcm_keys', seconds=6)
    keys().type('clip')
    time.sleep(1.5)
    picture('settings-page')
    window.terminate()
    time.sleep(1)
    changed = ('leftmeta', 'leftshift', 'j')  # nobody's; Meta+B is that of Plasma's power profiles
    combination('quick-paste', META + SHIFT + ord('J'))
    combination('history', 0)
    for when in ('at once', 'after a new start'):
        time.sleep(1)
        keys().press(*changed)
        say(f'changed combination opens the small window, {when}', wait(is_open, 3))
        keys().press('esc')
        wait(lambda: not small(), 2)
        say(f'old combination opens nothing, {when}', opens_nothing(QUICK))
        say(f'removed combination opens nothing, {when}', opens_nothing(HISTORY))
        if when == 'at once':
            say('Clip starts again', start_clip())
    combination('quick-paste', CTRL + ALT + ord('V'))
    combination('history', CTRL + ALT + ord('H'))
    say('both set back', opens(QUICK) and opens(HISTORY))


def taken():
    """9: a command of the user has the combination before Clip's first start."""
    check.quit_clip()
    for action in ('quick-paste', 'history'):
        plasma('unregister', 'ss', 'org.clip.Clip', action)
    (pathlib.Path(os.environ.get('XDG_CONFIG_HOME', check.HOME / '.config')) / 'clip' / 'clip.conf').unlink(missing_ok=True)
    mark = FOLDER / 'mark'
    mark.unlink(missing_ok=True)
    name = 'net.local.other-tool.desktop'
    entry = check.HOME / '.local/share/applications' / name
    entry.parent.mkdir(parents=True, exist_ok=True)
    entry.write_text(f'[Desktop Entry]\nType=Application\nName=Other tool\nExec=touch {mark}\nNoDisplay=true\n'
                     'X-KDE-GlobalAccel-CommandShortcut=true\n')
    subprocess.run(['kbuildsycoca6'], capture_output=True)
    time.sleep(3)  # KWin looks at most every 1.5 s whether there are new programs
    plasma('doRegister', 'as', '4', name, '_launch', 'Other tool', 'Other tool')
    # With the marks "in use" and "not what was stored", without which Plasma does not start it before the next login.
    plasma('setShortcut', 'asaiu', '4', name, '_launch', name, '_launch', '1', str(CTRL + ALT + ord('V')), '6')
    time.sleep(1)
    print(f'    Plasma says: {plasma("getGlobalShortcutsByKey", "i", str(CTRL + ALT + ord("V")))}')
    keys().press(*QUICK)
    say('the other command has the combination', wait(mark.exists, 5))
    mark.unlink(missing_ok=True)
    start_clip()
    say('Clip does not take it away', opens_nothing(QUICK) and mark.exists())
    say('the free one works', opens(HISTORY))
    keys().press(*HISTORY)
    wait(lambda: active_window()[0] == 'clip', 3)
    time.sleep(0.7)
    picture('hotkey-taken')
    texts = [text for window in of_clip() for text in shown_texts(window)]
    say('the window says who has it', any('Other tool' in text and 'clip --quick' in text for text in texts),
        next((text for text in texts if 'clip --quick' in text), ''))
    button = next((item for window in of_clip() for item in previews.parts(window)
                   if previews.name_of(item) in ('Открыть настройки', 'Open settings')), None)
    if button:
        previews.atspi.Action.do_action(button, 0)
    say('the button opens the settings', bool(button) and wait(lambda: 'systemsettings' in active_window()[0], 8), active_window())
    time.sleep(1)
    picture('hotkey-taken-settings')
    subprocess.run(['pkill', '-x', 'systemsettings'])
    plasma('unregister', 'ss', name, '_launch')
    entry.unlink()
    start_clip()
    say('once it is free, Clip has it after a new start', opens(QUICK))
    keys().press('esc')


def rapid():
    """Ten quick presses leave the window closed, and the program with the keyboard."""
    program = Program('editor')
    keys().press(*QUICK)
    say('the hotkey opens the window', wait(is_open, 3))
    for _ in range(9):  # with the first one ten
        keys().press(*QUICK)
    time.sleep(1)
    say('after ten quick presses the program has the keyboard', wait(lambda: not small() and program.is_active(), 3), shown())
    keys().press('esc')
    program.type('z')
    say('nothing but its own letters', (text := program.text()) == program.expected, repr(text))
    program.close()


STEPS = {'start': lambda: say('Clip runs', start_clip()), 'fill': fill, 'choose': choose, 'look': look, 'paste': paste, 'closing': closing, 'rapid': rapid,
         'history': history, 'lock': lock, 'layouts': layouts, 'settings': settings, 'taken': taken}

if __name__ == '__main__':
    WORK.mkdir(exist_ok=True)
    previews.screen_reader()
    for word in sys.argv[1:]:
        step, _, value = word.partition('=')
        print(f'== {step}', flush=True)
        try:
            STEPS[step](*([value] if value else []))
        except Exception as error:  # the time in the machine is short: the next step can still tell something
            say(step, False, f'{type(error).__name__}: {error}')
    sys.exit(check.failures != 0)
