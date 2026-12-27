#!/usr/bin/python3
"""Clip with its extension in a real GNOME session; started by "session.sh run gnome.py STEP".
The window and the notification are read through the desktop's
interface for screen readers (AT-SPI), keys are pressed as a user does."""
import collections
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
import previews
import sources
from check import WORK, Offer, keys, order, output, picture, pids, record, rows, say, size, wait
from previews import active_window

UUID = 'clip@devlab.by'
METADATA = pathlib.Path('/usr/share/gnome-shell/extensions') / UUID / 'metadata.json'
PASSWORD = 'hunterlive2'
# Russian or English: what the window says.
ON = ('Запись включена', 'Recording is on')
NEW_LOGIN = ('нужен новый вход', 'a new login is needed')
OFF = ('расширение выключено', 'the extension is off')
FAILS = ('Запись не работает', 'Recording does not work')
TOLD = ('Clip не записывает скопированное', 'Clip is not recording')
TURN_ON = ('Включить расширение', 'Turn on the extension')

sources.PROGRAMS.update({'gnome-text-editor': ('editor', ['org.gnome.TextEditor']),
                         'firefox': ('firefox', ['firefox_firefox', 'org.mozilla.firefox', 'firefox'])})


# ---- what is shown

def shown(program, words):
    """Whether something in the windows of this program has one of these texts, which its name for screen readers is."""
    for each in previews.programs():
        if previews.name_of(each) == program:
            for part in previews.parts(each):
                text = previews.name_of(part)
                if any(word in text for word in words) and previews.has(part, 'SHOWING'):
                    return part
    return None


def open_window():
    subprocess.run(['clip'], timeout=10, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    came = wait(lambda: active_window()[0] == 'clip', 2)
    if not came:  # GNOME brings only what the user has chosen to the front, and nobody has chosen this command
        sources.click_icon('MIDDLE')
        came = wait(lambda: active_window()[0] == 'clip', 3)
    time.sleep(0.5)
    return came


def close_window():
    if active_window()[0] == 'clip':
        keys().press('leftalt', 'f4')
        time.sleep(1)


def is_recording():
    return record(f'copy {time.time():.3f}')


def extension(method, *arguments):
    return output('gdbus', 'call', '--session', '--timeout', '5', '-d', 'org.gnome.Shell', '-o', '/org/gnome/Shell', '-m',
                  f'org.gnome.Shell.Extensions.{method}', *arguments)


def complaints(since):
    """What the Shell has written about the extension."""
    text = subprocess.run(['journalctl', '--user', '--since', since, '-o', 'cat', '_COMM=gnome-shell'], capture_output=True, text=True).stdout
    lines = text.splitlines()
    return [line for i, line in enumerate(lines) if 'JS ERROR' in line and any(UUID in near for near in lines[i:i + 9])] + \
           [line for line in lines if UUID in line and re.search('error|critical|warning', line, re.I)]


def told():
    """The notifications of Clip in the Shell, on the screen or in its list."""
    return shown('gnome-shell', TOLD)


# ---- set-up

def prepare():
    packages = ['python3-gi', 'python3-pil', 'gir1.2-atspi-2.0', 'at-spi2-core', 'gnome-text-editor', 'nautilus', 'keepassxc', 'libreoffice-writer',
                'libreoffice-gtk3']
    done = subprocess.run(['sudo', 'env', 'DEBIAN_FRONTEND=noninteractive', 'apt-get', 'install', '-y', '-qq', '--no-install-recommends', *packages],
                          capture_output=True, text=True)
    say('the other programs are installed', done.returncode == 0, done.stderr.strip()[-300:])
    if not shutil.which('firefox'):
        subprocess.run(['sudo', 'snap', 'install', 'firefox'], capture_output=True)
    policies = '{"policies": {"OverrideFirstRunPage": "", "OverridePostUpdatePage": "", "DontCheckDefaultBrowser": true, "SkipTermsOfUse": true}}'
    subprocess.run(['sudo', 'sh', '-c', f"mkdir -p /etc/firefox/policies && echo '{policies}' > /etc/firefox/policies/policies.json"])
    for key, value in (('org.gnome.desktop.session idle-delay', '0'), ('org.gnome.desktop.notifications show-in-lock-screen', 'false'),
                       ('org.gnome.desktop.lockdown disable-lock-screen', 'false'), ('org.gnome.desktop.screensaver lock-enabled', 'true')):
        subprocess.run(['gsettings', 'set', *key.split(), value])
    # Clip speaks Russian from the next start on, for the pictures.
    folder = check.HOME / '.config/environment.d'
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'clip-live.conf').write_text('LANGUAGE=ru\n')
    subprocess.run(['systemctl', '--user', 'set-environment', 'LANGUAGE=ru'])
    for command in (['gnome-shell', '--version'], ['firefox', '--version'], ['soffice', '--version'], ['keepassxc', '--version']):
        print('    ' + output(*command))


