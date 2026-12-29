#!/usr/bin/python3
"""The packages of Clip on a real Plasma desktop; started by "session.sh run packages.py STEP...".
"session.sh packages EARLIER NEW" comes first: it
brings the folders ~/packages/earlier (version 0.0.1) and ~/packages/new.

Clip runs here as the packages install it: started by the desktop, with the times of real life and without clip-offer.
A lost or doubled entry ends the run at once (exit 3)."""
import json
import os
import pathlib
import signal
import subprocess
import sys
import time

import check
import paste
import previews
import quick
import sources
from check import RUNTIME, WORK, keys, output, picture, pids, rows, say, titles, wait
from paste import Editor, Stop

FOLDERS = pathlib.Path.home() / 'packages'
NOTES = WORK / 'packages.json'
PROGRAMS = ('clip', 'clip-recorder')


# ---- the packages

def version_of(folder):
    return next((FOLDERS / folder).glob('clip*')).name[5:].split('-')[0]


def installed():
    try:
        return output('clip', '--version').split()[-1]
    except (OSError, IndexError):
        return ''


def install(folder, answers=None):
    """The script of the folder, as an ordinary user. With answers it asks, else it is told to go on."""
    command = ['sh', str(FOLDERS / folder / 'install.sh')] + ([] if answers else ['--yes'])
    result = subprocess.run(command, input=answers or '', capture_output=True, text=True, timeout=600)
    said = result.stdout + result.stderr
    with open(WORK / 'install.log', 'a') as log:
        log.write(f'== {command}: {result.returncode}\n{said}')
    good = result.returncode == 0 and installed() == version_of(folder)
    return say(f'install.sh of {version_of(folder)}', good, said.strip().splitlines()[-1:] if good else said[-600:]), said


def is_current():
    """Both programs run, and from the files that are installed now."""
    files = []
    for name in PROGRAMS:
        found = pids(name)
        if len(found) != 1:
            return False
        try:
            files.append(os.readlink(f'/proc/{found[0]}/exe'))
        except OSError:
            return False
    return files == [f'/usr/bin/{name}' for name in PROGRAMS]


def takes_over(before, seconds):
    """The new version comes in the same process."""
    begin = time.monotonic()
    came = wait(is_current, seconds)
    say(f'{installed()} has taken over', came and pids('clip') == before, f'{time.monotonic() - begin:.0f} s, {before} and {pids("clip")}')
    time.sleep(3)
    return came


# ---- the history

def content():
    """All entries by content; the file itself changes when it is closed."""
    return [list(row) for row in rows('SELECT id, title, last_copied_at FROM entry WHERE deletion IS NULL ORDER BY id')]


def all_there(before, name):
    now = content()
    if now[:len(before)] != before or len({row[1] for row in now}) != len(now):
        raise Stop(f'{name}: the entries are {now}, before {before}')
    say(f'{name}: all {len(before)} entries are there, none twice', True)


def copy(text):
    """By another program that has no window."""
    subprocess.run(['wl-copy', '--type', 'text/plain', text], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5)
    came = wait(lambda: titles(1) == [text], 5)
    time.sleep(1)
    return came and titles().count(text) == 1


def copied_in_kate(name):
    text = f'Из редактора {time.time():.0f}'
    with Editor() as target:
        target.file.write_text(text)
        time.sleep(1.5)  # it asks nothing, because the file has no changes of its own
        keys().press('f5')
        time.sleep(0.8)
        keys().press('leftctrl', 'a')
        keys().press('leftctrl', 'c')
        came = wait(lambda: titles(1) == [text], 5)
        title, _, program = sources.newest()
        say(f'{name}: a copy in Kate has its text and name', came and program in ('Kate', 'KWrite'), f'{title!r}, {program}')


def note(**values):
    known = json.loads(NOTES.read_text()) if NOTES.exists() else {}
    NOTES.write_text(json.dumps(known | values))
    return known | values


# ---- the steps

def first():
    say('nothing of Clip is there before', not pathlib.Path('/usr/bin/clip').exists() and not pids('clip'))
    install('earlier')
    entry = pathlib.Path('/usr/share/applications/org.clip.Clip.desktop')
    say('the menu has Clip with its icon', entry.exists() and 'Icon=org.clip.Clip' in entry.read_text()
        and pathlib.Path('/usr/share/icons/hicolor/scalable/apps/org.clip.Clip.svg').exists())
    say('Clip does not run yet', not pids('clip'))


def login():
    say('Clip runs after the login', wait(is_current, 10))
    say('without a window', quick.shown() == [], quick.shown())
    say('its icon is in the panel', sources.find_icon() is not None)
    time.sleep(5)  # the first 10 seconds after a login are left out
    copied_in_kate('after the login')


def use():
    say('clip --check says that it fits', output('clip', '--check').count('Wayland: fits') == 2, output('clip', '--check').splitlines()[-1:])
    with Editor() as target:
        text = f'Вставка {time.time():.0f}'
        copy(text)
        copy(f'davor {time.time():.0f}')
        wait(target.is_active, 3)
        chosen = paste.choose_in_small()
        time.sleep(1.5)
        say('Enter in the small window pastes into Kate', chosen and target.got(text), repr(target.text()))
    say('copied elsewhere afterwards', copy(f'danach {time.time():.0f}'))


