#!/usr/bin/python3
"""Excluded programs, the timed pause and the settings window in a real session; started by "session.sh run privacy.py STEP".

Whether a copy was made at all is read from the clipboard, so a manager that did not copy is "not checked" and not "ok".
Every password is invented. Programs are ended by the number they were started with."""
import contextlib
import os
import pathlib
import random
import re
import shutil
import signal
import subprocess
import sys
import time

import check
import paste
import previews
import quick
import sources
from check import RUNTIME, WORK, Offer, keys, order, output, picture, pids, rows, say, size, wait
from previews import ON_PLASMA, active_window

LOG = WORK / 'privacy.log'
CONF = pathlib.Path(os.environ.get('XDG_CONFIG_HOME', check.HOME / '.config')) / 'clip/clip.conf'
BASE = WORK / 'test.kdbx'
OPENING = 'throwaway'
PASSWORD = 'hunterlive2'
PERSON = 'nobody'
KNOWN = ('keepassxc', 'keepass', 'bitwarden', '1password', 'enpass', 'protonpass', 'secrets')
WAYLAND = bool(os.environ.get('WAYLAND_DISPLAY'))


# ---- Clip

def log():
    return LOG.read_text(errors='replace') if LOG.exists() else ''


def kept_out(offset=0):
    """The ids for which the recorder kept a copy out."""
    return re.findall(r'clip-recorder: kept out: program (.*)', log()[offset:])


def windows(offset=0):
    """What the windows reported about themselves, last one last."""
    return re.findall(r'clip-recorder: window: (.*)', log()[offset:])


def start_clip(*options, times=''):
    check.quit_clip()
    previews.screen_reader()
    with open(LOG, 'a') as file:
        subprocess.Popen(['clip', *(options or ['--background'])], stdout=file, stderr=file, start_new_session=True,
                         env={**os.environ, 'CLIP_TEST_TIMES': ','.join(filter(None, ('windows=1,sources=1', times))),
                              'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'})
    came = wait(lambda: bool(pids('clip')) and bool(pids('clip-recorder')), 10)
    time.sleep(3)
    return came


def set_list(removed=(), added=()):
    """Writes the exclusions while Clip does not run: known managers taken off, programs (name, id) put on."""
    check.quit_clip()
    CONF.parent.mkdir(parents=True, exist_ok=True)
    lines, inside = [], False
    for line in CONF.read_text().splitlines() if CONF.exists() else []:
        inside = line == '[privacy]' if line.startswith('[') else inside
        if not inside:
            lines.append(line)
    lines.append('[privacy]')
    if removed:
        lines.append('removedManagers=' + ', '.join(removed))
    for number, (name, id) in enumerate(added, 1):
        lines += [f'programs\\{number}\\name={name}', f'programs\\{number}\\ids={id}']
    if added:
        lines.append(f'programs\\size={len(added)}')
    CONF.write_text('\n'.join(lines) + '\n')


