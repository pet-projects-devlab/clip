#!/usr/bin/python3
"""Runs in the desktop session of the machine under test; started by session.sh, which says what the steps are."""
import contextlib
import os
import pathlib
import pickle
import re
import shutil
import signal
import sqlite3
import struct
import subprocess
import sys
import time
import zlib

HOME = pathlib.Path.home()
WORK = HOME / 'clip-live'
DATA = pathlib.Path(os.environ.get('XDG_DATA_HOME', HOME / '.local/share')) / 'clip'
RUNTIME = pathlib.Path(os.environ['XDG_RUNTIME_DIR']) / 'clip'
failures = 0


def say(name, good, note=''):
    global failures
    failures += not good
    print(f'{"ok" if good else "FAILED"} {name}' + (f' ({note})' if note != '' else ''), flush=True)
    return good


def wait(condition, seconds=5.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.05)
    return bool(condition())


def output(*command):
    return subprocess.run(command, capture_output=True, text=True).stdout.strip()


def session_number():
    """Of the desktop: these checks themselves run in a session of SSH."""
    return output('loginctl', 'show-user', str(os.getuid()), '-p', 'Display', '--value')


# ---- the history

def rows(query, *values):
    file = DATA / 'history.db'
    if not file.exists():
        return []
    # In a process of its own: once Clip has been started again, SQLite can go on showing the history of before in this one.
    script = ('import pickle, sqlite3, sys; file, query, values = pickle.load(sys.stdin.buffer);'
              'pickle.dump(sqlite3.connect(f"file:{file}?mode=ro", uri=True, timeout=5).execute(query, values).fetchall(), sys.stdout.buffer)')
    done = subprocess.run([sys.executable, '-I', '-c', script], input=pickle.dumps((str(file), query, values)), capture_output=True)
    if done.returncode != 0:
        raise RuntimeError(done.stderr.decode()[-300:])
    return pickle.loads(done.stdout)


def titles(count=100):
    return [row[0] for row in rows('SELECT title FROM entry WHERE deletion IS NULL ORDER BY position DESC LIMIT ?', count)]


def size():
    return (rows('SELECT count(*) FROM entry WHERE deletion IS NULL') or [(0,)])[0][0]


def order():
    """Changes with every new entry and with every one that comes again."""
    return rows('SELECT id, position, last_copied_at FROM entry WHERE deletion IS NULL ORDER BY position DESC LIMIT 5')


def newest():
    found = rows('SELECT id, title, type, formatted, image_width, image_height, size FROM entry WHERE deletion IS NULL'
                 ' ORDER BY position DESC LIMIT 1')
    if not found:
        return {}
    entry = dict(zip(('id', 'title', 'type', 'formatted', 'width', 'height', 'size'), found[0]))
    entry['formats'] = [bytes(row[0]).decode() for row in
                        rows('SELECT name FROM entry_format WHERE entry_id = ? ORDER BY ordinal', entry['id'])]
    entry['files'] = [bytes(row[0]).decode() for row in rows('SELECT uri FROM entry_file WHERE entry_id = ? ORDER BY ordinal', entry['id'])]
    return entry


def in_files(text):
    return any(text.encode() in file.read_bytes() for file in DATA.glob('history*'))


def pids(name):
    return [int(pid) for pid in output('pgrep', '-u', str(os.getuid()), '-x', name).split()]


# ---- clip-offer

ON_GNOME = 'GNOME' in os.environ.get('XDG_CURRENT_DESKTOP', '')


