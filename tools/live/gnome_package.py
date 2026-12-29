#!/usr/bin/python3
"""The package of Clip on a real GNOME desktop; started by "session.sh run gnome_package.py STEP...".
"session.sh packages EARLIER NEW" comes first: it brings the folders
~/packages/earlier (version 0.0.1) and ~/packages/new; ~/packages/handed (0.9.0, without the extension) is there if a third is named.

Clip runs here as the package installs it: started by the desktop, with the times of real life and without clip-offer.
A lost or doubled entry, or a paste in a wrong window, ends the run at once (exit 3)."""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

import check
import gnome
import gnome_quick
import packages
import paste
import previews
import quick
import sources
from check import HOME, WORK, keys, output, picture, pids, say, titles, wait
from gnome_quick import Editor, TARGETS
from paste import Stop
from previews import active_window

FOLDERS = packages.FOLDERS
INSTALLED = gnome.METADATA.parent
OWN = HOME / '.local/share/gnome-shell/extensions' / gnome.UUID
STEPS_LEFT = ('осталось два шага', 'Two steps are left')
NEXT_LOGIN = ('после следующего входа в систему', 'from the next login on')
UPDATED = ('Clip обновлён. Выйдите', 'Clip was updated. Log out')
OWN_COPY = ('отдельную копию расширения', 'a separate copy of Clip')
UNSUPPORTED = ('пока не поддерживает GNOME 50', 'does not support GNOME 50')


gnome.is_recording = lambda: packages.copy(f'copy {time.time():.3f}')  # there is no clip-offer here


def now():
    return time.strftime('%Y-%m-%d %H:%M:%S')


def shell():
    return output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell')  # the login screen has one too


def note(**values):
    return packages.note(**values)


def info():
    return gnome.extension('GetExtensionInfo', gnome.UUID)


def loaded():
    """The version of the extension that the Shell has loaded, and whether it is active."""
    text = info()
    found = re.search(r"'version-name': <'([^']*)'>", text)
    return found.group(1) if found else '', "'state': <1.0>" in text


def shows(words):
    return lambda: gnome.shown('clip', words)


def shell_is_quiet(name):
    """The Shell is the one of this login, and has complained about nothing since the step began."""
    say(f'{name}: the Shell goes on and complains about nothing', shell() == note()['shell'] and not gnome.complaints(note()['since']),
        gnome.complaints(note()['since']))


def begin():
    note(since=now(), shell=shell())


def install(folder, answers=None):
    good, said = packages.install(folder, answers)
    print('    ' + ' / '.join(said.strip().splitlines()[-2:]))
    return good, said


def copy(text):
    """By a window of another program, as GNOME demands."""
    if not packages.copy(text):
        raise Stop(f'the copy {text!r} is not once in the history: {titles(3)}')
    return True


def copied_in_editor(name):
    with Editor():
        text = f'editor {time.time():.0f}'
        keys().type(text)
        keys().press('leftctrl', 'a')
        keys().press('leftctrl', 'c')
        came = wait(lambda: titles(1) == [text], 5)
        title, id, program = sources.newest()
        say(f'{name}: a copy in Text Editor has its text and name', came and id == 'org.gnome.TextEditor', f'{title!r}, {id} "{program}"')
        time.sleep(1)
        if titles().count(text) != 1:
            raise Stop(f'{name}: the copy is {titles().count(text)} times in the history')


def paste_into(name, label):
    text = f'paste {time.time():.0f}'
    copy(text)
    copy(f'before {time.time():.0f}')
    with TARGETS[name]() as target:
        target.clean()
        chosen = paste.choose_in_small()
        time.sleep(1)
        if not wait(target.is_active, 3):
            raise Stop(f'{label}, {name}: after the paste {active_window()} is active')
        arrived = chosen and target.got(text)
        say(f'{label}: Ctrl+Alt+V and Enter paste into {name}', arrived, '' if arrived else repr(target.text()))
    copy(f'after {time.time():.0f}')  # Clip gives up the clipboard, else a new version waits