def clipboard():
    return subprocess.run(['timeout', '3', 'wl-paste', '-n'] if WAYLAND else ['timeout', '3', 'xclip', '-o', '-selection', 'clipboard'],
                          capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout


def traces(text):
    """Files of Clip that hold this text: the history, what belongs to it and the runtime folder."""
    return [str(path) for folder in (check.DATA, RUNTIME, CONF.parent) if folder.exists() for path in folder.rglob('*')
            if path.is_file() and text.encode() in path.read_bytes()]


def program_named(name):
    return next((program for program in previews.programs() if previews.name_of(program) == name), None)


def find(name, text, *states):
    program = program_named(name)
    return next((item for item in previews.parts(program) if text in previews.name_of(item) and previews.has(item, 'SHOWING', *states)), None) if program else None


def tab_to(text, name='clip', limit=45, key='tab'):
    """Reaches a button of the active window with the keyboard."""
    for _ in range(limit):
        if find(name, text, 'FOCUSED'):
            return True
        keys().press(key)
        time.sleep(0.05)
    return False


def push(text, name='clip'):
    done = tab_to(text, name)
    if done:
        keys().press('space')
        time.sleep(0.6)
    else:
        print(f'    {text!r} was not reached with the Tab key')
    return done


# ---- the managers

class Manager(paste.Target):
    """One manager. "copies" are the ways in which it copies: name of the way, what it does, what is on the clipboard then."""

    def __init__(self, name, known, commands, seconds=8, options=()):
        self.name, self.known, self.seconds, self.options = name, known, seconds, options
        self.command = next((command for command in commands if self.is_there(command)), None)
        self.key = pathlib.Path(self.command[-1]).name if self.command else ''

    @staticmethod
    def is_there(command):
        if command[0] == 'flatpak':
            return bool(shutil.which('flatpak')) and subprocess.run(['flatpak', 'info', command[-1]], capture_output=True).returncode == 0
        return bool(shutil.which(command[0]))

    def open(self):
        self.spawn(*self.command, *self.options)

    def __enter__(self):
        """Electron does not always tell screen readers of its window; which one was active then says the recorder, and the picture."""
        if not ON_PLASMA or isinstance(self, WithBase):
            return super().__enter__()
        self.open()
        time.sleep(self.seconds)
        self.window = active_window()
        return self

    def package(self):
        if self.command[0] == 'flatpak':
            return 'Flatpak ' + output('flatpak', 'info', '--show-commit', self.command[-1])[:10] + ' ' + \
                next((line.split(':', 1)[1].strip() for line in output('flatpak', 'info', self.command[-1]).splitlines() if 'Version' in line), '')
        file = os.path.realpath(shutil.which(self.command[0]))
        if '/snap' in shutil.which(self.command[0]):
            return 'snap ' + ' '.join(output('snap', 'list', self.command[0]).splitlines()[-1].split()[1:3])
        return output('rpm', '-qf', file) if shutil.which('rpm') else output('dpkg', '-S', file).split(':')[0] + ' ' + \
            output('dpkg-query', '-W', '-f', '${Version}', output('dpkg', '-S', file).split(':')[0])

    def unlock(self):
        pass

    def ways(self):
        """In the login window: only an address typed there can be copied."""
        def typed():
            keys().press('leftctrl', 'a')
            keys().press('leftctrl', 'c')
        return [('login window', typed, None)]


class WithBase(Manager):
    def open(self):
        self.spawn(*self.command, *self.options, str(BASE))


class KeePassXC(WithBase):
    def __init__(self):
        super().__init__('KeePassXC', 'keepassxc', [['keepassxc'], ['flatpak', 'run', 'org.keepassxc.KeePassXC']], 6)

    def unlock(self):
        keys().type(OPENING)
        keys().press('enter')
        time.sleep(4)
        keys().press('tab')
        keys().press('down')

    def by_menu(self, words):
        def way():
            keys().press('compose')
            time.sleep(0.8)
            item = next((found for word in words if (found := find('keepassxc', word))), None)
            if item:
                with contextlib.suppress(Exception):
                    item.get_action_iface().do_action(0)
            time.sleep(0.3)
            keys().press('esc') if not item else None
        return way

    def ways(self):
        return [('password by keyboard', lambda: keys().press('leftctrl', 'c'), PASSWORD),
                ('user name by keyboard', lambda: keys().press('leftctrl', 'b'), PERSON),
                *([('password by button', by_button(592, 148), PASSWORD), ('user name by button', by_button(550, 148), PERSON)] if ON_PLASMA else []),
                ('password by menu', self.by_menu(('Копировать пароль', 'Copy Password', 'Copy password')), PASSWORD),
                ('user name by menu', self.by_menu(('Копировать имя пользователя', 'Copy Username', 'Copy username')), PERSON)]


class KeePass(WithBase):
    def __init__(self):
        super().__init__('KeePass', 'keepass', [['keepass2'], ['keepass']], 12, [f'-pw:{OPENING}'])

    def __enter__(self):
        """On Plasma nothing tells that its window is open, because Mono tells screen readers nothing."""
        if not ON_PLASMA:
            return super().__enter__()
        self.open()
        if not wait(lambda: 'KeePass' in output('xprop', '-id', output('xprop', '-root', '_NET_ACTIVE_WINDOW').split()[-1], 'WM_NAME'), 25):
            self.__exit__()
            raise RuntimeError('the window of KeePass did not open')
        time.sleep(6)
        self.window = ('keepass', '')
        return self

    def unlock(self):
        for _ in range(12):
            title = output('xprop', '-id', output('xprop', '-root', '_NET_ACTIVE_WINDOW').split()[-1], 'WM_NAME')
            if '- KeePass' in title:
                break
            if '"KeePass"' in title:
                keys().press('esc')  # its question about updates
            time.sleep(1)
        time.sleep(1)
        self.click(260, 146)

    def click(self, x, y, button='LEFT', in_menu=False):
        """In the active window, from its upper left corner; Mono tells screen readers nothing. An open menu can count as active itself."""
        if in_menu:
            sources.pointer().click(self.at[0] + x / self.at[2], self.at[1] + y / self.at[3], button)
            time.sleep(0.6)
            return
        number = output('xprop', '-root', '_NET_ACTIVE_WINDOW').split()[-1]
        facts = dict(line.strip().split(':', 1) for line in output('xwininfo', '-id', number).splitlines() if ':' in line)
        screen = dict(line.strip().split(':', 1) for line in output('xwininfo', '-root').splitlines() if ':' in line)
        width, height = int(screen['Width']), int(screen['Height'])
        self.at = (int(facts['Absolute upper-left X']) / width, int(facts['Absolute upper-left Y']) / height, width, height)
        self.click(x, y, button, True)

    def by_menu(self):
        self.click(260, 146, 'RIGHT')
        self.click(350, 179, in_menu=True)

    def in_dialog(self, copy):
        """The window for one entry, whose title does not name KeePass; the password is made visible there and copied."""
        def way():
            keys().press('enter')
            time.sleep(1.5)
            self.click(601, 224)
            self.click(288, 224)
            keys().press('leftctrl', 'a')
            copy()
            time.sleep(0.5)
            print('    ' + output('xprop', '-id', output('xprop', '-root', '_NET_ACTIVE_WINDOW').split()[-1], 'WM_CLASS'))
            keys().press('esc')
            time.sleep(1)
        return way

    def ways(self):
        return [('password by keyboard', lambda: keys().press('leftctrl', 'c'), PASSWORD),
                ('user name by keyboard', lambda: keys().press('leftctrl', 'b'), PERSON),
                ('password by menu', self.by_menu, PASSWORD),
                ('password in the window for the entry by keyboard', self.in_dialog(lambda: keys().press('leftctrl', 'c')), PASSWORD)]  # not by the menu there: KeePass 2.60 with Mono hides all its windows once that menu is open


class Secrets(WithBase):
    def __init__(self):
        super().__init__('GNOME Secrets', 'secrets', [['secrets'], ['flatpak', 'run', '--file-forwarding', 'org.gnome.World.Secrets']], 8)

    def open(self):
        packed = self.command[0] == 'flatpak'
        self.spawn(*self.command, *(['@@', str(BASE), '@@'] if packed else [str(BASE)]))  # the marks let its sandbox see the file

    def unlock(self):
        for _ in range(3):
            keys().type(OPENING)
            keys().press('enter')
            if wait(lambda: find('secrets', 'nobody') or find('org.gnome.World.Secrets', 'nobody'), 6):
                break
            keys().press('leftctrl', 'a')
        if ON_PLASMA:
            return  # its list has buttons
        for _ in range(12):
            if find('org.gnome.World.Secrets', 'entry', 'FOCUSED') or find('secrets', 'entry', 'FOCUSED'):
                break
            keys().press('tab')
        keys().press('enter')
        time.sleep(1)

    def ways(self):
        return [*([('password by button', by_button(430, 152), PASSWORD), ('user name by button', by_button(390, 152), PERSON)] if ON_PLASMA else [('password by keyboard', lambda: keys().press('leftctrl', 'leftshift', 'c'), PASSWORD)])]


def by_button(x, y):
    """A button at this place of a screen of 1280 x 800, where Plasma puts the window in the middle."""
    return lambda: sources.pointer().click(x / 1280, y / 800, 'LEFT')


def all_managers():
    flatpak = lambda id: ['flatpak', 'run', id]
    snap = KeePassXC()
    snap.name, snap.command = 'KeePassXC as a snap', ['/snap/bin/keepassxc'] if os.path.exists('/snap/bin/keepassxc') else None
    packed = KeePassXC()
    packed.name, packed.command = 'KeePassXC as a Flatpak', flatpak('org.keepassxc.KeePassXC')
    packed.command = packed.command if packed.is_there(packed.command) else None
    return {'keepassxc': KeePassXC(), 'keepassxc-snap': snap, 'keepassxc-flatpak': packed, 'keepass': KeePass(), 'secrets': Secrets(),
            'bitwarden': Manager('Bitwarden', 'bitwarden', [['bitwarden'], flatpak('com.bitwarden.desktop')], 15),
            '1password': Manager('1Password', '1password', [['1password'], flatpak('com.onepassword.OnePassword')], 15),
            'enpass': Manager('Enpass', 'enpass', [['enpass'], flatpak('io.enpass.Enpass')], 15),
            'proton': Manager('Proton Pass', 'protonpass', [['proton-pass'], flatpak('me.proton.Pass')], 18)}


def new_history():
    check.quit_clip()
    for file in check.DATA.glob('history*'):
        file.unlink()


def make_base():
    WORK.mkdir(exist_ok=True)
    BASE.unlink(missing_ok=True)
    for command, said in ((['db-create', '-p', str(BASE)], f'{OPENING}\n{OPENING}\n'),
                          (['add', '-u', PERSON, '-p', str(BASE), 'entry'], f'{OPENING}\n{PASSWORD}\n')):
        subprocess.run(['keepassxc-cli', *command], input=said, text=True, capture_output=True)
    return BASE.exists()


def settings_of_keepassxc(clears, minimises=False):
    folder = check.HOME / '.config/keepassxc'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'keepassxc.ini').write_text(f'[General]\nConfigVersion=2\nUpdateCheckMessageShown=true\nMinimizeOnCopy={str(minimises).lower()}\n'
                                          f'[GUI]\nCheckForUpdates=false\n[Security]\nClearClipboard={str(clears).lower()}\n')