class Offer:
    def __init__(self, platform, *options):
        if ON_GNOME:  # it lets only the active window of a Wayland program copy, and clip-offer has none
            platform = 'xcb'
        environment = dict(os.environ, QT_QPA_PLATFORM=platform)
        self.process = subprocess.Popen(['clip-offer', *options], env=environment, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        self.process.stdout.readline()  # "offered"

    def close(self):
        self.process.kill()
        return [line for line in self.process.communicate()[0].splitlines() if line != 'offered']


def added(before, count=1, seconds=5.0):
    """Whether exactly so many entries have come, also a little later."""
    wait(lambda: size() >= before + count, seconds)
    time.sleep(0.5)
    return size() == before + count


def png(width, height):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    lines = b''.join(b'\0' + b'\x30\x80\xc0' * width for _ in range(height))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(lines)) + chunk(b'IEND', b''))


def recording():
    folder = WORK / 'files'
    (folder / 'folder').mkdir(parents=True, exist_ok=True)
    (folder / 'a b.txt').write_text('contents that must stay out')
    stamp = time.strftime('%H%M%S')
    for platform, kind in (('wayland', 'Wayland'), ('xcb', 'X11')):
        if platform == 'wayland' and (ON_GNOME or not os.environ.get('WAYLAND_DISPLAY')):
            continue
        note = lambda name: f'{name}, from {kind}'
        word = f'{kind}{stamp}'

        before = size()
        offer = Offer(platform, '--text', f'text {word}')
        say(note('text'), added(before) and newest()['title'] == f'text {word}')
        # The desktop offers a text again when its program has closed. That is no copy.
        now = order()
        offer.close()
        time.sleep(2)
        say(note('nothing changes when the program closes'), len(now) > 0 and order() == now)
        again = subprocess.run(['wl-paste', '-n'], capture_output=True, text=True, timeout=5) if shutil.which('wl-paste') else None
        if again:
            print(f'    the clipboard holds then: {again.stdout[:40]!r}')

        before = size()
        offer = Offer(platform, '--text', f'formatted {word}', '--html', f'<b>formatted {word}</b>', '--rtf', '{\\rtf1 x}', '--png', '9x9')
        formats = newest().get('formats') if added(before) else None
        # GNOME Shell changes the order.
        say(note('formatted text without the picture beside it'), sorted(formats or []) == ['text/html', 'text/plain;charset=utf-8', 'text/rtf'], formats)
        offer.close()

        before = size()
        width = 100 + int(time.time()) % 1000  # another one in each run
        offer = Offer(platform, '--png', f'{width}x30')
        entry = newest() if added(before) else {}
        say(note('picture'), (entry.get('width'), entry.get('height')) == (width, 30))
        offer.close()

        before = size()
        uris = [f'file://{folder}/a%20b.txt', f'file://{folder}/folder', f'file://{folder}/gone-{word}']
        offer = Offer(platform, '--files', *uris)
        say(note('files'), added(before) and newest()['files'] == uris and not in_files('contents that must stay out'))
        offer.close()

        before = size()
        offer = Offer(platform, '--text', f'hunter{word}', '--mark', 'secret')
        time.sleep(1.5)
        asked = offer.close()
        # Plasma's own clipboard asks for the mark as well. KWin before 6.6 hides the mark of X11 programs from it, so it
        # asks for the text, once, also without Clip.
        version = [int(part) for part in re.findall(r'\d+', '' if ON_GNOME else output('kwin_wayland', '--version'))[:2]]
        of_desktop = 1 if platform == 'xcb' and version and version < [6, 6] else 0
        if ON_GNOME:
            of_desktop = 1  # GNOME Shell keeps one format of every content, also without Clip
        say(note('marked password'), bool(pids('clip-recorder')) and size() == before and 'x-kde-passwordManagerHint' in asked and
            len([name for name in asked if name != 'x-kde-passwordManagerHint']) <= of_desktop and not in_files(f'hunter{word}'), f'asked for {asked}')

        before = size()
        offer = Offer(platform, '--text', 'x', '--silent', 'text/plain;charset=utf-8')
        time.sleep(1)
        next_offer = Offer(platform, '--text', f'after the silent one {word}')
        say(note('program that does not answer, then a copy'), added(before, 1, 15) and titles(1) == [f'after the silent one {word}'])
        offer.close()
        next_offer.close()

        before = size()
        offer = Offer(platform, '--text', 'slow', '--drip')
        time.sleep(1)
        next_offer = Offer(platform, '--text', f'after the slow one {word}')
        came = wait(lambda: titles(1) == [f'after the slow one {word}'], 15)
        say(note('program that is very slow, then a copy'), came and size() <= before + 2, f'{size() - before} new')
        offer.close()
        next_offer.close()

        before = size()
        start = time.monotonic()
        offer = Offer(platform, '--text', f'big {word}', '--size', '60')
        came = added(before, 1, 20)
        say(note('60 MB'), came and newest()['size'] > 60_000_000, f'{time.monotonic() - start:.1f} s')
        offer.close()
        before = size()
        offer = Offer(platform, '--text', f'too big {word}', '--size', '65')
        time.sleep(8)
        say(note('65 MB is not recorded'), bool(pids('clip-recorder')) and size() == before)
        offer.close()

        before = size()
        offer = Offer(platform, '--text', f'quick {word}', '--rapid', '20', '200')
        came = added(before, 20, 15)
        say(note('20 copies, one every 200 ms'), came, f'{size() - before} recorded')
        offer.close()