def told_in_window(name, words, file, seconds=20):
    gnome.open_window()
    good = say(name, wait(shows(words), seconds))
    picture(file)
    gnome.close_window()
    return good


# ---- the steps

def prepare():
    gnome.prepare()
    for folder in ('handed', 'earlier', 'new'):
        if (FOLDERS / folder).exists():
            print(f'    {folder}: {packages.version_of(folder)}')


def first():
    say('nothing of Clip is there before', not pathlib.Path('/usr/bin/clip').exists() and not pids('clip') and not INSTALLED.exists())
    begin()
    good, said = install('earlier', 'y\n' * 3)  # apt asks
    say('the script names the two steps and asks nothing itself', any(words in said for words in STEPS_LEFT) and '[yes/no]' not in said and '[да/нет]' not in said)
    entry = pathlib.Path('/usr/share/applications/org.clip.Clip.desktop')
    say('the menu has Clip with its icon', entry.exists() and pathlib.Path('/usr/share/icons/hicolor/scalable/apps/org.clip.Clip.svg').exists())
    say('GNOME does not know the extension yet', '{}' in info(), info()[:80])
    check.start_from_menu()
    told_in_window('the window asks for a new login', gnome.NEW_LOGIN, 'package-new')
    shell_is_quiet('installation')


def turn_on():
    begin()
    say('Clip runs after the login', wait(packages.is_current, 15) and active_window()[0] != 'clip')
    say('the Shell has the installed extension, switched off', loaded() == ('0.0.1', False) and str(INSTALLED) in info(), info()[:200])
    say('one notification comes', wait(gnome.told, 45))
    picture('package-notification')
    gnome.choose()
    say('the window names the reason', wait(shows(gnome.OFF), 5))
    for _ in range(30):
        if (button := gnome.shown('clip', gnome.TURN_ON)) and previews.has(button, 'FOCUSED'):
            break
        keys().press('tab')
    keys().press('space')
    say('the button turns it on, and the message names both hotkeys', wait(shows(gnome_quick.READY), 6) and loaded() == ('0.0.1', True))
    picture('package-turned-on')
    gnome.close_window()
    copied_in_editor('turned on')
    paste_into('text-editor', 'turned on')
    shell_is_quiet('turned on')


def update():
    """While Clip and GNOME run; the window of Clip is closed."""
    begin()
    before, process = packages.content(), pids('clip')
    good, said = install('new')
    say('the script speaks of the next login', any(words in said for words in NEXT_LOGIN) and not any(words in said for words in STEPS_LEFT))
    packages.takes_over(process, 180)
    packages.all_there(before, 'after the update')
    say('the loaded extension is still the earlier one', loaded() == ('0.0.1', True), loaded())
    copied_in_editor('updated')
    paste_into('text-editor', 'updated')
    gnome.open_window()
    say('the window has no trouble to tell', wait(shows(gnome.ON), 5) and not gnome.shown('clip', UPDATED + OWN_COPY))
    picture('package-updated')
    gnome.close_window()
    shell_is_quiet('update')


def after():
    begin()
    version = packages.version_of('new')
    say('Clip runs after the login', wait(packages.is_current, 15))
    say('the new extension is loaded and on, without a button', wait(lambda: loaded() == (version, True), 15), loaded())
    copied_in_editor('new version')
    for name in ('text-editor', 'firefox', 'ptyxis'):
        paste_into(name, 'new version')
    gnome.keepassxc()
    shell_is_quiet('new version')


def own_copy():
    """An own copy, of an extension that this Clip cannot record with."""
    say('there was none', not OWN.exists())
    OWN.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(INSTALLED, OWN)
    channel = OWN / 'channel.js'
    text = channel.read_text()
    channel.write_text(text.replace('INTERFACE_NUMBER = 1;', 'INTERFACE_NUMBER = 99;'))
    say('the copy has another number of the interface', channel.read_text() != text)


def files_of(folder):
    return {str(file.relative_to(folder)): file.read_bytes() for file in sorted(folder.rglob('*')) if file.is_file()}