def try_copy(manager, name, action, wanted, times, is_excluded=True, other=None):
    """Copies so often; says how many were made, kept out and recorded. "other" copies something else out of the same window."""
    made = recorded = out = 0
    for turn in range(times):
        if wanted is None:  # an address of its own each time, typed where the login window has the keyboard
            word = f'invented{random.randrange(10**6)}'
            keys().press('leftctrl', 'a')
            keys().type(word)
        else:
            word = wanted
            if other:  # first, so that the copy can be seen on the clipboard
                other()
                time.sleep(0.7)
                if clipboard() == word:
                    print(f'    {manager.name}, {name}, {turn + 1}: nothing else could be copied before')
                    continue
        before, now, offset = size(), order(), len(log())
        action()
        time.sleep(1.2)
        got = clipboard()
        if got != word:
            print(f'    {manager.name}, {name}, {turn + 1}: the clipboard has {got[:30]!r}')
            continue
        made += 1
        recorded += size() != before or order() != now
        out += bool(kept_out(offset))
    note = f'{made} of {times} copies made, {out} kept out because of the program, {recorded} recorded'
    if not made:
        print(f'not checked {manager.name}, {name} ({note})')
    elif is_excluded:
        say(f'{manager.name}, {name}: nothing recorded', recorded == 0 and out == made, note)
    else:
        say(f'{manager.name}, {name}: taken off the list it is recorded or kept out by its mark only', out == 0, note)
    return made, recorded