# ---- real programs

class Keyboard:
    """One device for the whole run: the compositor needs a moment to pick up a new one."""

    def __init__(self):
        from evdev import UInput, ecodes
        self.codes = ecodes
        self.device = UInput({ecodes.EV_KEY: range(1, 249)}, name='clip-live-check')
        time.sleep(1.5)

    def press(self, *names):
        for value, order in ((1, names), (0, reversed(names))):
            for name in order:
                self.device.write(self.codes.EV_KEY, self.codes.ecodes['KEY_' + name.upper()], value)
                self.device.syn()
                time.sleep(0.03)
        time.sleep(0.1)

    def hold(self, name, seconds):
        for value in (1, 0):
            self.device.write(self.codes.EV_KEY, self.codes.ecodes['KEY_' + name.upper()], value)
            self.device.syn()
            time.sleep(seconds if value else 0.1)

    def type(self, text):
        for letter in text:
            self.press({' ': 'space', '-': 'minus'}.get(letter, letter))


def click(x, y, right=False):
    """At a place given as a part of the screen's width and height."""
    from evdev import AbsInfo, UInput, ecodes
    whole = AbsInfo(0, 0, 32767, 0, 0, 0)
    mouse = UInput({ecodes.EV_KEY: [ecodes.BTN_LEFT, ecodes.BTN_RIGHT], ecodes.EV_ABS: [(ecodes.ABS_X, whole), (ecodes.ABS_Y, whole)]},
                   name='clip-live-mouse')
    time.sleep(1.5)
    mouse.write(ecodes.EV_ABS, ecodes.ABS_X, int(x * 32767))
    mouse.write(ecodes.EV_ABS, ecodes.ABS_Y, int(y * 32767))
    mouse.syn()
    time.sleep(0.2)
    for value in (1, 0):
        mouse.write(ecodes.EV_KEY, ecodes.BTN_RIGHT if right else ecodes.BTN_LEFT, value)
        mouse.syn()
        time.sleep(0.1)
    time.sleep(1)
    mouse.close()


keyboard = None


def keys():
    global keyboard
    keyboard = keyboard or Keyboard()
    return keyboard


def picture(name):
    file = WORK / f'{name}.png'
    if output('pgrep', '-x', 'plasmashell'):
        subprocess.run(['spectacle', '-b', '-n', '-f', '-o', str(file)], capture_output=True, timeout=20)
    else:
        subprocess.run(['shot', str(file)], capture_output=True, timeout=20)  # the machine's own helper


def start(*command, seconds=6):
    process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(seconds)
    return process