def own_copy_told():
    begin()
    say('the Shell has loaded the copy', str(OWN) in info(), info()[:200])
    before = files_of(OWN)
    told_in_window('the window names the folder', ('~/.local/share/gnome-shell/extensions/' + gnome.UUID,), 'package-own-copy')
    say('the folder is unchanged', files_of(OWN) == before)
    shutil.rmtree(OWN)  # what the window asks for


def without_50(file):
    return re.sub(r', "50"|"50", ', '', file)


def version():
    """GNOME 50 is taken out of the installed list, and out of the list in the script of a third folder."""
    say('without the copy a text is recorded', copy(f'without the copy {time.time():.0f}'))
    subprocess.run(['sudo', 'tee', str(gnome.METADATA)], input=without_50(gnome.METADATA.read_text()), text=True, stdout=subprocess.DEVNULL, check=True)
    say('the list lacks GNOME 50', '"50"' not in gnome.METADATA.read_text())


def version_told():
    begin()
    note(content=packages.content())
    told_in_window('the window names GNOME 50', UNSUPPORTED, 'package-version')
    say('the history is there', packages.content() == note()['content'])
    lacking = FOLDERS / 'lacking'
    shutil.rmtree(lacking, ignore_errors=True)
    shutil.copytree(FOLDERS / 'earlier', lacking)
    script = lacking / 'install.sh'
    script.write_text(script.read_text().replace('48, 50, 51', '48, 51'))
    # First the question about the earlier version, then the one about GNOME.
    result = subprocess.run(['sh', str(script)], input='да\nнет\n', capture_output=True, text=True, timeout=60)
    said = result.stdout + result.stderr
    say('a script that lacks GNOME 50 asks, and installs nothing after a no', result.returncode != 0 and 'GNOME 50' in said
        and packages.installed() == packages.version_of('new'), said.strip()[-300:])
    file = next((FOLDERS / 'new').glob('clip*'))
    subprocess.run(['sudo', 'apt-get', '-y', '-qq', 'install', '--reinstall', str(file)], capture_output=True, stdin=subprocess.DEVNULL, timeout=300)
    begun = time.monotonic()
    say('the list has GNOME 50 again', '"50"' in gnome.METADATA.read_text())
    gnome.open_window()
    came = wait(shows(UPDATED), 15)
    took = time.monotonic() - begun
    say('within 15 seconds after the installation the window asks for a new login', came and took <= 15, f'{took:.0f} s')
    picture('package-version-installed')
    gnome.close_window()


def remove():
    begin()
    say('the extension is on again', wait(lambda: loaded()[1], 15), loaded())
    say('a text is recorded', copy(f'before the removal {time.time():.0f}'))
    packages.remove()
    say('no file of the extension is left', not INSTALLED.exists())
    with Editor() as target:
        say('the desktop goes on', target.is_active())
    shell_is_quiet('removal')


def gone():
    begin()
    say('the new Shell does not know the extension', '{}' in info(), info()[:80])
    say('its name is still among those that are on', gnome.UUID in output('gsettings', 'get', 'org.gnome.shell', 'enabled-extensions'))
    since = output('ps', '-o', 'lstart=', '-p', note()['shell'])
    start = time.strftime('%Y-%m-%d %H:%M:%S', time.strptime(since, '%a %b %d %H:%M:%S %Y')) if since else note()['since']
    packages.after_removal(since=start)
    say('and complains about nothing', not gnome.complaints(start), gnome.complaints(start))


def handed():
    """From 0.9.0, which has no extension, as somebody has it who was given it before."""
    begin()
    install('handed', 'да\n' + 'y\n' * 5)  # the script about GNOME, then apt
    check.start_from_menu()
    say('0.9.0 runs', wait(packages.is_current, 10))
    gnome.open_window()  # an open window would hold the new version back
    gnome.close_window()
    say('its window is closed', quick.shown() == [], quick.shown())
    say('GNOME does not know an extension', '{}' in info())
    process = pids('clip')
    good, said = install('new')
    say('the script names the two steps', any(words in said for words in STEPS_LEFT))
    packages.takes_over(process, 180)
    told_in_window('the window asks for a new login', gnome.NEW_LOGIN, 'package-from-0.9.0')
    shell_is_quiet('update from 0.9.0')
    # Back to nothing, for the step "install".
    subprocess.run(['sudo', 'apt-get', '-y', 'purge', 'clip'], capture_output=True, stdin=subprocess.DEVNULL, timeout=300)
    say('Clip has ended', check.quit_clip())
    shutil.rmtree(check.DATA, ignore_errors=True)
    shutil.rmtree(HOME / '.config/clip', ignore_errors=True)


