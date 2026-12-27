#!/usr/bin/python3
"""Source programs and the tray icon in a real Plasma or GNOME session; started by "session.sh run sources.py STEP".

The copied text itself tells which program it came from: each program shows a text that begins with its own name. What is
typed depends on the active window, which the desktop's interface for screen readers names (AT-SPI)."""
import collections
import os
import pathlib
import random
import re
import shutil
import signal
import sqlite3
import subprocess
import sys
import time

import check
import previews
from check import WORK, Offer, keys, order, output, picture, pids, rows, say, wait
from previews import ON_PLASMA, active_window

LOG = WORK / 'clip.log'
FLATPAK = 'org.gnome.TextEditor'
random.seed(45)  # each session does the same

# Name for screen readers -> how the text begins, ids that are right.
PROGRAMS = {
    'kate': ('kate', ['org.kde.kate']),
    'kwrite': ('kate', ['org.kde.kwrite']),
    'firefox': ('firefox', ['org.mozilla.firefox', 'firefox-esr', 'firefox']),
    'soffice': ('writer', ['libreoffice-writer']),
    'dolphin': ('dolphin', ['org.kde.dolphin']),
    'konsole': ('konsole', ['org.kde.konsole']),
}


def ids_for(title):
    """The programs that show this text. Kate and KWrite are the same editor and show the same."""
    return [id for word, ids in PROGRAMS.values() if title.lower().startswith(word) for id in ids]


# ---- the history and the recorder

def newest():
    """(title, id of the program, its name) of the entry on top."""
    found = rows('SELECT entry.title, program.app_id, program.name FROM entry LEFT JOIN program ON program.id = entry.program_id'
                 ' WHERE deletion IS NULL ORDER BY position DESC LIMIT 1')
    return found[0] if found else ('', None, None)


def said(offset=0):
    """What the recorder has said about sources: (program, rule, milliseconds)."""
    text = LOG.read_text(errors='replace') if LOG.exists() else ''
    return [(id, rule, float(ms)) for id, rule, ms in
            re.findall(r'source: (\S+) \((.*)\), KWin answered after ([\d.]+) ms', text)][offset:]