def end(process, *names):
    process.terminate()
    for name in names:
        for pid in output('pgrep', '-u', str(os.getuid()), '-f', name).split():
            if int(pid) != os.getpid():  # its own arguments may have the name
                try:
                    os.kill(int(pid), signal.SIGTERM)
                except ProcessLookupError:
                    pass
    time.sleep(2)


def copied(name, *chord, count=1, seconds=10.0):
    """Presses the keys and says what the history has got."""
    before = size()
    begin = time.monotonic()
    keys().press(*(chord or ('leftctrl', 'c')))
    came = wait(lambda: size() > before, seconds)
    needed = time.monotonic() - begin
    time.sleep(1.5)  # nothing more may follow
    entry = newest() if came else {}
    say(name, size() == before + count, f'{size() - before} new, {needed:.1f} s, "{entry.get("title", "")[:40]}", '
        f'{entry.get("formats") or entry.get("files")}')
    picture(re.sub('[^a-z0-9]+', '-', name.lower()))
    return entry


def closed(name, process, *others):
    before = order()
    end(process, *others)
    say(f'{name}: nothing changes when it closes', order() == before)


def office(name, html, kind):
    source = WORK / f'{name}.html'
    source.write_text(html)
    subprocess.run(['soffice', '--headless', '--convert-to', kind, '--outdir', str(WORK), str(source)], capture_output=True, timeout=120)
    return str(WORK / f'{name}.{kind}')


def kate_on_x11():
    kate('xcb', 'Kate on X11')


def kate(platform='wayland', name='Kate'):
    os.environ['QT_QPA_PLATFORM'] = platform
    file = WORK / 'kate.py'
    file.write_text(f'def договор():\n    return {time.time():.0f}  # invented\n')
    program = 'kate' if shutil.which('kate') else 'kwrite'  # the same editor
    process = start(*(['kate', '-b', '-n'] if program == 'kate' else ['kwrite']), str(file))
    del os.environ['QT_QPA_PLATFORM']
    keys().press('leftctrl', 'a')
    copied(f'{name}: text')
    closed(name, process, program)


def dolphin():
    folder = WORK / 'dolphin'
    (folder / 'folder').mkdir(parents=True, exist_ok=True)
    (folder / 'report.txt').write_text('invented')
    process = start('dolphin', '--select', str(folder / 'report.txt'))
    entry = copied('Dolphin: file')
    say('Dolphin: its path', entry.get('files') == [f'file://{folder}/report.txt'])
    end(process, 'dolphin')
    process = start('dolphin', '--select', str(folder / 'folder'))
    entry = copied('Dolphin: folder')
    say('Dolphin: its path', entry.get('files') == [f'file://{folder}/folder'])
    keys().press('leftctrl', 'a')
    entry = copied('Dolphin: two files, cut', 'leftctrl', 'x')
    say('Dolphin: both paths', len(entry.get('files', [])) == 2)
    closed('Dolphin', process, 'dolphin')


def writer():
    file = office('writer', '<h1>Договор № 45</h1><p>Текст <b>договора</b></p><ul><li>один<li>два</ul>', 'odt')
    process = start('soffice', '--norestore', file, seconds=15)
    keys().press('esc')  # the welcome at the first start
    time.sleep(1)
    keys().press('leftctrl', 'a')
    copied('Writer: formatted text')
    end(process, 'soffice')
    long = ''.join(f'<h2>Глава {i}</h2>' + '<p>' + f'Выдуманный <b>текст</b> {i} ' * 90 + '</p>' for i in range(200))
    process = start('soffice', '--norestore', office('long', long, 'odt'), seconds=20)
    keys().press('leftctrl', 'a')
    copied('Writer: about 100 pages', seconds=30)
    closed('Writer', process, 'soffice')