def managers(*names):
    """Each manager with the usual list; then once taken off the list, which shows that the program was the reason."""
    say('a throwaway database', make_base())
    settings_of_keepassxc(clears=False)
    there = all_managers()
    for name in names or there:
        manager = there[name]
        if not manager.command:
            print(f'not checked {manager.name}: it is not installed')
            continue
        new_history()
        for is_excluded in (True, False):
            set_list(removed=() if is_excluded else (manager.known,))
            say(f'{manager.name}: clip runs', start_clip())
            offset = len(log())
            with manager:
                if is_excluded:
                    picture(f'manager-{name}')
                    print(f'    {manager.name}: {manager.package()}; its window: {windows(offset)[-1:]}, for screen readers {active_window()}')
                manager.unlock()
                ways = manager.ways()
                for way, action, wanted in ways[:None if is_excluded else 1]:
                    other = next((does for name_, does, has in ways if wanted and has != wanted and 'menu' not in name_), None)
                    try_copy(manager, way, action, wanted, (5 if wanted else 3) if is_excluded else 1, is_excluded, other)
                if is_excluded:
                    print(f'    {manager.name}: ids kept out: {sorted(set(kept_out(offset)))}')
            if is_excluded:
                now = order()
                time.sleep(2)
                say(f'{manager.name}: nothing comes after it was closed', order() == now)
                say(f'{manager.name}: the password is in no file of Clip', not traces(PASSWORD), traces(PASSWORD))
            else:  # without a mark it is recorded now
                new_history()
    set_list()


def minimised():
    """KeePassXC minimises its window while it copies."""
    make_base()
    settings_of_keepassxc(clears=False, minimises=True)
    set_list()
    start_clip()
    manager = KeePassXC()
    with manager:
        manager.unlock()
        before, now = size(), order()
        keys().press('leftctrl', 'c')
        time.sleep(1.5)
        say('KeePassXC minimised on copying: the password is on the clipboard', clipboard() == PASSWORD, f'active: {active_window()[0]!r}')
        say('KeePassXC minimised on copying: nothing recorded', size() == before and order() == now and not traces(PASSWORD))
    settings_of_keepassxc(clears=False)