def new():
    """Right after the installation, still in the login from before."""
    os.environ['LANGUAGE'] = 'ru'
    say('GNOME does not know the extension yet', '{}' in extension('GetExtensionInfo', UUID), extension('GetExtensionInfo', UUID)[:80])
    previews.screen_reader()
    check.start_from_menu()
    open_window()
    say('the window asks for a new login', wait(lambda: shown('clip', NEW_LOGIN), 15))
    picture('notice-new')
    close_window()


def setup():
    """The first login with the files: the extension is off."""
    since = time.strftime('%Y-%m-%d %H:%M:%S')
    previews.screen_reader()
    print(f'    {extension("GetExtensionInfo", UUID)[:300]}')
    say('Clip runs, without a window', wait(lambda: pids('clip') and pids('clip-recorder'), 15) and active_window()[0] != 'clip')
    say('one notification comes', wait(told, 45))
    picture('notification')
    choose()
    say('the window names the reason', wait(lambda: shown('clip', OFF), 5))
    picture('notice-off')
    turn_on(since)


def choose():
    """A click on the notification, on the screen or in the list."""
    check.click(0.5, 0.1)
    came = wait(lambda: active_window()[0] == 'clip', 3)
    if not came:  # it has moved into the list
        keys().press('leftmeta', 'v')
        time.sleep(1.5)
        picture('notification-list')
        check.click(0.4, 0.13)
        keys().press('esc')  # the list stays open above the window
        came = wait(lambda: active_window()[0] == 'clip', 3)
        print('    chosen in the list')
    say('choosing it brings the window to the front', came, active_window())


def turn_on(since=None):
    since = since or time.strftime('%Y-%m-%d %H:%M:%S')
    previews.screen_reader()
    for _ in range(30):
        if (button := shown('clip', TURN_ON)) and previews.has(button, 'FOCUSED'):
            break
        keys().press('tab')
    begun = time.monotonic()
    keys().press('space')
    say('the button turns the extension on, without a new login', wait(lambda: shown('clip', ON), 5), f'{time.monotonic() - begun:.1f} s')
    picture('turned-on')
    close_window()
    say('a copy is recorded', is_recording())
    say('the Shell complains about nothing', not complaints(since), complaints(since))


# ---- copies in programs

