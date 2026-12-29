#!/usr/bin/python3
"""Pasting into real programs of a Plasma session; started by "session.sh run paste.py STEP...".

Before each paste a text of its own is copied and then another one, so what arrives was put on the clipboard by Clip. A
witness, an editor with an empty file, lies below all the time: whatever is pasted into a wrong window ends there or in Clip.
A paste in a wrong window, or one that Clip took for arrived and that is not in the target, ends the run at once (exit 3)."""
import collections
import contextlib
import http.server
import os
import pathlib
import re
import shutil
import signal
import statistics
import subprocess
import sys
import threading
import time
import zipfile

import check
import previews
import quick
import sources
from check import WORK, Offer, keys, output, picture, pids, say, wait
from previews import active_window

LOG = WORK / 'paste.log'
FOLDER = WORK / 'paste'
ON_WAYLAND = bool(os.environ.get('WAYLAND_DISPLAY'))
OUTCOMES = ('arrived', 'not sent', 'combination taken', 'clipboard lost', 'not taken', 'unsure', 'maybe elsewhere')  # the numbers in the log of Clip
number = int(time.time()) % 100_000 * 100  # also as the word to search for: digits are the same in both layouts


class Stop(Exception):
    """The change stops here."""


# ---- Clip

clip = None


def start_clip(times='log=1'):
    """With its own log; the paste is told there in one line."""
    global clip
    if clip:  # as long as nobody has asked for its end it is still in the list of processes
        with contextlib.suppress(subprocess.TimeoutExpired):
            clip.terminate()
            clip.wait(6)
    if not check.quit_clip():
        return False
    previews.screen_reader()
    with open(LOG, 'a') as log:
        clip = subprocess.Popen(['clip', '--background'], stdout=log, stderr=log, start_new_session=True,
                                env={**os.environ, 'CLIP_TEST_TIMES': times, 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'})
    came = wait(lambda: bool(pids('clip')) and bool(pids('clip-recorder')), 10)
    time.sleep(3)
    return came


def told():
    """What Clip has said about pastes: (program, outcome)."""
    text = LOG.read_text(errors='replace') if LOG.exists() else ''
    return [(program, OUTCOMES[int(outcome)]) for program, outcome in re.findall(r'clip: paste program=(\S*) outcome=(\d)', text)]


def unknown_readers():
    text = LOG.read_text(errors='replace') if LOG.exists() else ''
    return collections.Counter(re.findall(r'clip: paste into (\S*): the asking program could not be found', text))


def copy(*options, seconds=5):
    """The program that has copied stays until Clip has the copy: a large one takes seconds."""
    before = check.order()
    offer = Offer('wayland' if ON_WAYLAND else 'xcb', *options)
    came = wait(lambda: check.order() != before, seconds)
    offer.close()
    if not came:
        raise RuntimeError(f'the copy {options[0]} was not recorded')


def offer_text():
    """A new text as the second entry of the list."""
    global number
    number += 1
    text = f'Вставка {number} ёЁ paste'
    copy('--text', text)
    copy('--text', f'davor {number:x}')  # not found by a search for the number
    if check.titles(2)[1:] != [text]:
        raise RuntimeError(f'the entries are {check.titles(2)}')
    return text


# ---- programs under the window; each is ended by the number it was started with

class Target:
    process = None
    seconds = 2
    name = ''

    def spawn(self, *command, **environment):
        self.process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True,
                                        env={**os.environ, **environment})

    def __enter__(self):
        FOLDER.mkdir(parents=True, exist_ok=True)
        before = active_window()
        self.open()
        if not wait(lambda: active_window() not in (before, ('', '')), 25):
            self.__exit__()
            raise RuntimeError(f'the window of {self.name} did not open')
        time.sleep(self.seconds)
        self.settle()
        self.window = active_window()
        return self

    def __exit__(self, *_):
        for sign in (signal.SIGTERM, signal.SIGKILL):
            with contextlib.suppress(ProcessLookupError):
                os.killpg(self.process.pid, sign)
            with contextlib.suppress(subprocess.TimeoutExpired):
                self.process.wait(4)
                break
        time.sleep(1)

    def settle(self):
        pass

    def clean(self):
        keys().press('leftctrl', 'a')
        keys().press('backspace')

    def is_active(self):
        return active_window()[0] == self.window[0] != ''


class Editor(Target):
    def __init__(self, platform=None, file='editor.txt'):
        self.name = 'kate-x11' if platform == 'xcb' else 'kate'
        self.platform = platform or ('wayland' if ON_WAYLAND else 'xcb')
        self.file = FOLDER / file

    def open(self):
        self.file.write_text('')
        self.spawn(*(['kate', '-b', '-n'] if shutil.which('kate') else ['kwrite']), str(self.file), QT_QPA_PLATFORM=self.platform)

    def is_active(self):  # the witness is the same program
        return super().is_active() and self.file.name in active_window()[1]

    def text(self):
        keys().press('leftctrl', 's')
        time.sleep(0.4)
        return self.file.read_text().rstrip('\n')

    def got(self, text):
        keys().press('leftctrl', 's')
        return wait(lambda: self.file.read_text().rstrip('\n') == text, 2)


class Firefox(Target):
    name, seconds, value = 'firefox', 5, ''

    def open(self):
        owner = self

        class Page(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                self.send_response(200)
                self.send_header('Content-Type', 'text/html; charset=utf-8')
                self.end_headers()
                self.wfile.write(b'<title>page</title><b id=b>bold words</b><textarea autofocus rows=20 cols=80 '
                                 b'oninput="fetch(\'/\',{method:\'POST\',body:value})"></textarea>')

            def do_POST(self):
                owner.value = self.rfile.read(int(self.headers['Content-Length'])).decode()
                self.send_response(204)
                self.end_headers()

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Page)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        profile = FOLDER / 'firefox'
        profile.mkdir(exist_ok=True)
        (profile / 'user.js').write_text(''.join(f'user_pref("{key}", {value});\n' for key, value in {
            'browser.aboutwelcome.enabled': 'false', 'browser.shell.checkDefaultBrowser': 'false', 'termsofuse.bypassNotification': 'true',
            'datareporting.policy.dataSubmissionPolicyBypassNotification': 'true', 'browser.startup.homepage_override.mstone': '"ignore"',
            'datareporting.healthreport.uploadEnabled': 'false', 'app.normandy.enabled': 'false'}.items()))
        self.spawn(shutil.which('firefox') or 'firefox-esr', '--new-instance', '--profile', str(profile), f'http://127.0.0.1:{self.server.server_port}/')

    def __exit__(self, *_):
        super().__exit__()
        self.server.shutdown()

    def text(self):
        time.sleep(0.4)
        return self.value

    def got(self, text):
        return wait(lambda: self.value == text, 2)


class Writer(Target):
    name, seconds = 'writer', 6

    def open(self):
        source = FOLDER / 'writer.txt'
        source.write_text('empty')
        self.file = FOLDER / 'writer.odt'
        profile = f'-env:UserInstallation=file://{FOLDER}/office'
        subprocess.run(['soffice', profile, '--headless', '--convert-to', 'odt', '--outdir', str(FOLDER), str(source)], capture_output=True, timeout=120)
        self.spawn('soffice', profile, '--norestore', '--nologo', str(self.file))

    def settle(self):
        keys().press('esc')  # the welcome of a new profile
        time.sleep(1)

    def text(self):
        keys().press('leftctrl', 's')
        time.sleep(1)
        return self.saved()

    def parts(self):
        try:
            return zipfile.ZipFile(self.file).namelist()
        except (OSError, zipfile.BadZipFile):  # it is just being saved
            return []

    def saved(self):
        try:
            content = zipfile.ZipFile(self.file).read('content.xml').decode()
        except (OSError, KeyError, zipfile.BadZipFile):
            return ''
        return re.sub('<[^>]*>', '', content[content.find('<office:text'):])

    def got(self, text):
        keys().press('leftctrl', 's')
        return wait(lambda: self.saved().strip() == text, 4)


class Terminal(Target):
    COMMANDS = {'konsole': ('konsole', '--separate', '-e'), 'ptyxis': ('ptyxis', '--standalone', '--'), 'kgx': ('kgx', '-e')}

    def __init__(self, name='konsole'):
        self.name = name

    def open(self):
        self.file = FOLDER / f'{self.name}.txt'
        self.file.write_text('')
        script = FOLDER / f'{self.name}.sh'
        script.write_text(f'exec cat > {self.file}\n')
        command = self.COMMANDS[self.name]
        self.spawn(*command, *([f'sh {script}'] if command[-1] == '-e' and self.name == 'kgx' else ['sh', str(script)]))

    def clean(self):
        pass  # every paste has a line of its own

    def text(self):
        keys().press('enter')
        time.sleep(0.4)
        return self.file.read_text().rstrip('\n').split('\n')[-1]

    def got(self, text):
        time.sleep(0.2)  # Clip knows of the request before its keys are up again, and Ctrl+Shift+Enter is no Enter
        keys().press('enter')
        return wait(lambda: self.file.read_text().rstrip('\n').split('\n')[-1] == text, 2)


TARGETS = {'kate': Editor, 'firefox': Firefox, 'writer': Writer, 'konsole': Terminal, 'kate-x11': lambda: Editor('xcb')}


@contextlib.contextmanager
def witness():
    """Nothing may arrive here."""
    with Editor(file='witness.txt') as below:
        yield
        # The targets above are closed, so it is active again.
        found = below.text() if wait(below.is_active, 5) else None
        say('no text in the window below', found == '', repr(found))
        if found:
            raise Stop('a paste in a wrong window')


# ---- layouts

def set_layouts():
    quick.write('kxkbrc', 'Layout', 'LayoutList', value='us,ru')
    quick.write('kxkbrc', 'Layout', 'Use', value='true')
    subprocess.run(['dbus-send', '--session', '--type=signal', '/Layouts', 'org.kde.keyboard.reloadConfig'])
    time.sleep(2)


by_fcitx = False


def layout(name):
    if by_fcitx:
        wanted = f'keyboard-{name}'
        subprocess.run(['fcitx5-remote', '-s', wanted], capture_output=True)
        good = wait(lambda: output('fcitx5-remote', '-n') == wanted, 2)
    else:
        call = lambda *words: output('busctl', '--user', 'call', 'org.kde.keyboard', '/Layouts', 'org.kde.KeyboardLayouts', *words)
        index = ('us', 'ru').index(name)
        call('setLayout', 'u', str(index))
        good = wait(lambda: call('getLayout') == f'u {index}', 2)
    time.sleep(0.3)
    if not good:
        say(f'layout {name} is active', False)
    return good


# ---- one paste

def choose_in_small():
    keys().press(*quick.QUICK)
    if not wait(quick.is_open, 3):
        return False
    keys().press('down')
    time.sleep(0.1)
    keys().press('enter')
    return True


def paste(target, choose=choose_in_small):
    """Returns (what became of it, seconds from Enter to the word of Clip)."""
    text = offer_text()
    if not wait(target.is_active, 3):
        return 'target not active', 0
    target.clean()
    before = len(told())
    if not choose():
        keys().press('esc')
        return 'window did not open', 0
    begin = time.monotonic()
    wait(lambda: len(told()) > before, 5)
    took = time.monotonic() - begin
    outcome = told()[before][1] if len(told()) > before else 'nothing said'
    if not wait(target.is_active, 3):
        picture(f'paste-{target.name}-another-window')
        raise Stop(f'{target.name}: after the paste {active_window()} is active; Clip says "{outcome}"')
    arrived = target.got(text)
    if outcome == 'arrived' and not arrived:
        picture(f'paste-{target.name}-lost')
        raise Stop(f'{target.name}: Clip says that "{text}" has arrived, found {target.text()[:80]!r}')
    if arrived and outcome != 'arrived':
        return f'arrived, but Clip says "{outcome}"', took
    return ('arrived' if arrived else f'only copied: {outcome}'), took


pastes = collections.Counter()  # of the steps under the limits: one in 50 may be only copied, if Clip says so


def rounds(target, count, label='', limit=0, **options):
    """`limit`: so many may be only copied; None if the step judges them all together."""
    results, times = collections.Counter(), []
    for _ in range(count):
        result, took = paste(target, **options)
        results[result] += 1
        if result == 'arrived':
            times.append(took)
    copied = sum(times for result, times in results.items() if result.startswith('only copied: ') and result != 'only copied: nothing said')
    faults = count - results['arrived'] - copied
    pastes.update(all=count, copied=copied, faults=faults)
    speed = f'; Enter to request: middle {statistics.median(times):.2f} s, longest {max(times):.2f} s' if times else ''
    say(f'{label or target.name}: {count} pastes', faults == 0 and copied <= (count if limit is None else limit), f'{dict(results)}{speed}')


def readers():
    print(f'    program that asked not found, all pastes so far: {dict(unknown_readers())}')


# ---- the steps

def programs(names='kate=50,firefox=25,writer=25,konsole=25,kate-x11=25'):
    """1: texts into real programs, half with each layout."""
    if not by_fcitx:
        set_layouts()
    pastes.clear()
    with witness():
        for word in names.split(','):
            name, _, count = word.partition('=')
            with TARGETS[name]() as target:
                for i, language in enumerate(('us', 'ru')):
                    layout(language)
                    rounds(target, (int(count) + 1 - i) // 2, f'{name}, {language}', limit=None)
                picture(f'paste-{name}')
                layout('us')
    # One program with 25 pastes may have the one fault that all of them together may have.
    say('all programs together: at most one paste in 50 only copied, and said', pastes['faults'] == 0 and pastes['copied'] <= pastes['all'] // 50,
        dict(pastes))
    readers()


def fcitx(names='kate=50,firefox=50,konsole=50'):
    """The same with Fcitx5 as KWin's input method. Only KWin starts it."""
    global by_fcitx
    folder = pathlib.Path('/usr/share/applications')
    file = next(folder.glob('*citx5*wayland-launcher*.desktop'), folder / 'org.fcitx.Fcitx5.desktop')
    if not pids('fcitx5'):
        config = check.HOME / '.config/fcitx5/profile'
        config.parent.mkdir(parents=True, exist_ok=True)
        if not config.exists():
            config.write_text('[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=keyboard-ru\n\n[Groups/0/Items/0]\nName=keyboard-us\nLayout=\n\n'
                              '[Groups/0/Items/1]\nName=keyboard-ru\nLayout=\n\n[GroupOrder]\n0=Default\n')
        quick.write('kwinrc', 'Wayland', 'InputMethod', value=str(file))
        output('busctl', '--user', 'call', 'org.kde.KWin', '/KWin', 'org.kde.KWin', 'reconfigure')
    if not say('Fcitx5 runs', wait(lambda: pids('fcitx5'), 10)):
        return
    time.sleep(3)
    by_fcitx = True
    programs(names)
    by_fcitx = False


def punto():
    """Punto beside Clip: ten pastes, then Pause after a word typed behind a paste. Not a condition."""
    global by_fcitx
    by_fcitx = True
    with Editor() as target:
        for language, wanted in (('us', 'привет'), ('ru', 'ghbdtn')):
            layout(language)
            rounds(target, 5, f'beside Punto, {language}', limit=1)
            for _ in range(2):
                layout(language)
                result, _ = paste(target)
                before = target.text()
                keys().type(' ghbdtn')
                keys().press('pause')
                time.sleep(0.7)
                found = target.text()
                print(f'    {language}: {result}; Pause made of the word: {found.removeprefix(before)!r}, wanted {" " + wanted!r}')
        layout('us')
    by_fcitx = False


def frozen():
    """2: Kate hangs after it has got the keyboard back. If it hangs before that, it gets the keyboard and the keys in one go and
    Qt loses the keys: then Clip's words stay, and nothing is pasted."""
    start_clip('log=1,paste-settle=600')
    with Editor() as target:
        text = offer_text()
        before = len(told())
        keys().press(*quick.QUICK)
        wait(quick.is_open, 3)
        keys().press('down')
        time.sleep(0.1)
        keys().press('enter')
        time.sleep(0.35)
        os.kill(target.process.pid, signal.SIGSTOP)
        time.sleep(2.2)
        picture('paste-frozen-told')
        os.kill(target.process.pid, signal.SIGCONT)
        time.sleep(1.5)
        picture('paste-frozen-withdrawn')
        say('frozen editor: said first, text there once', told()[before:] == [(told()[-1][0], 'not taken')] and target.got(text), told()[before:])
    start_clip()


PICTURE, FILES = 3, 4  # kinds of entries in the history


def one(target, name, wanted, kind, *options):
    """An entry of this kind, made with these options."""
    before = len(told())
    copy(*options, seconds=20)
    entry = check.newest()
    if entry.get('type') != kind:
        raise RuntimeError(f'{name}: the newest entry is {entry}')
    copy('--text', f'davor {time.time():.3f}')
    if not wait(target.is_active, 3) or not choose_in_small():
        say(f'{name}: {wanted}', False, f'not chosen, active {active_window()}')
        return
    wait(lambda: len(told()) > before, 8)
    time.sleep(1)
    picture(f'paste-{name}')
    found = [outcome for _, outcome in told()[before:]]
    say(f'{name}: {wanted}', found == [wanted], found)


def kinds():
    """3 and 4: a large picture, a picture into a terminal, files into Dolphin."""
    with Writer() as target:
        one(target, 'picture of 60 MB into Writer', 'arrived', PICTURE, '--png', '1201x801', '--size', '60')
        time.sleep(3)
        keys().press('leftctrl', 's')
        say('the picture is in the document', wait(lambda: any('Pictures/' in name for name in target.parts()), 30))
    with Terminal() as target:
        one(target, 'picture into Konsole', 'not taken', PICTURE, '--png', '33x44')
    source, to = FOLDER / 'from', FOLDER / 'to'
    shutil.rmtree(to, ignore_errors=True)
    for folder in (source, to):
        folder.mkdir(parents=True, exist_ok=True)
    names = ('one.txt', 'two.txt')
    for name in names:
        (source / name).write_text('invented')

    class Dolphin(Target):
        name, seconds = 'dolphin', 3

        def open(self):
            self.spawn('dolphin', '--new-window', str(to))

    with Dolphin() as target:
        one(target, 'two files into Dolphin', 'arrived', FILES, '--files', *[f'file://{source}/{name}' for name in names])
        say('files copied, originals still there', wait(lambda: all((to / name).exists() for name in names), 5)
            and all((source / name).exists() for name in names))


def main(ways='hotkey,tray'):
    """5: from the main window."""
    def choose(opening):
        opening()
        if not wait(lambda: active_window()[0] == 'clip', 4):
            return False
        time.sleep(0.5)
        keys().type(str(number))
        time.sleep(0.8)
        keys().press('enter')
        return True

    openings = {'hotkey': lambda: keys().press(*quick.HISTORY), 'tray': sources.click_icon}
    with witness(), Editor() as target:
        for way in ways.split(','):
            layout('us')
            rounds(target, 5, f'main window, opened by {way}', limit=0, choose=lambda: choose(openings[way]))


PLAIN = ('leftmeta', 'leftshift', 'j')


def plain():
    """6: the hotkey without formatting after a copy in Firefox."""
    quick.combination('paste-plain', quick.META + quick.SHIFT + ord('J'))
    time.sleep(1)
    arrived, faults = 0, []
    with Firefox():
        for turn in range(10):
            sources.pointer().click(0.5, 0.85)  # out of the text field, so that the page itself is selected
            keys().press('leftctrl', 'a')
            keys().press('leftctrl', 'c')
            time.sleep(1)
            had = output('timeout', '3', 'wl-paste', '-l').split()
            with Editor() as target:  # Firefox is active again when it has closed
                keys().press(*PLAIN)
                time.sleep(1.2)
                found = target.text()
                has = output('timeout', '3', 'wl-paste', '-l').split()
                good = 'text/html' in had and 'text/html' not in has and found.count('bold words') == 1
                arrived += good
                if not good:
                    faults.append(f'{found!r}, html before {"text/html" in had}, after {"text/html" in has}')
    say('hotkey without formatting after a copy in Firefox', arrived == 10, f'{arrived} of 10 {faults[:3]}')
    with Editor() as target:
        copy('--text', 'held', '--html', '<b>held</b>')
        time.sleep(1)
        for value, order in ((1, PLAIN), (0, reversed(PLAIN))):
            for key in order:
                keys().device.write(keys().codes.EV_KEY, keys().codes.ecodes['KEY_' + key.upper()], value)
                keys().device.syn()
                time.sleep(0.02)  # KWin misses a combination whose keys come all at once
            time.sleep(0.5)
        time.sleep(1)
        found = target.text()
        say('held for 0.5 s: pasted once', found == 'held', repr(found))
    window = check.start('systemsettings', 'kcm_keys', seconds=6)
    keys().type('clip')
    time.sleep(1.5)
    picture('paste-settings-page')
    window.terminate()
    print(f'    Plasma lists: {quick.plasma("allActionsForComponent", "as", "4", "org.clip.Clip", "", "", "")}')


def killed():
    """7: Clip ends between the keys."""
    start_clip('log=1,paste-gap=500')
    with Editor() as target:
        text = offer_text()
        before = len(told())
        say('chosen', choose_in_small() and wait(lambda: not quick.small(), 2))
        time.sleep(0.3)  # Ctrl is down
        say('Clip is still at it', clip.poll() is None and len(told()) == before)
        os.kill(clip.pid, signal.SIGKILL)
        clip.wait()
        time.sleep(0.5 if ON_WAYLAND else 5)  # on X11 the next Clip releases it
        keys().type('sb')
        found = target.text()
        say('no key stays down when Clip is killed', found in ('sb', text + 'sb'), repr(found))
    say('Clip runs again', wait(lambda: pids('clip'), 10))
    start_clip()


def locked():
    """8: locked right after Enter, before the keys."""
    call = lambda method: output('busctl', '--user', 'call', 'org.freedesktop.ScreenSaver', '/ScreenSaver', 'org.freedesktop.ScreenSaver', method)
    start_clip('log=1,paste-settle=700')
    with Editor() as target:
        offer_text()
        before = len(told())
        choose_in_small()
        call('Lock')
        say('locked', wait(lambda: call('GetActive') == 'b true', 5))
        time.sleep(3)
        seat = next((line.split()[0] for line in output('loginctl', 'list-sessions', '--no-legend').splitlines() if 'seat0' in line), '')
        subprocess.run(['sudo', 'loginctl', 'unlock-session', seat])
        wait(lambda: call('GetActive') == 'b false', 5)
        time.sleep(2)
        wait(target.is_active, 3)
        found = target.text()
        say('nothing was pasted, also not after unlocking', found == '' and 'arrived' not in [outcome for _, outcome in told()[before:]],
            f'{found!r}, {told()[before:]}')
    start_clip()


def password():
    """9: the dialog of polkit is no target."""
    offer_text()
    before = len(told())
    # From the desktop's own session: the dialog comes only there, not for a program of SSH.
    dialog = subprocess.Popen(['systemd-run', '--user', '--quiet', '--wait', '--collect', 'pkexec', 'true'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(3)
    picture('paste-password-before')
    asks = dialog.poll() is None
    say('the dialog for the password is there', asks, active_window())
    opened = asks and choose_in_small()
    time.sleep(1.5)
    picture('paste-password')
    say('password dialog: only copied', opened and dialog.poll() is None and len(told()) == before, f'opened {opened}, {told()[before:]}')
    keys().press('esc')
    wait(lambda: dialog.poll() is not None, 5)
    dialog.poll() is None and dialog.terminate()


def terminals():
    """12: terminals in which Ctrl+Shift+V does nothing with the Russian layout."""
    for name in ('ptyxis', 'kgx'):
        if not shutil.which(name):
            print(f'    {name} is not installed: not checked')
            continue
        with Terminal(name) as target:
            for language in ('us', 'ru'):
                layout(language)
                rounds(target, 5, f'{name}, {language}', limit=0)
            layout('us')
    readers()


def restarts(count='10'):
    """Left open by tray-and-source-programs: the tray icon after a restart of Plasma."""
    back = 0
    for _ in range(int(count)):
        subprocess.run(['systemctl', '--user', 'reset-failed', 'plasma-plasmashell.service'])  # systemd allows only a few starts
        subprocess.run(['systemctl', '--user', 'restart', 'plasma-plasmashell.service'], timeout=30)
        time.sleep(8)
        back += wait(lambda: sources.find_icon() is not None, 10)
    say('the tray icon comes back after a restart of Plasma', back == int(count), f'{back} of {count}')


STEPS = {'start': lambda: say('Clip runs', start_clip()), 'programs': programs, 'fcitx': fcitx, 'punto': punto, 'frozen': frozen, 'kinds': kinds, 'main': main,
         'plain': plain, 'killed': killed, 'locked': locked, 'password': password, 'terminals': terminals, 'restarts': restarts}

if __name__ == '__main__':
    WORK.mkdir(exist_ok=True)
    FOLDER.mkdir(parents=True, exist_ok=True)
    previews.screen_reader()
    for word in sys.argv[1:]:
        step, _, value = word.partition('=')
        print(f'== {step}', flush=True)
        begun = time.monotonic()
        try:
            STEPS[step](*([value] if value else []))
        except Stop as reason:
            say(f'STOP: {reason}; keep {LOG} and the pictures, and report', False)
            sys.exit(3)
        except Exception as error:  # the time in the machine is short: the next step can still tell something
            say(step, False, f'{type(error).__name__}: {error}')
        print(f'   {step} took {time.monotonic() - begun:.0f} s', flush=True)
    sys.exit(check.failures != 0)