# ---- Klipper puts an old content back

def refill():
    make_base()
    settings_of_keepassxc(clears=False)
    set_list(added=[('Offer', 'clip-offer')])
    start_clip()
    quick.combination('paste-plain', quick.META + quick.SHIFT + ord('J'))
    time.sleep(1)
    word = f'secretword{time.time():.0f}'

    def nothing(name):
        say(f'{name}: nothing recorded', word not in check.titles() and PASSWORD not in check.titles() and not traces(word) and not traces(PASSWORD),
            f'on the clipboard: {clipboard()[:24]!r}')

    def refuses(name):
        with paste.Editor() as target:
            keys().press(*paste.PLAIN)
            time.sleep(1)
            said = [text for program in previews.programs() for item in previews.parts(program) if previews.has(item, 'SHOWING')
                    and ('Clip' in (text := previews.name_of(item)) or 'истории' in text) and len(text) > 30]  # a notification of the desktop
            picture('refill-refused' + ('-again' if 'again' in name else ''))
            say(f'{name}: nothing is pasted without formatting', target.text() == '', repr(target.text()))
            say(f'{name}: it says why', any('исключённой программы' in text for text in said), said)

    # An excluded program without a mark: Klipper keeps its text, and puts it back when the next owner has gone.
    def in_window(text):
        """KWin lets a window copy only after a key was pressed in it."""
        program = Offer('wayland' if WAYLAND else 'xcb', '--window', 'clip-offer', '--text', text, '--on-key')
        time.sleep(1)
        keys().press('c')
        return program
    offer = in_window(word)
    time.sleep(1.5)
    say('the excluded program has copied', clipboard() == word and bool(kept_out()) and kept_out()[-1] == 'clip-offer', kept_out()[-1:])
    asked = offer.close()
    print(f'    asked of the excluded program, by Klipper as well: {asked}')
    time.sleep(1)
    nothing('Klipper keeps the text of the closed program')
    other = Offer('wayland' if WAYLAND else 'xcb', '--html', '<b>only formatted</b>')  # Klipper does not keep this
    time.sleep(1.5)
    other.close()
    time.sleep(2)
    print(f'    after the second program has gone: {clipboard()[:40]!r}')
    say('Klipper put the text back', clipboard() == word)
    nothing('put back by Klipper')
    refuses('put back by Klipper')
    for name in ('clip-recorder', 'clip'):
        for pid in pids(name):
            os.kill(pid, signal.SIGKILL)
    time.sleep(1)
    start_clip()
    nothing('put back, after both programs were started again')
    refuses('put back, after both programs were started again')

    offer = in_window(word + 'quick')
    offer.close()  # before anybody could read it
    time.sleep(2)
    nothing('a program that closes at once')
    manager = KeePassXC()
    with manager:
        manager.unlock()
        keys().press('leftctrl', 'c')
        time.sleep(1)
        say('KeePassXC: the password is on the clipboard', clipboard() == PASSWORD)
        other = Offer('wayland' if WAYLAND else 'xcb', '--html', '<b>only formatted</b>')
        time.sleep(1)
        other.close()
    time.sleep(2)
    nothing('KeePassXC closed, Klipper puts something back')
    say('the next ordinary copy is recorded', check.record(f'after the refill {time.time():.0f}'))
    set_list()


# ---- ordinary copies right after a manager