def wayland():
    """As "recording" does it with an X11 program: wl-copy opens a small window for a moment, as GNOME demands."""
    def copy(data, *options):
        subprocess.run(['wl-copy', *options], input=data, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
    word = time.strftime('%H%M%S')
    for name, data, options, right in (
            ('text', f'договор {word}'.encode(), ['-t', 'text/plain;charset=utf-8'], lambda entry: entry['title'] == f'договор {word}'),
            ('picture', check.png(100 + int(time.time()) % 1000, 30), ['-t', 'image/png'], lambda entry: entry['height'] == 30),
            ('files', b'file:///etc/hostname\r\n', ['-t', 'text/uri-list'], lambda entry: entry['files'] == ['file:///etc/hostname'])):
        before = size()
        copy(data, *options)
        say(f'{name}, from Wayland', check.added(before) and right(check.newest()), check.newest().get('title'))
    before, now = size(), order()
    copy(f'hunter{word}'.encode(), '-t', 'x-kde-passwordManagerHint')
    time.sleep(1.5)
    say('marked content, from Wayland', size() == before and order() == now)
    before = size()
    copy((f'big {word}' + ' ' * 60_000_000).encode(), '-t', 'text/plain;charset=utf-8')
    begun = time.monotonic()
    say('60 MB, from Wayland', check.added(before, 1, 20) and check.newest()['size'] > 60_000_000, f'{time.monotonic() - begun:.1f} s')


def expect(name, ids, action, seconds=8.0, right=lambda entry: True):
    """Does what copies: one entry, of the right program. None stands for an unknown one."""
    before, count = order(), size()
    action()
    came = wait(lambda: order() != before, seconds)
    time.sleep(1.2)  # nothing more may follow
    entry = check.newest() if came else {}
    title, id, program = sources.newest() if came else ('no copy', 'no copy', '')
    say(f'{name}: one entry', came and size() - count <= 1 and right(entry), f'{title[:40]!r}, {entry.get("formats") or entry.get("files")}')
    say(f'{name}: its program', id in ids, f'{id} "{program}"')
    picture('copy-' + re.sub('[^a-z0-9]+', '-', name.lower()))


ctrl_c = lambda: keys().press('leftctrl', 'c')


def editor():
    file = WORK / 'editor.txt'
    file.write_text(f'editor, договор № {time.time():.0f}\n')
    program = check.start('gnome-text-editor', str(file), seconds=5)
    keys().press('leftctrl', 'a')
    expect('Text Editor', ['org.gnome.TextEditor'], ctrl_c, right=lambda entry: entry['title'].startswith('editor'))
    now, count = order(), size()
    check.end(program, 'gnome-text-editor')
    time.sleep(2)
    say('Text Editor: no second entry after it was closed', order() == now and size() == count)


def files():
    folder = WORK / 'files-of-gnome'
    shutil.rmtree(folder, ignore_errors=True)
    (folder / 'folder').mkdir(parents=True)
    (folder / 'report.txt').write_text('invented')
    uri = f'file://{folder}/'
    program = check.start('nautilus', '--new-window', '--select', uri + 'report.txt', seconds=5)
    ids = ['org.gnome.Nautilus']
    expect('Files, a file', ids, ctrl_c, right=lambda entry: entry['files'] == [uri + 'report.txt'])
    keys().press('leftctrl', 'a')
    expect('Files, a file and a folder, cut', ids, lambda: keys().press('leftctrl', 'x'),
           right=lambda entry: sorted(entry['files']) == [uri + 'folder', uri + 'report.txt'])
    check.end(program, 'nautilus')


def firefox():
    folder = check.HOME / 'clip-pages'  # the snap may not read hidden folders and /tmp
    folder.mkdir(exist_ok=True)
    (folder / 'page.html').write_text('<meta charset="utf-8"><title>page</title><p>firefox: цена <b>120</b>, <a href="https://example.org/a">условия</a></p>')
    (folder / 'picture.png').write_bytes(check.png(120, 80))
    ids = sources.PROGRAMS['firefox'][1]
    program = check.start('firefox', '--new-window', f'file://{folder}/page.html', seconds=18)
    keys().press('leftctrl', 'a')
    expect('Firefox, a text', ids, ctrl_c, right=lambda entry: 'text/html' in entry['formats'])
    keys().press('leftctrl', 'l')
    expect('Firefox, an address', ids, ctrl_c)
    check.end(program, 'firefox')
    program = check.start('firefox', '--new-window', f'file://{folder}/picture.png', seconds=10)
    keys().press('leftmeta', 'up')
    time.sleep(1)
    check.click(0.5, 0.55, right=True)
    expect('Firefox, a picture', ids, lambda: keys().press('y'), right=lambda entry: (entry['width'], entry['height']) == (120, 80))
    check.end(program, 'firefox')


def writer():
    file = check.office('writer', '<h1>Договор № 45</h1><p>Текст <b>договора</b></p>', 'odt')
    program = check.start('soffice', '--norestore', file, seconds=15)
    keys().press('esc')
    time.sleep(1)
    keys().press('leftctrl', 'a')
    expect('Writer', ['libreoffice-writer', 'libreoffice-startcenter'], ctrl_c, right=lambda entry: 'text/html' in entry['formats'])
    check.end(program, 'soffice')


def copy_password():
    """KeePassXC with an open throwaway database and its password on the clipboard."""
    base = WORK / 'test.kdbx'
    base.unlink(missing_ok=True)
    subprocess.run(['keepassxc-cli', 'db-create', '-p', str(base)], input='throwaway\nthrowaway\n', text=True, capture_output=True)
    subprocess.run(['keepassxc-cli', 'add', '-u', 'nobody', '-p', str(base), 'entry'], input=f'throwaway\n{PASSWORD}\n', text=True, capture_output=True)
    program = check.start('keepassxc', str(base), seconds=6)
    keys().type('throwaway')
    keys().press('enter')
    time.sleep(4)
    keys().press('tab')
    keys().press('down')
    ctrl_c()
    time.sleep(0.7)
    return program


def clipboard():
    return subprocess.run(['timeout', '3', 'wl-paste', '-n'], capture_output=True, text=True).stdout


def keepassxc():
    now, count = order(), size()
    program = copy_password()
    say('KeePassXC: the password is on the clipboard', clipboard() == PASSWORD)
    picture('keepassxc')
    time.sleep(13)  # it empties the clipboard after 10 s
    say('KeePassXC: nothing is recorded, also when it empties the clipboard', order() == now and size() == count)
    subprocess.run(['pkill', '-x', 'keepassxc'])
    time.sleep(2)
    program = copy_password()
    say('KeePassXC: the password is there again', clipboard() == PASSWORD)
    program.kill()
    time.sleep(3)
    say('KeePassXC: nothing is recorded when it is closed at once', order() == now and size() == count, f'GNOME still offers it: {clipboard() == PASSWORD}')
    say('KeePassXC: the password is in no file', not check.in_files(PASSWORD))
    say('and the next copy is recorded', is_recording())


def screenshot():
    program = check.start('gnome-text-editor', seconds=4)
    expect('Print key', [None], lambda: (keys().press('sysrq'), time.sleep(2), keys().press('enter')), right=lambda entry: entry['width'])
    check.end(program, 'gnome-text-editor')


def in_turn(count='24'):
    """Copies with changes between three programs: how many have no name, and does one have a wrong one?"""
    folder = check.HOME / 'clip-pages'
    folder.mkdir(exist_ok=True)
    (folder / 'text.html').write_text('<meta charset="utf-8"><title>page</title><textarea autofocus style="width:95vw;height:90vh">firefox </textarea>')
    (WORK / 'in-turn.txt').write_text('editor ')
    check.start('gnome-text-editor', str(WORK / 'in-turn.txt'), seconds=5)
    check.start('firefox', '--new-window', f'file://{folder}/text.html', seconds=15)
    check.start('soffice', '--norestore', check.office('in-turn', '<p>writer 0</p>', 'odt'), seconds=14)
    keys().press('esc')

    def switch(_):
        codes, device = keys().codes, keys().device
        device.write(codes.EV_KEY, codes.KEY_LEFTALT, 1)
        device.syn()
        for _ in range(random.randint(1, 2)):
            keys().press('tab')
        device.write(codes.EV_KEY, codes.KEY_LEFTALT, 0)
        device.syn()
        return 'Alt+Tab'
    sources.switch = switch
    results = sources.copies(int(count))
    verdicts = collections.Counter(verdict for verdict, _ in results)
    say('in turn: no wrong name', bool(results) and not verdicts['WRONG'], dict(verdicts))
    say('in turn: at least nine of ten have the right name', verdicts['right'] >= 0.9 * len(results) > 0, f'{verdicts["right"]} of {len(results)}')
    sources.quick()
    open_window()
    picture('list-with-programs')
    close_window()
    for name in ('gnome-text-editor', 'firefox', 'soffice'):
        subprocess.run(['pkill', '-KILL', '-u', str(os.getuid()), '-f', name], capture_output=True)
    time.sleep(2)


def programs(*names):
    every = {'editor': editor, 'files': files, 'firefox': firefox, 'writer': writer, 'keepassxc': keepassxc, 'screenshot': screenshot, 'in-turn': in_turn}
    for name in names or every:
        try:
            every[name]()
        except Exception as error:
            say(f'{name} gets to its end', False, repr(error))


# ---- the life of the session

def lock(seconds):
    subprocess.run(['loginctl', 'lock-session', check.session_number()])
    time.sleep(3)
    picture('locked')
    state = extension('GetExtensionInfo', UUID)
    say('while locked the Shell has stopped the extension', "'state': <2.0>" in state and "'enabled': <true>" in state,
        re.findall(r"'(?:state|enabled)': <[^>]*>", state))
    time.sleep(seconds)


def unlock():
    subprocess.run(['loginctl', 'unlock-session', check.session_number()])
    time.sleep(3)


def locked():
    since = time.strftime('%Y-%m-%d %H:%M:%S')
    previews.screen_reader()
    offer = Offer('wayland', '--text', f'before the lock {time.time():.0f}')
    time.sleep(1.5)
    now = order()
    lock(90)
    unlock()
    say('after the lock: the copy from before keeps its time', order() == now)
    say('after the lock: no notification', told() is None)
    open_window()
    say('after the lock: the window says that recording is on', wait(lambda: shown('clip', ON), 5) and not shown('clip', FAILS))
    close_window()
    say('after the lock: a copy is recorded', is_recording())
    offer.close()

    now, count = order(), size()
    program = copy_password()
    say('the password is on the clipboard', clipboard() == PASSWORD)
    lock(1)
    program.kill()
    time.sleep(4)
    unlock()
    time.sleep(2)
    say('a password whose program closed behind the lock screen is not recorded',
        order() == now and size() == count and not check.in_files(PASSWORD), f'GNOME still offers it: {clipboard() == PASSWORD}')
    say('and the next copy is recorded', is_recording())
    say('the Shell complains about nothing', not complaints(since), complaints(since))


def crash():
    check.crash('started at the login')
    old = pids('clip-recorder')
    for pid in old:
        os.kill(pid, signal.SIGKILL)
    begun = time.monotonic()
    back = wait(lambda: pids('clip-recorder') not in ([], old), 6)
    say('a killed recorder is started again and records', back and is_recording(), f'{time.monotonic() - begun:.1f} s')


def login():
    """After another login: nothing was left of the one before, and nothing is wrong."""
    count, old, _ = (WORK / 'before.txt').read_text().splitlines()
    say('nothing of Clip was left after the logout', (WORK / 'between.txt').read_text() == '', (WORK / 'between.txt').read_text().split())
    say('the login adds nothing', size() - int(count) in (0, 1), f'{size() - int(count)} new; one is of the step before')
    say('the pause has ended', wait(lambda: pids('clip') and pids('clip-recorder'), 15) and not (check.RUNTIME / 'paused').exists())
    say('a copy is recorded', is_recording())
    if shell := output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell'):
        since = output('ps', '-o', 'lstart=', '-p', shell)
        say('the Shell complains about nothing', not complaints(since), complaints(since))


def off():
    """For the next login: one more notification has to come."""
    extension('DisableExtension', UUID)


def told_again():
    previews.screen_reader()
    say('one new notification in the new login', wait(told, 45))
    picture('notification-second-login')
    choose()
    close_window()
    extension('EnableExtension', UUID)
    say('and a copy is recorded after turning on', wait(is_recording, 10))


def unsupported():
    """The extension does not name this version of GNOME."""
    text = METADATA.read_text()
    (WORK / 'metadata.json').write_text(text)
    subprocess.run(['sudo', 'tee', str(METADATA)], input=re.sub(r', *"50"', '', text), text=True, stdout=subprocess.DEVNULL)
    say('50 is taken out', '"50"' not in METADATA.read_text())


def version():
    previews.screen_reader()
    say('the notification comes', wait(told, 45))
    picture('notification-version')
    open_window()
    say('the window names GNOME 50', wait(lambda: shown('clip', ('GNOME 50 не поддерживается', 'GNOME 50 is not supported')), 5))
    keys().type('editor')  # the search has the keyboard
    time.sleep(1)
    picture('notice-version')
    close_window()
    subprocess.run(['sudo', 'cp', str(WORK / 'metadata.json'), str(METADATA)])
    say('50 is back', '"50"' in METADATA.read_text())


# ---- the window

def window():
    for name in ('dark', 'light'):
        subprocess.run(['gsettings', 'set', 'org.gnome.desktop.interface', 'color-scheme', {'light': 'default', 'dark': 'prefer-dark'}[name]])
        time.sleep(1.5)
        open_window()
        picture(f'window-{name}')
        close_window()  # the next time it begins with the newest entry
    now = time.strftime('%H%M%S')
    file = WORK / 'own-copy.txt'
    file.write_text(f'own copy {now}')
    program = check.start('gnome-text-editor', str(file), seconds=5)
    keys().press('leftctrl', 'a')
    ctrl_c()
    wait(lambda: sources.newest()[0].startswith('own copy'), 5)
    is_recording()
    count, now = size(), order()
    open_window()
    keys().press('down')
    keys().press('enter')  # copies the entry below the newest one
    time.sleep(1.5)
    say("a copy from Clip's window is on the clipboard and is not recorded", clipboard() == file.read_text() and size() == count and order() == now, clipboard()[:40])
    close_window()
    check.end(program, 'gnome-text-editor')
    check.trouble()


# ---- the Shell

def monitor():
    """Until it is ended: every 10 s the memory of GNOME Shell and how long it takes to answer."""
    file = WORK / 'shell.txt'
    while True:
        pid = output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell')
        if pid:
            begun = time.monotonic()
            answer = extension('GetExtensionInfo', UUID)
            ms = (time.monotonic() - begun) * 1000
            kb = re.search(r'VmRSS:\s*(\d+)', pathlib.Path(f'/proc/{pid}/status').read_text()) if pathlib.Path(f'/proc/{pid}').exists() else None
            with open(file, 'a') as log:
                log.write(f'{time.strftime("%H:%M:%S")} {pid} {int(kb[1]) // 1024 if kb else 0} {ms:.0f} {"ok" if answer else "none"}\n')
        time.sleep(10)


def memory():
    """The same work in a fresh login, to be compared with and without the extension."""
    pid = output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell')
    state = 'on' if "'state': <1.0>" in extension('GetExtensionInfo', UUID) else 'off'

    def note(what):
        text = pathlib.Path(f'/proc/{pid}/status').read_text()
        print(f'    extension {state}, {what}: ' + ', '.join(f'{name} {int(re.search(name + r":\s*(\d+)", text)[1]) // 1024} MB' for name in ('VmRSS', 'RssAnon')))
    note('at the start')
    offer = Offer('xcb', '--text', 'memory', '--html', 'x' * 20000, '--rapid', '200', '150')
    time.sleep(33)
    offer.close()
    note('after 200 texts')
    for i in range(10):
        offer = Offer('xcb', '--text', f'large {i}', '--size', '20')
        time.sleep(2)
        offer.close()
    note('after 10 times 20 MB')
    file = WORK / 'memory.txt'
    for i in range(8):
        file.write_text(f'memory {i}')
        program = check.start('gnome-text-editor', str(file), seconds=2.5)
        keys().press('leftctrl', 'a')
        ctrl_c()
        time.sleep(0.5)
        check.end(program, 'gnome-text-editor')
    note('after 8 windows')


def shell():
    """The result of the monitor, for each login."""
    logins = collections.OrderedDict()
    for line in (WORK / 'shell.txt').read_text().splitlines():
        at, pid, mb, ms, answer = line.split()
        logins.setdefault(pid, []).append((at, int(mb), int(ms), answer))
    for notes in logins.values():
        answered = [ms for _, _, ms, answer in notes if answer == 'ok']
        memory = [mb for _, mb, _, _ in notes]
        print(f'    {notes[0][0]} to {notes[-1][0]}: memory {memory[0]} MB, at the end {memory[-1]}, highest {max(memory)}; {len(answered)} of {len(notes)} answers,'
              f' longest {max(answered, default=0)} ms (with the start of gdbus)')
    say('no answer of the Shell took longer than 1 s', all(ms <= 1000 for each in logins.values() for _, _, ms, _ in each))
    say('its memory grew by at most 100 MB in a login', all(each[-1][1] - each[0][1] <= 100 for each in logins.values()))


STEPS = {'prepare': prepare, 'new': new, 'setup': setup, 'turn-on': turn_on, 'wayland': wayland, 'programs': programs, 'locked': locked, 'crash': crash, 'login': login, 'off': off,
         'told-again': told_again, 'unsupported': unsupported, 'version': version, 'window': window, 'memory': memory, 'monitor': monitor, 'shell': shell}
if __name__ == '__main__':
    step, arguments = sys.argv[1], sys.argv[2:]
    print(f'== gnome: {step} {" ".join(arguments)}', flush=True)
    begun = time.monotonic()
    try:
        STEPS[step](*arguments)
    except Exception as error:
        say(f'the step {step} gets to its end', False, repr(error))
    print(f'    {time.monotonic() - begun:.0f} s', flush=True)
    sys.exit(check.failures != 0)