def repaired():
    """A package with the same version and a higher revision, as an update of the one that runs; a new login follows."""
    begin()
    before, process = packages.content(), pids('clip')
    install('repaired')
    say('the higher revision is installed', output('dpkg-query', '-W', '-f', '${Version}', 'clip').split('-')[1].startswith('2'), output('dpkg-query', '-W', 'clip'))
    packages.takes_over(process, 180)
    packages.all_there(before, 'after the update')
    say('a copy is recorded', copy(f'repaired {time.time():.0f}'))
    shell_is_quiet('update to the repaired package')


def again(times=20):
    """The extension connects anew, by a new start of Clip and by its switch; each time a copy, the hotkey and a paste."""
    begin()
    say('the extension is on', wait(lambda: loaded()[1], 15), loaded())
    command = re.search('^Exec=(.*)$', pathlib.Path('/etc/xdg/autostart/org.clip.Clip.desktop').read_text(), re.M).group(1).split()

    def start_again():
        check.quit_clip()
        check.start(*command, seconds=0)
        return wait(packages.is_current, 10)

    def switch():
        gnome.extension('DisableExtension', gnome.UUID)
        off = wait(lambda: not loaded()[1], 5)
        time.sleep(0.5)
        gnome.extension('EnableExtension', gnome.UUID)
        return off and wait(lambda: loaded()[1], 5)

    with Editor() as target:
        for name, connect in (('Clip started again', start_again), ('extension switched off and on', switch)):
            good = {'connected': 0, 'copy': 0, 'hotkey': 0, 'paste': 0}
            for i in range(times):
                good['connected'] += connect()
                time.sleep(4)  # until all three have met
                text = f'again {time.time():.1f}'
                good['copy'] += packages.copy(text) and packages.copy(f'other {time.time():.1f}')
                if not wait(target.is_active, 3):
                    raise Stop(f'{name} {i + 1}: {active_window()} is active before the paste')
                target.clean()
                opened = paste.choose_in_small()
                good['hotkey'] += opened
                time.sleep(0.7)
                if not wait(target.is_active, 3):
                    raise Stop(f'{name} {i + 1}: after the paste {active_window()} is active')
                good['paste'] += opened and target.got(text)
                print(f'    {name} {i + 1}: {good}', flush=True)
            say(f'{name} {times} times: always a copy, the hotkey and a paste', all(count == times for count in good.values()), good)
    shell_is_quiet('new connections')


def journal():
    """Of the whole time since the machine was started, also from before the last login."""
    lines = subprocess.run(['sudo', 'journalctl', '-b', '-o', 'short-iso', '--no-pager'], capture_output=True, text=True).stdout.splitlines()
    signs = re.compile('No such method|double free|corruption|corrupted|invalid pointer|gnome-shell.*(segfault|dumped core|SIGSEGV|SIGABRT)|GNOME Shell crashed', re.I)
    found = [line for line in lines if signs.search(line)]
    say(f'nothing about lost methods, damaged memory or an end of the Shell in {len(lines)} lines', len(lines) > 100 and not found, '\n'.join(found[:12]))
    crashes = [file.name for file in pathlib.Path('/var/crash').glob('*.crash')]  # Ubuntu puts them there
    say('no program has crashed', not crashes, crashes)


STEPS = {'prepare': prepare, 'handed': handed, 'install': first, 'turn-on': turn_on, 'update': update, 'after': after, 'own-copy': own_copy,
         'own-copy-told': own_copy_told, 'version': version, 'version-told': version_told, 'repaired': repaired, 'again': again, 'journal': journal, 'remove': remove,
         'gone': gone}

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