def ordinary(count='20'):
    make_base()
    settings_of_keepassxc(clears=False)
    set_list()
    start_clip()
    editors = [paste.Editor, paste.Firefox] if not check.ON_GNOME else [paste.Firefox]
    recorded = tried = soon = 0
    manager = KeePassXC()
    for editor in editors:
        with editor() as target:
            with manager:
                manager.unlock()
                for turn in range(int(count) // len(editors)):
                    if active_window()[0].lower() != 'keepassxc':
                        keys().press('leftalt', 'tab')
                        time.sleep(0.5)
                    keys().press('leftctrl', 'c')  # an excluded copy
                    time.sleep(0.5)
                    keys().press('leftalt', 'tab')
                    left = time.monotonic()
                    word = f'ordinary {turn} {random.randrange(10**6)}'
                    target.clean()
                    keys().type(word)
                    keys().press('leftctrl', 'a')
                    time.sleep(max(0, 1 - (time.monotonic() - left)))
                    if active_window()[0] != target.window[0]:
                        print(f'    {active_window()[0]!r} is active instead of {target.name}')
                        continue
                    tried += 1
                    keys().press('leftctrl', 'c')
                    recorded += wait(lambda: check.titles(1) == [word], 3)
                for turn in range(5 // len(editors) + 1):  # the text is still marked; it comes to the top again if it is recorded
                    keys().press('leftalt', 'tab')
                    time.sleep(0.5)
                    keys().press('leftctrl', 'c')
                    time.sleep(0.5)
                    now = order()
                    keys().press('leftalt', 'tab')
                    keys().press('leftctrl', 'c')
                    soon += not wait(lambda: order() != now, 1.5)
    say('ordinary copies 1 s after KeePassXC', tried >= 0.8 * int(count) and recorded == tried, f'{recorded} of {tried} recorded')
    print(f'    at once after KeePassXC: {soon} of {(5 // len(editors) + 1) * len(editors)} kept out')
    say('the password was not recorded meanwhile', PASSWORD not in check.titles(500) and not traces(PASSWORD))


# ---- after the copy

def excluded_copy(keep=False):
    """KeePassXC with its password on the clipboard."""
    manager = KeePassXC()
    manager.__enter__()
    manager.unlock()
    keys().press('leftctrl', 'c')
    time.sleep(1)
    say('the password is on the clipboard', clipboard() == PASSWORD)
    return manager


def nothing_of(name, now):
    say(f'{name}: nothing in the history or a file of Clip', order() == now and not traces(PASSWORD), traces(PASSWORD))


def life():
    make_base()
    settings_of_keepassxc(clears=False)
    set_list()
    say('clip runs', start_clip())
    now = order()
    manager = excluded_copy()
    check.quit_clip()
    start_clip()
    nothing_of('Clip quit and started again', now)
    for name in ('clip-recorder', 'clip'):
        for pid in pids(name):
            os.kill(pid, signal.SIGKILL)
    time.sleep(1)
    start_clip()
    nothing_of('both killed', now)
    manager.__exit__()
    time.sleep(2)
    nothing_of('KeePassXC closed', now)
    say('the next copy is recorded', check.record(f'after the excluded one {time.time():.0f}'))


def locked():
    """Locking and unlocking with an excluded copy on the clipboard."""
    make_base()
    settings_of_keepassxc(clears=False)
    set_list()
    start_clip()
    now = order()
    manager = excluded_copy()
    number = check.session_number()
    subprocess.run(['loginctl', 'lock-session', number])
    time.sleep(5)
    subprocess.run(['loginctl', 'unlock-session', number])
    time.sleep(4)
    nothing_of('locked and unlocked', now)
    manager.__exit__()
    say('the next copy is recorded', check.record(f'after the lock {time.time():.0f}'))


def open_settings(page='Приватность'):
    subprocess.run(['clip', '--settings'], timeout=10)
    came = wait(lambda: active_window()[0] == 'clip' and 'настройки' in active_window()[1], 5)
    if came and page:
        push(page)
    return came


def pause():
    """Five minutes over a restart, shown by tray and window, and ended by themselves."""
    start_clip()
    say('the page opens', open_settings())
    say('5 minutes are chosen on the page', push('5 минут') and wait((RUNTIME / 'paused').exists, 2))
    begun = time.monotonic()
    time.sleep(1)
    picture('pause-page')
    keys().press('leftalt', 'f4')
    subprocess.run(['clip'], timeout=10)
    time.sleep(1.5)
    say('the main window names the end', find('clip', 'приостановлена до') is not None)
    picture('pause-window')
    keys().press('leftalt', 'f4')
    if ON_PLASMA:
        place = sources.find_icon()
        if place:
            sources.pointer().move(*place)
            time.sleep(1.5)
        picture('pause-tray')
    check.quit_clip()
    start_clip()
    before = size()
    offer = Offer('wayland' if WAYLAND else 'xcb', '--text', f'in the pause {time.time():.0f}')
    time.sleep(1.5)
    offer.close()
    say('the pause outlasts a restart', (RUNTIME / 'paused').exists() and size() == before)
    say('the pause ends by itself after 5 minutes', wait(lambda: not (RUNTIME / 'paused').exists(), 330) and time.monotonic() - begun > 295,
        f'{time.monotonic() - begun:.0f} s')
    say('and copies are recorded', check.record(f'after the pause {time.time():.0f}'))


def nameless():
    """As if Clip were built for another version of Qt."""
    if check.ON_GNOME:
        print('not checked: on GNOME the extension names the programs, whatever the version of Qt')
        return
    start_clip(times='connection=0')
    subprocess.run(['clip'], timeout=10)
    time.sleep(12)
    texts = [text for window in quick.of_clip() for text in quick.shown_texts(window) if 'сключени' in text]
    picture('nameless-window')
    say('the message says that the exclusions do not work', bool(texts), texts)
    keys().press('leftalt', 'f4')
    open_settings()
    picture('nameless-page')
    start_clip()


# ---- the settings window

def fill(count=20):
    """Real copies out of an editor and two pictures."""
    with paste.Editor() as target:
        for number in range(count):
            target.clean()
            keys().type(f'real {number} {random.randrange(10**6)}')
            keys().press('leftctrl', 'a')
            keys().press('leftctrl', 'c')
            time.sleep(0.4)
    for number in range(2):
        paste.copy('--png', f'{400 + number}x300')


def settings():
    set_list()
    CONF.unlink(missing_ok=True)
    start_clip()
    fill()
    say('real copies are there', size() >= 20, size())
    is_page = lambda: active_window()[0] == 'clip' and 'настройки' in active_window()[1]

    def by_window(action):
        subprocess.run(['clip'], timeout=10)
        wait(lambda: active_window()[0] == 'clip', 4)
        action()
    ways = {'clip --settings': lambda: subprocess.run(['clip', '--settings'], timeout=10),
            'Ctrl+,': lambda: by_window(lambda: keys().press('leftctrl', 'comma')),
            'the menu of the window': lambda: by_window(lambda: (push('Меню'), keys().press('up'), keys().press('up'), time.sleep(0.2), keys().press('enter')))}
    with paste.Editor() as other:
        for name, way in ways.items():
            for number in ('first', 'second'):
                way()
                say(f'settings by {name}, {number} time: in front with the keyboard', wait(is_page, 5), active_window())
                if number == 'first':
                    keys().press('leftalt', 'tab')
                    time.sleep(0.5)
            say(f'settings by {name}: one window', sum('настройки' in previews.name_of(window) for window in quick.of_clip()) == 1)
            keys().press('leftalt', 'f4')
            time.sleep(0.7)
            if active_window()[0] == 'clip':
                keys().press('leftalt', 'f4')
                time.sleep(0.7)
    check.quit_clip()
    start_clip('--settings')
    windows_now = [previews.name_of(window) for window in quick.of_clip()]
    say('Clip starts with only the settings', len(windows_now) == 1 and 'настройки' in windows_now[0], windows_now)
    keys().press('leftalt', 'f4')
    say('closing them leaves the recording', check.record(f'without the settings {time.time():.0f}'))

    check.quit_clip()
    with open(CONF, 'a') as file:
        file.write('[history]\nmaxEntries=5\n')
    start_clip()
    open_settings(None)
    picture('settings-five')
    say('a limit from the file is shown', find('clip', '5') is not None)
    keys().press('leftalt', 'f4')
    check.quit_clip()
    CONF.unlink(missing_ok=True)

    start_clip()
    open_settings(None)
    say('clearing asks', push('Очистить часть истории…') and wait(lambda: find('clip', 'За последний час'), 3))
    picture('clear-part')
    before = size()
    keys().press('esc')
    say('Escape closes only the question', wait(is_page, 2) and size() == before)
    if push('Удалить всё…') and wait(lambda: find('clip', 'Удалить всю историю, вместе'), 3):
        picture('delete-all')
        push('Удалить всё')
    say('the whole history is deleted', wait(lambda: size() == 0, 10), size())
    time.sleep(4)
    files = sorted(path.name for path in check.DATA.iterdir() if path.name.startswith('history'))
    say('only the new file is left', set(files) <= {'history.db', 'history.db-wal', 'history.db-shm'}, files)
    say('nothing of the copies is in it', not traces('real 1 '), traces('real 1 '))
    say('the next copy appears', check.record(f'new history {time.time():.0f}'))


def shots():
    """Page, dialog, question and message in both themes."""
    set_list(added=[('KWrite', 'org.kde.kwrite')])
    start_clip()
    fill(3)
    for theme in ('light', 'dark') if ON_PLASMA else ('light',):
        if ON_PLASMA:
            subprocess.run(['plasma-apply-colorscheme', {'light': 'BreezeLight', 'dark': 'BreezeDark'}[theme]], capture_output=True)
            time.sleep(2)
        open_settings()
        time.sleep(1)
        picture(f'privacy-{theme}')
        if push('Подробнее'):
            picture(f'privacy-{theme}-more')
        if push('Добавить программу'):
            time.sleep(1)
            picture(f'privacy-{theme}-dialog')
            keys().press('esc')
        keys().press('leftalt', 'f4')
        time.sleep(1)
    if ON_PLASMA:
        subprocess.run(['plasma-apply-colorscheme', 'BreezeLight'], capture_output=True)


# ---- before

FLATPAKS = ('org.keepassxc.KeePassXC', 'com.bitwarden.desktop', 'com.onepassword.OnePassword', 'io.enpass.Enpass', 'me.proton.Pass')


def prepare():
    say('no other programs are asked for data here', bool(re.match('clip-', os.uname().nodename)), os.uname().nodename)
    folder = check.HOME / '.config/environment.d'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'clip-live.conf').write_text('LANGUAGE=ru\n')
    subprocess.run(['systemctl', '--user', 'set-environment', 'LANGUAGE=ru'])
    if ON_PLASMA:  # its question would be the active window
        subprocess.run(['kwriteconfig6', '--file', 'kwalletrc', '--group', 'Wallet', '--key', 'Enabled', 'false'])
    if shutil.which('dnf'):
        sources.prepare()
        subprocess.run(['sudo', 'dnf', 'install', '-y', '-q', '--skip-unavailable', 'keepassxc', 'keepass', 'secrets', 'flatpak', 'xprop', 'xwininfo'], capture_output=True)
        flatpaks = [*FLATPAKS, *([] if shutil.which('secrets') else ['org.gnome.World.Secrets'])]
        command = ('flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo; for id in '
                   + ' '.join(flatpaks) + '; do flatpak install --user -y --noninteractive flathub "$id"; done')
    else:
        import gnome
        gnome.prepare()
        subprocess.run(['sudo', 'env', 'DEBIAN_FRONTEND=noninteractive', 'apt-get', 'install', '-y', '-qq', 'keepass2'], capture_output=True)
        command = 'for name in keepassxc bitwarden 1password enpass proton-pass; do sudo snap install "$name" || sudo snap install --classic "$name"; done'
    subprocess.Popen(['sh', '-c', command + '; echo finished'], stdout=open(WORK / 'downloads.txt', 'w'), stderr=subprocess.STDOUT, start_new_session=True)


def downloads():
    file = WORK / 'downloads.txt'
    say('the downloads have ended', wait(lambda: 'finished' in file.read_text(), 600))
    print('    ' + '\n    '.join(line for line in file.read_text().splitlines()[-40:] if re.search('error|install|finished', line, re.I)))
    for name, manager in all_managers().items():
        print(f'    {name}: {manager.command}, {manager.package() if manager.command else "not there"}')


def recognised(*names):
    """For managers that let nobody copy without an account: another program copies while their window is active."""
    new_history()
    make_base()
    set_list()

    def copied():
        """What a copy of another program was asked for."""
        offer = subprocess.Popen(['clip-offer', '-platform', 'xcb', '--text', f'invented{random.randrange(10**6)}'], stdout=subprocess.PIPE, text=True)
        offer.stdout.readline()
        time.sleep(1.2)
        offer.kill()
        return offer.stdout.read().split()
    there = all_managers()
    for name in names or there:
        manager = there[name]
        if not manager.command:
            print(f'not checked {manager.name}: it is not installed')
            continue
        check.quit_clip()
        previews.screen_reader()
        with manager:
            time.sleep(2)
            # The desktop itself asks for each copy, and some managers do: GNOME Shell once, Plasma for its own history.
            alone = [copied() for _ in range(3)]
            start_clip()
            offset, before = len(log()), size()
            picture(f'recognised-{name}')
            asked = copied()
            say(f'{manager.name}: a copy while its window is active is kept out', bool(kept_out(offset)) and size() == before and any(sorted(asked) == sorted(usual) for usual in alone),
                f'{sorted(set(kept_out(offset)))}, asked for {asked}, without Clip for {alone}; its window: {windows()[-1:]}')


STEPS = {'prepare': prepare, 'downloads': downloads, 'recognised': recognised, 'managers': managers, 'minimised': minimised, 'refill': refill, 'ordinary': ordinary,
         'life': life, 'locked': locked, 'pause': pause, 'nameless': nameless, 'settings': settings, 'shots': shots}
if __name__ == '__main__':
    step, arguments = sys.argv[1], sys.argv[2:]
    print(f'== privacy: {step} {" ".join(arguments)}', flush=True)
    os.environ['LANGUAGE'] = 'ru'
    begun = time.monotonic()
    try:
        STEPS[step](*arguments)
    except Exception as error:
        say(f'the step {step} gets to its end', False, repr(error))
    print(f'    {time.monotonic() - begun:.0f} s')
    sys.exit(check.failures != 0)