def closed():
    """Updated without a window, during a pause."""
    before, process = content(), pids('clip')
    say('paused in the menu of the icon', sources.choose(2) and wait((RUNTIME / 'paused').exists, 3))
    install('new')
    takes_over(process, 120)
    all_there(before, 'after the update')
    say('no window has opened', quick.shown() == [], quick.shown())
    say('it is still paused', (RUNTIME / 'paused').exists() and not copy('während der Pause') and len(content()) == len(before))
    say('the icon is there', sources.find_icon() is not None)
    say('the pause can be ended', sources.choose(2) and wait(lambda: not (RUNTIME / 'paused').exists(), 3))
    say('the combination opens the small window', quick.opens(quick.QUICK))
    copied_in_kate('after the update')
    all_there(before, 'after the copy')


def opened():
    """Updated while the main window is open."""
    process = pids('clip')
    install('earlier')
    takes_over(process, 120)
    before, process, recorder = content(), pids('clip'), pids('clip-recorder')
    keys().press(*quick.HISTORY)
    say('the main window is open', wait(lambda: previews.active_window()[0] == 'clip', 4))
    keys().type('kate')
    time.sleep(1)
    install('new')
    labels = lambda: [text for window in quick.of_clip() for text in quick.shown_texts(window)]
    told = lambda: any('Новая версия запустится' in text or 'The new version starts' in text for text in labels())
    say('the window says that it was updated', wait(told, 120))
    picture('packages-updated')
    say('the earlier version goes on', not is_current() and pids('clip') == process)
    os.kill(recorder[0], signal.SIGKILL)
    say('its recorder comes back', wait(lambda: pids('clip-recorder') not in ([], recorder), 5))
    say('and records', copy(f'nach dem Ende {time.time():.0f}'))
    window = next(quick.of_clip(), None)
    found = previews.text_of(quick.field(window)) if window and quick.field(window) else None
    say('the search is still there', found == 'kate', repr(found))
    picture('packages-recorder-back')
    keys().press('leftalt', 'f4')
    takes_over(process, 60)
    all_there(before, 'after closing the window')
    say('it records', copy(f'neue Version {time.time():.0f}'))


def back():
    before, process = content(), pids('clip')
    good, said = install('earlier', 'yes\n' + 'y\n' * 5 if not os.environ.get('LANG', '').startswith('ru') else 'да\n' + 'y\n' * 5)
    say('it has asked and named both versions', good and version_of('new') in said and version_of('earlier') in said)
    takes_over(process, 120)
    all_there(before, 'after going back')
    say('it records', copy(f'zurück {time.time():.0f}'))


def remove():
    """By the README; whether both programs end by themselves is looked at after 10 minutes, by "removed"."""
    commands = {'/usr/bin/apt-get': ['sudo', 'apt-get', '-y', 'purge', 'clip'], '/usr/bin/dnf': ['sudo', 'dnf', '-y', 'remove', 'clip']}
    command = next(words for file, words in commands.items() if pathlib.Path(file).exists())
    settings = pathlib.Path.home() / '.config/clip/clip.conf'
    note(content=content(), settings=settings.read_text() if settings.exists() else None, removed=time.time())
    result = subprocess.run(command, capture_output=True, text=True, timeout=300, stdin=subprocess.DEVNULL)
    say('removed', result.returncode == 0 and not any(pathlib.Path(f'/usr/bin/{name}').exists() for name in PROGRAMS), result.stderr[-300:])
    say('Clip goes on for the present', len(pids('clip')) == 1 and copy(f'nach dem Entfernen {time.time():.0f}'))
    note(content=content())


def removed():
    known = note()
    end = known['removed'] + 12 * 60
    ended = wait(lambda: not pids('clip') and not pids('clip-recorder'), max(1, end - time.time()))
    say('both have ended by themselves', ended, f'{(time.time() - known["removed"]) / 60:.0f} minutes after the removal at the latest')
    after_removal('')


def after_removal(name='after the next login: ', since='-3min'):
    known = note()
    settings = pathlib.Path.home() / '.config/clip/clip.conf'
    say(f'{name}the settings are unchanged', (settings.read_text() if settings.exists() else None) == known['settings'])
    if content() != known['content']:
        raise Stop(f'{name}the entries are {content()}, before {known["content"]}')
    say(f'{name}all {len(known["content"])} entries are there', bool(known['content']))
    say(f'{name}nothing of Clip runs', not pids('clip') and not pids('clip-recorder'))
    if name:
        lines = [line for line in output('journalctl', '--user', '-b', '-o', 'cat', '--since', since).splitlines() if ('clip.Clip' in line or '/usr/bin/clip' in line)
                 and ': Consumed ' not in line]  # what the last session has used is no error
        say(f'{name}the desktop reports no error about it', not lines, lines[:3])


STEPS = {'install': first, 'login': login, 'use': use, 'update-closed': closed, 'update-open': opened, 'back': back, 'remove': remove, 'removed': removed,
         'after': after_removal}

if __name__ == '__main__':
    WORK.mkdir(exist_ok=True)
    paste.FOLDER.mkdir(parents=True, exist_ok=True)
    previews.screen_reader()
    for step in sys.argv[1:]:
        print(f'== {step}', flush=True)
        begun = time.monotonic()
        try:
            STEPS[step]()
        except Stop as reason:
            say(f'STOP: {reason}; keep the machine as it is, and report', False)
            sys.exit(3)
        except Exception as error:  # the time in the machine is short: the next step can still tell something
            say(step, False, f'{type(error).__name__}: {error}')
        print(f'   {step} took {time.monotonic() - begun:.0f} s', flush=True)
    sys.exit(check.failures != 0)