def start_clip(window=False):
    check.quit_clip()
    with open(LOG, 'a') as log:
        subprocess.Popen(['clip'], stdout=log, stderr=log, start_new_session=True,
                         env={**os.environ, 'CLIP_TEST_TIMES': 'sources=1', 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'})
    came = wait(lambda: active_window()[0] == 'clip' and pids('clip-recorder'), 10)
    if came and not window:
        keys().press('leftalt', 'f4')
        time.sleep(1)
    return came


# ---- the mouse

class Mouse:
    def __init__(self):
        from evdev import AbsInfo, UInput, ecodes
        self.codes = ecodes
        whole = AbsInfo(0, 0, 32767, 0, 0, 0)
        self.device = UInput({ecodes.EV_KEY: [ecodes.BTN_LEFT, ecodes.BTN_RIGHT, ecodes.BTN_MIDDLE],
                              ecodes.EV_ABS: [(ecodes.ABS_X, whole), (ecodes.ABS_Y, whole)]}, name='clip-live-mouse')
        time.sleep(1.5)

    def move(self, x, y):
        """To a place given as a part of the screen's width and height."""
        self.device.write(self.codes.EV_ABS, self.codes.ABS_X, int(x * 32767))
        self.device.write(self.codes.EV_ABS, self.codes.ABS_Y, int(y * 32767))
        self.device.syn()
        time.sleep(0.15)

    def click(self, x, y, button='LEFT', count=1):
        self.move(x, y)
        for _ in range(count):
            for value in (1, 0):
                self.device.write(self.codes.EV_KEY, getattr(self.codes, f'BTN_{button}'), value)
                self.device.syn()
                time.sleep(0.05)


mouse = None


def pointer():
    global mouse
    mouse = mouse or Mouse()
    return mouse


# ---- copies

def open_programs():
    """Five windows. The left and the right half stay free to be clicked, the others lie above."""
    folder = WORK / 'sources'
    shutil.rmtree(folder, ignore_errors=True)
    (folder / 'files').mkdir(parents=True)
    for i in range(1, 100):
        (folder / 'files' / f'dolphin-{i:02}.txt').write_text('invented')
    (folder / 'editor.txt').write_text('kate ')
    (folder / 'page.html').write_text('<meta charset="utf-8"><title>page</title><style>*{margin:0}textarea{width:99vw;height:98vh}</style>'
                                      '<textarea autofocus>firefox </textarea>')
    (folder / 'terminal.sh').write_text('n=0; while read -rsn1; do n=$((n+1)); clear; echo "konsole-$n"; done')
    (folder / 'writer.html').write_text('<p>writer 0</p>')
    subprocess.run(['soffice', '--headless', '--convert-to', 'odt', '--outdir', str(folder), str(folder / 'writer.html')], capture_output=True, timeout=120)
    editor = ['kate', '-b', '-n'] if shutil.which('kate') else ['kwrite']
    for command, seconds, chord in (([*editor, str(folder / 'editor.txt')], 5, ('leftmeta', 'left')),
                                    (['firefox', '--new-window', f'file://{folder}/page.html'], 12, ('leftmeta', 'right')),
                                    (['soffice', '--norestore', str(folder / 'writer.odt')], 14, None),
                                    (['dolphin', '--select', str(folder / 'files' / 'dolphin-01.txt')], 4, None),
                                    (['konsole', '--fullscreen', '-e', 'bash', str(folder / 'terminal.sh')], 4, None)):
        if not shutil.which(command[0]):
            continue
        check.start(*command, seconds=seconds)
        if command[0] == 'soffice':
            keys().press('esc')  # the welcome
        if chord:
            keys().press(*chord)
            time.sleep(1)
        print(f'    {command[0]} is shown to screen readers as {active_window()[0]!r}')


def close_programs():
    for name in ('kate', 'kwrite', 'firefox', 'soffice', 'dolphin', 'konsole'):
        subprocess.run(['pkill', '-KILL', '-u', str(os.getuid()), '-f', f'(^|/){name}'], capture_output=True)
    time.sleep(2)


def switch(number):
    way = ('Alt+Tab', 'click into the window', 'task bar')[number % 3]
    if way == 'Alt+Tab':
        keys().device.write(keys().codes.EV_KEY, keys().codes.KEY_LEFTALT, 1)
        keys().device.syn()
        for _ in range(random.randint(1, 4)):
            keys().press('tab')
        keys().device.write(keys().codes.EV_KEY, keys().codes.KEY_LEFTALT, 0)
        keys().device.syn()
    elif way == 'task bar':
        if number % 2:
            keys().press('leftmeta', str(random.randint(1, 5)))
        else:
            pointer().click(random.choice(TASKS), 0.97)
    else:
        pointer().click(random.choice((0.02, 0.98)), 0.5)
    return way


KONSOLE = (30 / 1280, 57 / 800)  # the first word, when it has the whole screen
TASKS = [(70 + 46 * i) / 1280 for i in range(5)]  # where the buttons are, once nothing is pinned


def select(program, number):
    """Marks a text that was never copied before."""
    if program == 'dolphin':
        keys().press('right')
    elif program == 'konsole':
        keys().press('x')
        time.sleep(0.2)
        pointer().click(*KONSOLE, count=2)
        time.sleep(0.2)
    else:
        keys().press('leftctrl', 'end')
        keys().type(f'{number} ')
        keys().press('leftshift', 'home')


def copy(program, by_menu):
    letter = {'soffice': 'y'}.get(program, 'c')
    if by_menu and program in ('kate', 'firefox', 'soffice'):
        keys().press('leftalt', 'e')
        time.sleep(0.4)
        keys().press(letter)
        return 'menu'
    keys().press(*(('leftctrl', 'leftshift', 'c') if program == 'konsole' else ('leftctrl', 'c')))
    return 'keyboard'


def copies(wanted=40, name='ordinary copies'):
    """Switch, wait, mark, copy; then compare the entry's program with the one its text comes from."""
    results, tries = [], 0
    while sum(gap >= 0.5 for _, gap in results) < wanted and tries < 2 * wanted:
        tries += 1
        way = switch(tries)
        switched = time.monotonic()
        time.sleep(random.uniform(0.3, 1.0))
        program = active_window()[0].lower().removesuffix('.bin')
        if program not in PROGRAMS:
            print(f'    {way}: {program!r} is active, nothing to copy')
            keys().press('esc')
            continue
        select(program, tries)
        before, heard = order(), len(said())
        gap = time.monotonic() - switched
        how = copy(program, tries % 4 == 0)
        came = wait(lambda: order() != before, 3)
        if not came and how == 'menu':
            keys().press('esc')
            keys().press('esc')
            select(program, tries)
            how = copy(program, False) + ' after the menu did nothing'
            came = wait(lambda: order() != before, 3)
        if not came:
            print(f'    {program}, {way}, {how}: no copy came')
            continue
        time.sleep(0.2)
        title, id, shown = newest()
        rules = said(heard)
        verdict = 'unknown' if id is None else 'right' if id in ids_for(title) else 'WRONG'
        results.append((verdict, gap))
        print(f'    {verdict:7} {title[:24]!r} -> {id} "{shown}", {way}, {how}, {gap:.1f} s after the switch, {rules[-1:]}')
    count = collections.Counter(verdict for verdict, _ in results)
    late = [verdict for verdict, gap in results if gap >= 0.5]
    waits = [ms for _, _, ms in said()]
    print(f'    {name}: {dict(count)} of {len(results)}; at least 0.5 s after the switch {late.count("right")} right of {len(late)};'
          f' longest wait for KWin so far {max(waits, default=0):.1f} ms; rules {dict(collections.Counter(rule for _, rule, _ in said()))}')
    return results


def quick(count=10):
    """Alt+Tab and at once Ctrl+C on what is still marked: only here the rules of doubt have to work."""
    wrong = came = 0
    heard = len(said())  # an unknown source leaves the old name at a text that comes again
    for i in range(count):
        before = order()
        keys().press('leftalt', 'tab')
        keys().press('leftctrl', 'c')
        if not wait(lambda: order() != before, 2):
            continue
        came += 1
        title, id, _ = newest()
        wrong += id is not None and id not in ids_for(title)
        time.sleep(0.5)
    unknown = sum(program == 'unknown' for program, _, _ in said(heard))
    say('copies at once after Alt+Tab have no wrong name', came > 0 and wrong == 0, f'{came} came, {wrong} wrong, {unknown} unknown')


def ordinary(count='40'):
    LOG.unlink(missing_ok=True)
    say('clip runs, and its recorder tells the sources', start_clip())
    open_programs()
    results = copies(int(count))
    picture('programs-open')
    late = [verdict for verdict, gap in results if gap >= 0.5]
    right = late.count('right')
    say('ordinary copies: enough were made', len(late) >= int(count), f'{len(late)} at least 0.5 s after the switch, {len(results)} in all')
    say('ordinary copies: no wrong name', bool(results) and all(verdict != 'WRONG' for verdict, _ in results))
    say('ordinary copies: at least nine of ten have the right name', bool(late) and right >= 0.9 * len(late), f'{right} of {len(late)}')
    quick()
    subprocess.run(['clip'], timeout=10)
    wait(lambda: active_window()[0] == 'clip')
    time.sleep(1.5)
    picture('list-with-programs')
    keys().press('leftalt', 'f4')


def busy(count='20'):
    """The same while the processors have other things to do."""
    others = [subprocess.Popen(['sh', '-c', 'while :; do :; done']) for _ in range(os.cpu_count() or 4)]
    try:
        heard = len(said())
        results = copies(int(count), 'copies on a busy machine')
        say('busy machine: no wrong name', bool(results) and all(verdict != 'WRONG' for verdict, _ in results),
            f'{sum(verdict == "unknown" for verdict, _ in results)} of {len(results)} unknown, longest wait '
            f'{max((ms for _, _, ms in said(heard)), default=0):.1f} ms')
    finally:
        for other in others:
            other.kill()
    close_programs()


# ---- other sources

def named(name, right, action, seconds=5.0):
    """Does something that copies, and compares the program of the entry; None stands for unknown."""
    before = order()
    action()
    came = wait(lambda: order() != before, seconds)
    time.sleep(0.3)
    title, id, shown = newest() if came else ('no copy', 'no copy', '')
    say(name, came and id in right, f'{title[:30]!r} -> {id} "{shown}", {said()[-1:]}')
    picture('source-' + re.sub('[^a-z0-9]+', '-', name.lower()))


def others():
    stamp = time.strftime('%H%M%S')
    if shutil.which('flatpak') and output('flatpak', 'info', FLATPAK):
        program = check.start('flatpak', 'run', FLATPAK, seconds=10)
        keys().type(f'flatpak {stamp}')
        keys().press('leftctrl', 'a')
        named('Flatpak program', [FLATPAK], lambda: keys().press('leftctrl', 'c'))
        subprocess.run(['flatpak', 'kill', FLATPAK])
        program.wait()
    else:
        print('    no Flatpak program is there')
    if shutil.which('yakuake'):
        check.start('yakuake', seconds=4)
        if 'yakuake' not in active_window()[0]:
            keys().press('f12')
            time.sleep(1.5)
        keys().type(f'printf yakuake-{stamp}')
        keys().press('enter')
        time.sleep(0.5)
        pointer().click(100 / 1280, 29 / 800, count=2)  # below the command
        named('Yakuake', ['org.kde.yakuake'], lambda: keys().press('leftctrl', 'leftshift', 'c'))
        subprocess.run(['pkill', '-x', 'yakuake'])
        time.sleep(1)
    if shutil.which('xterm'):
        program = subprocess.Popen(['xterm', '-fullscreen', '-fa', 'monospace', '-fs', '20', '-xrm', 'XTerm*selectToClipboard: true', '-e',
                                    'sh', '-c', f'echo xterm-{stamp}; sleep 60'])
        time.sleep(3)
        named('xterm, an X11 program', ['xterm', 'debian-xterm'], lambda: pointer().click(0.05, 0.025, count=2))
        program.kill()
        time.sleep(1)
    named('a program without a window, while nothing is open', [None],
          lambda: (keys().press('leftmeta', 'd'), time.sleep(1), Offer('wayland', '--text', f'desktop {stamp}')))
    named('KRunner', [None], lambda: (keys().press('leftalt', 'space'), time.sleep(1.5), keys().type(f'krunner {stamp}'),
                                      keys().press('leftctrl', 'a'), keys().press('leftctrl', 'c')))
    keys().press('esc')
    keys().press('esc')
    # Without a window KWin does not tell it from the active program.
    below = [id for ids in [PROGRAMS.get(active_window()[0].lower(), ('', []))[1]] for id in ids]
    named('Spectacle that copies without a window', [None, 'org.kde.spectacle', *below],
          # Without its notification Spectacle 6.3 is gone before anybody can read the picture.
          lambda: subprocess.Popen(['spectacle', '-b', '-c', '-f'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL), 10)

    file = WORK / 'older.txt'
    editor = 'kate' if shutil.which('kate') else 'kwrite'
    ids = PROGRAMS[editor][1]
    for word in ('older', 'newer'):
        file.write_text(f'{word} {stamp}')
        check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), str(file), seconds=5)
        keys().press('leftctrl', 'a')
        named(f'{word} entry for the popup', ids, lambda: keys().press('leftctrl', 'c'))
        subprocess.run(['pkill', '-x', editor])
        time.sleep(1.5)
    konsole = check.start('konsole', seconds=4) if shutil.which('konsole') else None
    named("an older entry chosen in Plasma's popup keeps its program", ids,
          lambda: (keys().press('leftmeta', 'v'), time.sleep(1.5), keys().press('down'), keys().press('enter')))
    say('and it was the older entry', newest()[0].startswith('older'), newest()[0])
    if konsole:
        subprocess.run(['pkill', '-x', 'konsole'])


def screenshots():
    """What a screenshot is called while Kate is active: with Spectacle's window and with a chosen area. Only noted."""
    editor = 'kate' if shutil.which('kate') else 'kwrite'
    check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), seconds=5)

    def drag():
        mouse, codes = pointer(), pointer().codes
        mouse.move(0.3, 0.3)
        for x, value in ((0.3, 1), (0.6, 0)):
            mouse.move(x, 0.3 if value else 0.6)
            mouse.device.write(codes.EV_KEY, codes.BTN_LEFT, value)
            mouse.device.syn()
            time.sleep(0.3)
    for name, options, before in (('its window', ['-f'], lambda: None), ('a chosen area', ['-r'], drag)):
        subprocess.run(['pkill', '-x', 'spectacle'])
        before_order, heard = order(), len(said())
        spectacle = subprocess.Popen(['spectacle', *options], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        time.sleep(5)
        before()
        time.sleep(0.5)
        print(f'    active before the copy: {active_window()[0]!r}')
        keys().press('leftctrl', 'c')
        came = wait(lambda: order() != before_order, 5)
        time.sleep(0.5)
        print(f'    Spectacle with {name}: {newest() if came else "no copy came"}, {said()[heard:]}')
        spectacle.kill()
        time.sleep(1)
    subprocess.run(['pkill', '-KILL', '-x', editor])


def present():
    """What was on the clipboard before Clip started is no new copy: no name, and no trouble with it."""
    for number in range(2):
        check.quit_clip()
        text = f'present {time.time():.0f}'
        offer = Offer('wayland' if ON_PLASMA else 'xcb', '--text', text)
        time.sleep(1)
        editor = 'kate' if shutil.which('kate') else 'kwrite'
        check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), seconds=4)  # is active meanwhile
        with open(LOG, 'a') as log:
            subprocess.Popen(['clip', '--background'], stdout=log, stderr=log, start_new_session=True,
                             env={**os.environ, 'CLIP_TEST_TIMES': 'sources=1', 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'})
        wait(lambda: newest()[0] == text, 8)
        time.sleep(2)
        title, id, _ = newest()
        subprocess.run(['clip'], timeout=10)
        time.sleep(2)
        notices = [name for program in previews.programs() if previews.name_of(program) == 'clip'
                   for name in map(previews.name_of, previews.parts(program)) if 'not recorded' in name.lower()]
        picture(f'present-{number}')
        say('content from before the start: no name, no trouble', title == text and id is None and not notices, f'{title!r} -> {id}, {notices}')
        offer.close()
        subprocess.run(['pkill', '-KILL', '-x', editor])


def start_center():
    """Its window goes on as that of Writer, without another one becoming active."""
    subprocess.run(['pkill', '-f', 'soffice.bin'])
    check.start('soffice', '--norestore', seconds=12)
    keys().press('esc')
    time.sleep(1)
    keys().press('leftctrl', 'n')  # a new text
    time.sleep(6)
    keys().type(f'writer {time.time():.0f}')
    keys().press('leftctrl', 'a')
    named('Writer in the window of the Start Center', PROGRAMS['soffice'][1], lambda: keys().press('leftctrl', 'c'))
    subprocess.run(['pkill', '-f', 'soffice.bin'])


def lock():
    """Is a copy behind the lock screen credited to the window before?"""
    stamp = time.strftime('%H%M%S')
    editor = 'kate' if shutil.which('kate') else 'kwrite'
    check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), seconds=5)
    number = os.environ.get('XDG_SESSION_ID', '')
    subprocess.run(['loginctl', 'lock-session', number])
    time.sleep(4)
    print(f'    locked: {output("loginctl", "show-session", number, "-p", "LockedHint")}')
    offer = None

    def behind():
        nonlocal offer
        offer = Offer('wayland', '--text', f'behind the lock {stamp}')
    named('a copy behind the lock screen names no lock screen', [None, *PROGRAMS[editor][1]], behind)
    subprocess.run(['loginctl', 'unlock-session', number])
    time.sleep(3)
    offer.close()
    print(f'    behind the lock screen: {newest()[1] or "unknown"}')
    subprocess.run(['pkill', '-x', editor])