def calc():
    table = '<table>' + ''.join(f'<tr><td>товар {i}</td><td>{i * 10}</td></tr>' for i in range(1, 6)) + '</table>'
    source = WORK / 'calc.html'
    source.write_text(table)
    subprocess.run(['soffice', '--headless', '--infilter=calc_HTML_WebQuery', '--convert-to', 'ods', '--outdir', str(WORK), str(source)],
                   capture_output=True, timeout=120)
    process = start('soffice', '--norestore', str(WORK / 'calc.ods'), seconds=15)
    keys().press('leftctrl', 'home')
    keys().press('leftctrl', 'leftshift', 'end')
    copied('Calc: cells')
    closed('Calc', process, 'soffice')


def firefox():
    page = WORK / 'page.html'
    page.write_text('<meta charset="utf-8"><title>Clip</title><h1>Прайс</h1><p>Цена <b>120</b> рублей, <a href="https://example.org/a">условия</a></p>')
    (WORK / 'picture.png').write_bytes(png(120, 80))
    process = start('firefox', '--new-window', f'file://{page}', seconds=15)
    keys().press('leftctrl', 'a')
    copied('Firefox: text')
    keys().press('leftctrl', 'l')
    copied('Firefox: address')
    end(process, 'firefox')
    process = start('firefox', '--new-window', f'file://{WORK}/picture.png', seconds=10)
    click(0.5, 0.525, right=True)  # the middle of the page
    entry = copied('Firefox: picture', 'y')
    say('Firefox: its size', (entry.get('width'), entry.get('height')) == (120, 80))
    closed('Firefox', process, 'firefox')


def keepassxc_on_x11():  # up to version 6.5 KWin does not pass the mark of X11 programs on
    keepassxc('xcb')


def keepassxc(platform='wayland'):
    name = f'KeePassXC on {platform}'
    base = WORK / 'test.kdbx'
    base.unlink(missing_ok=True)
    said = 'throwaway\nthrowaway\n'
    subprocess.run(['keepassxc-cli', 'db-create', '-p', str(base)], input=said, text=True, capture_output=True)
    subprocess.run(['keepassxc-cli', 'add', '-u', 'nobody', '-p', str(base), 'entry'], input='throwaway\nhunterlive2\n', text=True, capture_output=True)
    process = subprocess.Popen(['keepassxc', str(base)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               env={**os.environ, 'QT_QPA_PLATFORM': platform})
    time.sleep(6)
    keys().type('throwaway')  # version 2.7.10 crashes with --pw-stdin
    keys().press('enter')
    time.sleep(4)
    before = size()
    keys().press('tab')
    keys().press('down')
    keys().press('leftctrl', 'c')
    time.sleep(1)
    held = subprocess.run(['timeout', '3', 'wl-paste', '-n'], capture_output=True, text=True).stdout
    say(f'{name}: the password is on the clipboard', held == 'hunterlive2')
    picture(f'keepassxc-{platform}')
    time.sleep(2)
    say(f'{name}: password is not recorded', bool(pids('clip-recorder')) and size() == before and not in_files('hunterlive2'))
    time.sleep(12)  # KeePassXC empties the clipboard after 10 s
    say(f'{name}: nothing is added when it empties the clipboard', size() == before)
    closed(name, process, 'keepassxc')


def focus():
    first = start('kate', '-b', '-n', seconds=4)
    second = start('dolphin', seconds=4)
    before = order()
    for _ in range(10):
        keys().press('leftalt', 'tab')
        time.sleep(0.5)
    say('changing between windows adds nothing', order() == before)
    end(first, 'kate')
    end(second, 'dolphin')


PROGRAMS = {'kate': kate, 'kate-x11': kate_on_x11, 'dolphin': dolphin, 'writer': writer, 'calc': calc, 'firefox': firefox, 'keepassxc': keepassxc, 'keepassxc-x11': keepassxc_on_x11, 'focus': focus}

# ---- the life of the two programs


def record(word, seconds=8.0):
    before = size()
    offer = Offer('wayland' if os.environ.get('WAYLAND_DISPLAY') else 'xcb', '--text', word)
    came = added(before, 1, seconds) and titles(1) == [word]
    offer.close()
    return came


def life_login():
    commands = [output('ps', '-o', 'args=', '-p', str(pid)) for pid in pids('clip')]
    say('clip runs after the login, without a window', len(commands) == 1 and commands[0].endswith('--background'), commands)
    say('one recorder runs', len(pids('clip-recorder')) == 1)
    say('a copy is recorded', record(f'after the login {time.time():.0f}'))
    limits = [pathlib.Path(f'/proc/{pid}/limits').read_text() for pid in pids('clip') + pids('clip-recorder')]
    say('crash dumps are off', all(re.search('Max core file size +1 ', text) for text in limits) and len(limits) == 2)
    print('    unit of clip: ' + output('ps', '-o', 'unit=', '-p', str((pids('clip') or [0])[0])))


def crash(name):
    clips, recorders = pids('clip'), pids('clip-recorder')
    before = size()
    offer = None
    for pid in clips:
        os.kill(pid, signal.SIGKILL)
    if clips:
        offer = Offer('wayland' if os.environ.get('WAYLAND_DISPLAY') else 'xcb', '--text', f'gap {name} {time.time():.0f}', '--rapid', '3', '250')
    came = added(before, 3, 15)
    say(f'{name}: three copies while clip is away are kept', bool(clips) and came, f'{size() - before} recorded')
    say(f'{name}: clip is back, with the same recorder', len(pids('clip')) == 1 and pids('clip') != clips and pids('clip-recorder') == recorders != [])
    if offer:
        offer.close()


def quit_clip():
    for pid in pids('clip'):
        os.kill(pid, signal.SIGTERM)
    return wait(lambda: not pids('clip') and not pids('clip-recorder'), 6)


def start_from_menu():
    if output('pgrep', '-x', 'plasmashell'):
        start('kstart', '--application', 'org.clip.Clip', seconds=3)
    else:
        start('gtk-launch', 'org.clip.Clip', seconds=3)


def life_crash():
    crash('started at the login')
    say('both end when clip is asked to', quit_clip())
    start_from_menu()
    say('clip starts from the menu', len(pids('clip')) == 1 and len(pids('clip-recorder')) == 1)
    print('    unit of clip: ' + output('ps', '-o', 'unit=', '-p', str((pids('clip') or [0])[0])))
    crash('started from the menu')
    old = pids('clip-recorder')
    for pid in old:
        os.kill(pid, signal.SIGKILL)
    back = wait(lambda: pids('clip-recorder') not in ([], old), 5)
    say('a killed recorder is started again and records', back and record(f'after the kill {time.time():.0f}'))


def life_pause():
    paused = RUNTIME / 'paused'
    start('clip', seconds=3)
    keys().press('tab')  # from the search field to the button
    keys().press('space')
    say('the button pauses', wait(paused.exists, 2))
    picture('paused')
    before = size()
    def requests():
        offer = Offer('wayland', '--text', 'copied during the pause')
        time.sleep(1.5)
        return offer.close()
    paused_requests = requests()
    say('nothing is recorded during the pause', size() == before)
    for name in ('clip', 'clip-recorder'):
        for pid in pids(name):
            os.kill(pid, signal.SIGKILL)
    time.sleep(1)
    others = requests()  # Plasma's own clipboard reads too
    say('Clip asks for nothing during the pause', not pids('clip-recorder') and paused_requests == others, f'{paused_requests}, without Clip {others}')
    start_from_menu()
    again = requests()
    say('the pause outlasts both programs', bool(pids('clip-recorder')) and again == others and size() == before, again)
    # For after the login.
    (WORK / 'before.txt').write_text(f'{size()}\n{" ".join(map(str, pids("clip") + pids("clip-recorder")))}\n{session_number()}\n')


def life_after():
    count, old, number = (WORK / 'before.txt').read_text().splitlines()
    say('nothing of clip was left after the logout', (WORK / 'between.txt').read_text() == '', (WORK / 'between.txt').read_text().split())
    say('another session', session_number() != number, f'{number}, now {session_number()}')
    say('what the desktop puts on the clipboard at the login adds nothing', size() == int(count), f'{size() - int(count)} new: {titles(2)}')
    say('the pause has ended with the session', bool(pids('clip')) and not (RUNTIME / 'paused').exists())
    life_login()


# What the desktop puts back at a login. Clip has never seen it, as after a pause.

def login_before(*options):
    word = f'last session {time.time():.0f}'
    quit_clip()
    offer = Offer(*options, '--text', word) if options else Offer('wayland', '--text', word)
    time.sleep(1.5)
    offer.close()
    time.sleep(0.5)
    (WORK / 'word.txt').write_text(f'{word}\n{size()}')


def login_watch():
    """Runs outside the session: when the desktop and Clip start, and when something is on the clipboard."""
    old = {name: pids(name) for name in ('plasmashell', 'clip-recorder')}
    found, end = {}, time.time() + 28
    subprocess.run(['touch', str(WORK / 'watching')])
    while time.time() < end and len(found) < 4:
        for name in old:
            if name not in found and set(pids(name)) - set(old[name]):
                found[name] = time.time()
        for socket in RUNTIME.parent.glob('wayland-?') if 'plasmashell' in found and 'content' not in found else ():
            names = subprocess.run(['timeout', '1', 'wl-paste', '-l'], env={**os.environ, 'WAYLAND_DISPLAY': socket.name},
                                   stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout.split()
            if names:
                found['content'] = time.time()
                found['names'] = names
        time.sleep(0.03)
    start = found.get('plasmashell', 0)
    (WORK / 'watched.txt').write_text(', '.join(f'{name} +{at - start:.1f} s' if name != 'names' else str(at) for name, at in found.items()))


def login_after():
    word, before = (WORK / 'word.txt').read_text().splitlines()
    held = subprocess.run(['timeout', '3', 'wl-paste', '-n'], capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout
    print(f'    {(WORK / "watched.txt").read_text()}; put back: {held == word}')
    say('what the last session had on the clipboard is not recorded', bool(pids('clip-recorder')) and size() == int(before) and not in_files(word), titles(1))
    say('the next copy is recorded', record(f'after the login {time.time():.0f}'))


# ---- the window

def window():
    for name in ('light', 'dark'):
        scheme = {'light': 'BreezeLight', 'dark': 'BreezeDark'}[name]
        subprocess.run(['plasma-apply-colorscheme', scheme], capture_output=True)
        start('clip', seconds=3)
        picture(f'window-{name}')
    trouble()
    keys().press('leftalt', 'f4')
    time.sleep(1)
    say('clip goes on after its window is closed', len(pids('clip')) == 1)


def trouble():
    """The history is locked by another program while something is copied."""
    before = size()
    with sqlite3.connect(DATA / 'history.db', isolation_level=None) as other:
        other.execute('BEGIN IMMEDIATE')
        offer = Offer('wayland' if os.environ.get('WAYLAND_DISPLAY') else 'xcb', '--text', f'while the history is locked {time.time():.0f}')
        time.sleep(4)
        picture('window-trouble')
        say('nothing is saved while the history is locked', size() == before)
        other.execute('ROLLBACK')
    other.close()
    say('it is saved afterwards', added(before, 1, 10))
    offer.close()


STEPS = {'trouble': trouble, 'recording': recording, 'life-login': life_login, 'life-crash': life_crash, 'life-pause': life_pause, 'life-after': life_after,
         'window': window, 'login-before': login_before, 'login-watch': login_watch, 'login-after': login_after}
if __name__ == '__main__':
    step, names = sys.argv[1], sys.argv[2:]
    print(f'== {step} {" ".join(names)}', flush=True)
    if step == 'programs':
        for program in names or PROGRAMS:
            PROGRAMS[program]()
    else:
        STEPS[step](*names)
    sys.exit(failures != 0)