def titles():
    """The title of a window is nowhere: not in the runtime folder, the history or the journal."""
    word = f'einmalig{time.time():.0f}'
    file = WORK / f'{word}.txt'
    file.write_text('text of the file\n')
    editor = 'kate' if shutil.which('kate') else 'kwrite'
    begin = time.strftime('%Y-%m-%d %H:%M:%S')
    check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), str(file), seconds=5)
    is_shown = word in active_window()[1]
    keys().press('leftctrl', 'a')
    before = order()
    keys().press('leftctrl', 'c')
    came = wait(lambda: order() != before)
    time.sleep(1)
    journal = subprocess.run(['journalctl', '--user', '--since', begin, '-o', 'cat', '-t', 'clip', '-t', 'clip-recorder', '-t', 'kwin_wayland'],
                             capture_output=True, text=True).stdout
    found = [str(path) for folder in (check.RUNTIME, check.DATA) for path in folder.rglob('*') if path.is_file() and word.encode() in path.read_bytes()]
    say('titles stay out', is_shown and came and not found and word not in journal and word not in LOG.read_text(), found or f'title seen: {is_shown}, copy came: {came}')
    subprocess.run(['pkill', '-x', editor])


# ---- the tray

GREEN, GREY = (0x0b, 0x6e, 0x5b), (0x5b, 0x64, 0x70)


def find_icon():
    """The middle of Clip's icon in the panel, as parts of the screen."""
    from PIL import Image
    pointer().move(0.5, 0.5)  # under the pointer it has another colour
    time.sleep(0.6)
    picture('tray-search')
    try:
        image = Image.open(WORK / 'tray-search.png').convert('RGB')
    except OSError:
        return None
    width, height = image.size
    strips = (range(height - 60, height),) if ON_PLASMA else (range(0, 40),)
    for colour in (GREEN, GREY):
        places = [(x, y) for strip in strips for y in strip for x in range(width // 2, width)
                  if all(abs(a - b) <= 6 for a, b in zip(image.getpixel((x, y)), colour))]
        if len(places) > 60:
            return (sum(x for x, _ in places) / len(places) / width, sum(y for _, y in places) / len(places) / height)
    return None


def click_icon(button='LEFT', count=1):
    place = find_icon()
    if place:
        pointer().click(*place, button, count)
        time.sleep(0.8)
    else:
        print('    the icon was not found, so nothing was clicked')
    return place is not None


def choose(downs):
    """An item of the icon's menu, reached with the keyboard: the state cannot be chosen."""
    if not click_icon('RIGHT'):
        return False
    if not ON_PLASMA:  # this menu does not take the keys of the check; the places are those of a screen of 1280 x 800
        pointer().click(945 / 1280, {1: 98, 2: 134, 3: 189}[downs] / 800)
        time.sleep(0.5)
        keys().press('esc')  # closes the menu if nothing could be chosen
        return True
    for _ in range(downs):
        keys().press('down')
    keys().press('enter')
    return True


def search_has_focus():
    return any(previews.has(item, 'FOCUSED', 'EDITABLE') for program in previews.programs() if previews.name_of(program) == 'clip'
               for item in previews.parts(program))


def forward(ways):
    """Every way from every state: afterwards Clip is on top and has the keyboard."""
    editor = 'kate' if shutil.which('kate') else 'gnome-text-editor'
    file = WORK / 'cover.txt'
    file.write_text('This window covers Clip.\n')
    check.start(*(['kate', '-b', '-n'] if editor == 'kate' else [editor]), str(file), seconds=5)
    keys().press(*(('leftmeta', 'pageup') if ON_PLASMA else ('leftmeta', 'up')))
    time.sleep(1)
    hidden = lambda: active_window()[0] not in ('clip', '')
    for state in ('closed', 'covered', 'minimised'):
        for way, action in ways:
            subprocess.run(['clip'], timeout=10)  # the open window of the last check
            if not wait(lambda: active_window()[0] == 'clip', 5):
                print(f'    a second start does not bring the window forward here: {active_window()}')
                keys().press('leftalt', 'tab')
                wait(lambda: active_window()[0] == 'clip', 3)
            keys().press(*{'closed': ('leftalt', 'f4'), 'covered': ('leftalt', 'tab'),
                           'minimised': ('leftmeta', 'pagedown') if ON_PLASMA else ('leftmeta', 'h')}[state])
            ready = wait(hidden, 4)
            time.sleep(0.7)
            pressed = ready and action()
            came = pressed and wait(lambda: active_window()[0] == 'clip', 4)
            focused = came and (state != 'closed' or wait(search_has_focus, 2))
            picture(f'forward-{state}-{way.replace(" ", "-")}')
            say(f'window comes forward: {way}, {state}', came and focused,
                f'{"ready" if ready else "not ready"}, {active_window()[0]!r} is active' + ('' if focused or not came else ', the search has no focus'))
    subprocess.run(['pkill', '-f', editor])


def tray():
    close_programs()
    start_clip()
    say('the icon is in the tray', wait(lambda: find_icon() is not None, 10), find_icon())
    ways = [('left click', click_icon), ('middle click', lambda: click_icon('MIDDLE')), ('menu', lambda: choose(1))]
    if not ON_PLASMA:  # a left click opens the menu there
        ways[0] = ('double click', lambda: click_icon(count=2))
    forward(ways)

    paused = check.RUNTIME / 'paused'
    for theme in ('light', 'dark') if ON_PLASMA else ('light',):
        if ON_PLASMA:
            subprocess.run(['plasma-apply-desktoptheme', f'breeze-{theme}'], capture_output=True)
            subprocess.run(['plasma-apply-colorscheme', {'light': 'BreezeLight', 'dark': 'BreezeDark'}[theme]], capture_output=True)
            time.sleep(3)
        place = find_icon() or (0.5, 0.5)
        pointer().move(*place)
        time.sleep(1.5)
        picture(f'tray-{theme}-recording')
        pointer().click(*place, 'RIGHT')
        time.sleep(1)
        picture(f'tray-{theme}-menu')
        keys().press('esc')
        if not ON_PLASMA:  # nothing is recorded there yet
            say('the menu cannot pause', choose(2) and not wait(paused.exists, 2))
            break
        say(f'{theme}: the menu pauses', choose(2) and wait(paused.exists, 2))
        pointer().move(*place)
        time.sleep(1.5)
        picture(f'tray-{theme}-paused')
        say(f'{theme}: the menu resumes', choose(2) and wait(lambda: not paused.exists(), 2))
        with sqlite3.connect(check.DATA / 'history.db', isolation_level=None) as other:
            other.execute('BEGIN IMMEDIATE')
            offer = Offer('wayland' if ON_PLASMA else 'xcb', '--text', f'locked {theme} {time.time():.0f}')
            time.sleep(4)
            pointer().move(*place)
            time.sleep(1.5)
            picture(f'tray-{theme}-trouble')
            other.execute('ROLLBACK')
        other.close()
        time.sleep(6)
        offer.close()
    say('the menu quits both programs', choose(3) and wait(lambda: not pids('clip') and not pids('clip-recorder'), 6))
    say('and the icon has gone', wait(lambda: find_icon() is None, 5))


def extension():
    """GNOME: the tray belongs to an extension that can be switched off."""
    name = next((line for line in output('gnome-extensions', 'list').splitlines() if 'appindicator' in line), '')
    start_clip()
    say('the icon is there', wait(lambda: find_icon() is not None, 10), name)
    subprocess.run(['gnome-extensions', 'disable', name])
    time.sleep(2)
    say('without the extension there is no icon', find_icon() is None)
    subprocess.run(['clip'], timeout=10)
    say('a second start shows the window', wait(lambda: active_window()[0] == 'clip', 5))
    picture('without-tray')
    keys().press('leftalt', 'f4')
    subprocess.run(['gnome-extensions', 'enable', name])
    say('the icon is back', wait(lambda: find_icon() is not None, 10))


# ---- KWin and Plasma

def kwin_call(path, method, *arguments):
    return output('gdbus', 'call', '--session', '-d', 'org.kde.KWin', '-o', path, '-m', method, *arguments)


def names_work(name):
    stamp = time.strftime('%H%M%S')
    file = WORK / 'kwin.txt'
    file.write_text(f'kate {stamp}')
    editor = 'kate' if shutil.which('kate') else 'kwrite'
    check.start(*([editor, '-b', '-n'] if editor == 'kate' else [editor]), str(file), seconds=5)
    keys().press('leftctrl', 'a')
    named(name, PROGRAMS[editor][1], lambda: keys().press('leftctrl', 'c'))
    subprocess.run(['pkill', '-x', editor])
    time.sleep(1)


def kwin():
    start_clip()
    names_work('names before anything happens')
    script = WORK / 'other.js'
    script.write_text('workspace.windowActivated.connect(function () {});\n')
    number = re.search(r'-?\d+', kwin_call('/Scripting', 'org.kde.kwin.Scripting.loadScript', str(script), 'clip-live-other') or '-1')[0]
    kwin_call(f'/Scripting/Script{number}', 'org.kde.kwin.Script.run')
    old = pids('clip-recorder')
    for pid in old:
        os.kill(pid, signal.SIGKILL)
    away = time.strftime('%Y-%m-%d %H:%M:%S')
    keys().press('leftmeta', 'd')
    say('a killed recorder is back', wait(lambda: pids('clip-recorder') not in ([], old), 6))
    time.sleep(2)
    names_work('names after the recorder was killed beside another script')
    say('the other script is still loaded', 'true' in kwin_call('/Scripting', 'org.kde.kwin.Scripting.isScriptLoaded', 'clip-live-other'))
    complaints = subprocess.run(['journalctl', '--user', '--since', away, '-o', 'cat', '-t', 'kwin_wayland'], capture_output=True, text=True).stdout
    print('    KWin in the journal meanwhile: ' + (complaints.strip()[-600:] or 'nothing'))

    subprocess.run(['systemctl', '--user', 'restart', 'plasma-plasmashell'], capture_output=True)
    begin = time.monotonic()
    back = wait(lambda: find_icon() is not None, 15)
    say('the icon is back after Plasma was started again', back and time.monotonic() - begin <= 10, f'{time.monotonic() - begin:.1f} s')

    print('    kwin_wayland --replace, only noted:')
    konsole = check.start('konsole', seconds=3)
    clips, recorders = pids('clip'), pids('clip-recorder')
    subprocess.Popen(['kwin_wayland', '--replace', '--xwayland'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(12)
    print(f'    konsole runs: {konsole.poll() is None}; clip {clips} -> {pids("clip")}; recorder {recorders} -> {pids("clip-recorder")}; '
          f'our script is loaded: {kwin_call("/Scripting", "org.kde.kwin.Scripting.isScriptLoaded", "clip-source")}')
    for number in ('first', 'second'):  # after the second one the first reading is over
        names_work(f'names after KWin was replaced, {number} copy')


# ---- before

def prepare():
    if shutil.which('dnf'):
        command = ['dnf', 'install', '-y', '-q', 'python3-gobject', 'python3-pillow', 'at-spi2-core', 'konsole', 'yakuake', 'xterm', 'flatpak', 'kf6-kwindowsystem']
    else:
        plasma = ['konsole', 'dolphin', 'xterm', 'libreoffice-writer', 'libreoffice-kf6', 'firefox-esr', 'kde-spectacle'] if ON_PLASMA else []
        command = ['env', 'DEBIAN_FRONTEND=noninteractive', 'apt-get', 'install', '-y', '-qq', '--no-install-recommends', 'python3-gi', 'python3-pil',
                   'gir1.2-atspi-2.0', 'at-spi2-core', 'libkf6windowsystem6', *plasma]
    done = subprocess.run(['sudo', *command], capture_output=True, text=True)
    say('the other programs are installed', done.returncode == 0, done.stderr.strip()[-300:])
    if shutil.which('dnf'):  # goes on beside the next steps
        subprocess.Popen(['sh', '-c', 'flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo &&'
                          f' flatpak install --user -y --noninteractive flathub {FLATPAK}'],
                         stdout=open(WORK / 'flatpak.txt', 'w'), stderr=subprocess.STDOUT, start_new_session=True)
    policies = '{"policies": {"OverrideFirstRunPage": "", "OverridePostUpdatePage": "", "DontCheckDefaultBrowser": true, "SkipTermsOfUse": true}}'
    subprocess.run(['sudo', 'sh', '-c', f"mkdir -p /etc/firefox/policies && echo '{policies}' > /etc/firefox/policies/policies.json"])
    if ON_PLASMA:
        subprocess.run(['kwriteconfig6', '--file', 'kscreenlockerrc', '--group', 'Daemon', '--key', 'Autolock', 'false'])
        script = ('panels().forEach(p => p.widgets().forEach(w => { if (w.type == "org.kde.plasma.icontasks") {'
                  ' w.currentConfigGroup = ["General"]; w.writeConfig("launchers", ""); w.reloadConfig(); } }))')
        subprocess.run(['gdbus', 'call', '--session', '-d', 'org.kde.plasmashell', '-o', '/PlasmaShell', '-m', 'org.kde.PlasmaShell.evaluateScript', script],
                       capture_output=True)
    time.sleep(1)
    picture('prepared')


STEPS = {'prepare': prepare, 'copies': ordinary, 'busy': busy, 'others': others, 'start-center': start_center, 'present': present, 'screenshots': screenshots, 'keepassxc': check.keepassxc, 'lock': lock, 'titles': titles,
         'tray': tray, 'extension': extension, 'kwin': kwin}
if __name__ == '__main__':
    step, arguments = sys.argv[1], sys.argv[2:]
    print(f'== sources: {step} {" ".join(arguments)}', flush=True)
    begun = time.monotonic()
    try:
        STEPS[step](*arguments)
    except Exception as error:
        say(f'the step {step} gets to its end', False, repr(error))
    print(f'    {time.monotonic() - begun:.0f} s')
    sys.exit(check.failures != 0)
