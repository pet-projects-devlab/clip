#!/usr/bin/python3
"""Runs in the desktop session of the machine under test; started by previews.sh, which says what the steps are.

Keys are pressed as a user does, because a window may only come to the front after real input. What the windows show and
which of them is active is read through the desktop's interface for screen readers (AT-SPI)."""
import contextlib
import os
import pathlib
import re
import shutil
import signal
import sqlite3
import subprocess
import sys
import time

import check
from check import WORK, end, keys, output, picture, say, wait

FILES = WORK / 'Мои файлы'
MARK = WORK / 'started'
ON_PLASMA = bool(output('pgrep', '-x', 'plasmashell'))
FILE_MANAGER = 'dolphin' if ON_PLASMA else 'nautilus'


# ---- what the windows show

atspi = None


def screen_reader():
    """Programs started after this one tell what they show."""
    global atspi
    if atspi:
        return atspi
    # On GNOME the second one starts Orca, which takes the Insert key for itself; then Ctrl+Shift+Insert does nothing.
    for name in ('IsEnabled',) if check.ON_GNOME else ('IsEnabled', 'ScreenReaderEnabled'):
        subprocess.run(['busctl', '--user', 'set-property', 'org.a11y.Bus', '/org/a11y/bus', 'org.a11y.Status', name, 'b', 'true'],
                       capture_output=True)
    import gi
    gi.require_version('Atspi', '2.0')
    from gi.repository import Atspi
    Atspi.set_timeout(1500, 3000)
    atspi = Atspi
    return atspi


def parts(item, depth=0):
    """The item and everything in it. What disappears meanwhile is left out."""
    yield item
    if depth < 25:
        try:
            count = min(item.get_child_count(), 300)
        except Exception:
            return
        for i in range(count):
            try:
                child = item.get_child_at_index(i)
            except Exception:
                continue
            if child:
                yield from parts(child, depth + 1)


def has(item, *states):
    try:
        found = item.get_state_set()
        return all(found.contains(getattr(atspi.StateType, state)) for state in states)
    except Exception:
        return False


def name_of(item):
    try:
        return item.get_name() or ''
    except Exception:
        return ''


def text_of(item):
    try:
        return atspi.Text.get_text(item, 0, -1) or ''
    except Exception:
        return ''


def programs():
    desktop = screen_reader().get_desktop(0)
    for i in range(desktop.get_child_count()):
        with contextlib.suppress(Exception):
            program = desktop.get_child_at_index(i)
            if program and name_of(program) != 'plasma-keyboard':  # always says that it is active
                yield program


def active_window():
    """(program, title) of the window that has the focus."""
    # GNOME draws the frames of X11 windows in a program of its own, whose windows count as active too, also for a while after.
    for program in sorted(programs(), key=lambda program: name_of(program) == 'mutter-x11-frames'):
        with contextlib.suppress(Exception):
            for i in range(program.get_child_count()):
                window = program.get_child_at_index(i)
                if window and has(window, 'ACTIVE'):
                    return name_of(program), name_of(window)
    return '', ''


class Sample:
    """The window of Clip with invented data and entries for the given files; the last of them is on top and selected."""

    def __init__(self, *files, options=()):
        self.before = set(pathlib.Path('/tmp').glob('clip-sample-*'))
        self.process = None
        with contextlib.suppress(OSError):
            added = [word for file in files for word in ('--add-file', str(file))]
            self.process = subprocess.Popen(['clip-sample', '--language', 'ru', *options, *added], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                            env={**os.environ, 'QT_LINUX_ACCESSIBILITY_ALWAYS_ON': '1'}, start_new_session=True)
        self.is_ready = bool(self.process) and wait(lambda: self.is_active() and self.shows('Копировать'), 20)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.process:
            self.process.terminate()
            self.process.wait()
        for folder in self.folders():  # it was not asked to end, so it could not clean up
            shutil.rmtree(folder)

    def folders(self):
        return set(pathlib.Path('/tmp').glob('clip-sample-*')) - self.before

    def is_active(self):
        return active_window()[0] == 'clip-sample'

    def is_main_active(self):
        return active_window() == ('clip-sample', 'Clip')

    def find(self, text, *states):
        # With Qt's theme for GTK there are two programs of this name, one for each of the toolkits.
        return next((item for program in programs() if name_of(program) == 'clip-sample' for item in parts(program)
                     if text in name_of(item) and has(item, 'SHOWING', *states)), None)

    def shows(self, text):
        return self.find(text) is not None

    def press(self, button):
        """Goes to the button with the Tab key and presses it."""
        for _ in range(25):
            if self.find(button, 'FOCUSED'):
                keys().press('space')
                return True
            keys().press('tab')
        return False

    def data_of_newest_picture(self):
        for folder in self.folders():
            with sqlite3.connect(f'file:{folder}/clip/history.db?mode=ro', uri=True) as history:
                return history.execute('SELECT data FROM payload JOIN entry_format ON payload_id = payload.id JOIN entry ON entry_id = entry.id'
                                       " WHERE CAST(entry_format.name AS TEXT) LIKE 'image/%' AND image_width = 1600").fetchone()[0]


# ---- files

def make_files():
    if FILES.exists():
        return
    FILES.mkdir(parents=True)
    (FILES / 'Папка с документами').mkdir()
    page = WORK / 'Договор поставки.html'
    page.write_text('<meta charset="utf-8"><h1>Договор поставки № 45</h1><p>Выдуманный текст</p>')
    for kind in ('docx:MS Word 2007 XML', 'pdf:writer_web_pdf_Export'):
        subprocess.run(['soffice', '--headless', '--convert-to', kind, '--outdir', str(FILES), str(page)], capture_output=True, timeout=180)
    if shutil.which('soffice'):  # the first start asks questions in a window of its own
        first = check.start('soffice', '--norestore', str(FILES / 'Договор поставки.docx'), seconds=15)
        keys().press('esc')
        time.sleep(1)
        end(first, 'soffice')
    for name, text in (('сборка.sh', f'#!/bin/sh\ntouch "{MARK}-script"\n'),
                       ('Программа.desktop', f'[Desktop Entry]\nType=Application\nName=Программа\nExec=touch "{MARK}-entry"\n')):
        (FILES / name).write_text(text)
        (FILES / name).chmod(0o755)
    shutil.copy(shutil.which('clip-sample') or '/usr/bin/true', FILES / 'probe-program')  # would open a window and stay
    (FILES / 'Отчёт за декабрь 2026.txt').write_text('Выдуманный отчёт\n')


def prepare():
    if shutil.which('dnf'):
        command = ['dnf', 'install', '-y', '-q', 'python3-gobject', 'at-spi2-core', 'fuse-sshfs', 'openssh-server', 'okular', 'libreoffice-writer', 'xdg-utils']
    else:
        subprocess.run(['sudo', 'apt-get', 'update', '-qq'], capture_output=True)
        command = ['env', 'DEBIAN_FRONTEND=noninteractive', 'apt-get', 'install', '-y', '-qq', '--no-install-recommends', 'python3-gi',
                   'gir1.2-atspi-2.0', 'at-spi2-core', 'sshfs', 'openssh-server', 'libreoffice-writer', 'libreoffice-gtk3', 'xdg-utils', 'nautilus',
                   'qt6-gtk-platformtheme']  # without it Qt shows a dialog of its own
    done = subprocess.run(['sudo', *command], capture_output=True, text=True)
    say('the other programs are installed', done.returncode == 0, done.stderr.strip()[-300:])
    shutil.rmtree(FILES, ignore_errors=True)
    make_files()
    names = sorted(file.name for file in FILES.iterdir() if not file.name.startswith('.'))
    say('the files are there', len(names) == 7, ', '.join(names))
    for command in (['xdg-open', '--version'], [FILE_MANAGER, '--version'], ['soffice', '--version'], ['sshfs', '--version']):
        print(f'    {command[0]}: {(output(*command) or "?").splitlines()[0]}')
    for kind in ('application/pdf', 'inode/directory', 'application/vnd.openxmlformats-officedocument.wordprocessingml.document'):
        print(f'    {kind}: {output("xdg-mime", "query", "default", kind)}')


# ---- the steps

def close_active(title):
    """Closes the window that has just come, if it is that one."""
    if title in active_window()[1]:
        keys().press('leftalt', 'f4')
        time.sleep(1.5)


def open_files():
    make_files()
    for name, title in (('Договор поставки.docx', 'Договор поставки'), ('Договор поставки.pdf', 'Договор поставки'),
                        ('Папка с документами', 'Папка с документами')):
        with Sample(FILES / name) as sample:
            pressed = sample.is_ready and sample.press('Открыть')
            begin = time.monotonic()
            came = pressed and wait(lambda: title in active_window()[1] and not sample.is_active(), 45)
            say(f'{name} opens and comes to the front', came, f'{active_window()}, {time.monotonic() - begin:.0f} s')
            picture('open-' + name.rsplit('.', 1)[-1].replace('Папка с документами', 'folder'))
            close_active(title)
        subprocess.run(['pkill', '-f', 'soffice.bin'])
    for name in ('сборка.sh', 'Программа.desktop', 'probe-program'):
        with Sample(FILES / name) as sample:
            pressed = sample.is_ready and sample.press('Открыть')
            told = pressed and wait(lambda: sample.shows('Clip не запускает программы'), 5)
            time.sleep(4)
            started = [str(mark) for mark in WORK.glob('started-*')] + output('pgrep', '-x', 'probe-program').split()
            say(f'{name} is not started, and the window says so', told and not started and sample.is_active(), started or active_window())
            picture('refused-' + name.rsplit('.', 1)[-1])
            subprocess.run(['pkill', '-x', 'probe-program'])


def held_files():
    """What the file manager puts on the clipboard for the selected files."""
    before = output('wl-paste', '-n', '-t', 'text/uri-list')
    keys().press('leftctrl', 'c')
    wait(lambda: output('wl-paste', '-n', '-t', 'text/uri-list') != before, 3)
    return output('wl-paste', '-n', '-t', 'text/uri-list').split()


def show():
    make_files()
    subprocess.run(['pkill', '-x', FILE_MANAGER])
    opened = None
    for case, name in (('no file manager open', 'Отчёт за декабрь 2026.txt'), ('file manager already open', 'Договор поставки.pdf')):
        if case != 'no file manager open':
            opened = check.start(FILE_MANAGER, str(pathlib.Path.home()), seconds=4)
        with Sample(FILES / name) as sample:
            pressed = sample.is_ready and sample.press('Показать в папке')
            in_front = pressed and wait(lambda: active_window()[0] not in ('', 'clip-sample'), 12)
            time.sleep(1.5)
            picture('show-' + case.replace(' ', '-'))
            print(f'    {case}: {"comes to the front" if in_front else "does not come to the front"} {active_window()}')
            if pressed and not in_front:  # it may only announce itself; then the user goes there
                keys().press('leftalt', 'tab')
                time.sleep(1)
            uri = (FILES / name).as_uri()
            held = held_files() if pressed and not sample.is_active() else []
            say(f'{case}: the file is selected', held == [uri], held)
            keys().press('leftalt', 'f4')
            time.sleep(1)
    if opened:
        end(opened, FILE_MANAGER)


def save():
    folder = pathlib.Path(output('xdg-user-dir', 'PICTURES') or pathlib.Path.home())
    if folder == pathlib.Path.home():  # its answer when no such folder is set
        folder /= 'Pictures'
    folder.mkdir(exist_ok=True)
    before = set(folder.iterdir())
    new = lambda: sorted(set(folder.iterdir()) - before)
    with Sample() as sample:
        ready = sample.is_ready
        if ready:
            sample.press('Картинки')  # the newest one is on top
            ready = wait(lambda: sample.shows('Сохранить как'), 5)
        original = sample.data_of_newest_picture() if ready else b''
        is_open = lambda: any(text_of(item).startswith('Картинка 20') for program in programs() for item in parts(program)
                              if has(item, 'EDITABLE', 'SHOWING'))
        opened = ready and sample.press('Сохранить как') and wait(is_open, 10)
        time.sleep(1)
        picture('save-dialog')
        say("the desktop's dialog opens and suggests a name", opened, active_window())
        keys().press('enter')
        saved = opened and wait(lambda: new() and sample.shows('Картинка сохранена'), 10)
        say('the picture is in the suggested folder, byte for byte', saved and len(new()) == 1 and new()[0].read_bytes() == original,
            ', '.join(file.name for file in new()) + f' in {folder}')
        picture('saved')

        if saved:
            new()[0].write_bytes(b'something older')
        opened = saved and wait(sample.is_active, 5) and sample.press('Сохранить как') and wait(is_open, 10)
        time.sleep(1)
        keys().press('enter')
        time.sleep(2)
        picture('save-replace')
        untouched = opened and new()[0].read_bytes() == b'something older'
        answered = untouched and answer(('Перезаписать', 'Заменить', 'Overwrite', 'Replace', 'Да', 'Yes'))
        say('nothing is replaced without a question', answered)
        say('it is replaced after the answer', answered and wait(lambda: new()[0].read_bytes() == original, 10) and len(new()) == 1)
    for file in new():
        file.unlink()
    save_elsewhere(is_open)
    say('and nothing is written instead', new() == [], new())


def save_elsewhere(is_open):
    """An address of a server, typed as the name. None answers there."""
    with Sample() as sample:
        opened = sample.is_ready and sample.press('Картинки') and sample.press('Сохранить как') and wait(is_open, 10)
        if opened:
            keys().press('leftctrl', 'a')
            for letter in 'ftp://localhost/elsewhere.png':
                keys().press(*{':': ('leftshift', 'semicolon'), '/': ('slash',), '.': ('dot',)}.get(letter, (letter,)))
            time.sleep(1)
            picture('save-elsewhere')
            keys().press('enter')
        told = opened and wait(lambda: sample.shows('Не удалось сохранить картинку'), 10)
        picture('save-elsewhere-told')
        say('a place on another computer is refused with a notice, if the dialog lets one choose it',
            opened and (told or not sample.is_main_active()),
            'refused by Clip' if told else 'not accepted by the dialog')


def answer(names):
    """Goes to the button with one of these names and presses it."""
    for _ in range(12):
        for program in programs():
            for item in parts(program):
                if name_of(item).replace('&', '').replace('_', '') in names and has(item, 'FOCUSED'):
                    keys().press('space')
                    return True
        keys().press('tab')
    return False


def network():
    source, mounted = WORK / 'server', WORK / 'network'
    source.mkdir(exist_ok=True)
    mounted.mkdir(exist_ok=True)
    (source / 'Смета.txt').write_text('Выдуманная смета\n')
    near = WORK / 'Рядом.txt'
    near.write_text('Выдуманный текст\n')
    # The server without the SSH connection in between, so nothing about logins has to be changed.
    # And without any cache, which would answer in its place.
    serve = WORK / 'serve.sh'
    serve.write_text('#!/bin/sh\nfor server in /usr/libexec/openssh/sftp-server /usr/lib/openssh/sftp-server; do [ ! -x $server ] || exec $server; done\n')
    serve.chmod(0o755)
    subprocess.run(['sshfs', f'127.0.0.1:{source}', str(mounted), '-o', f'ssh_command={serve},dir_cache=no,attr_timeout=0,entry_timeout=0'], capture_output=True, timeout=20)
    if not say('the folder is mounted', os.path.ismount(mounted), output('findmnt', '-n', '-o', 'FSTYPE', str(mounted))):
        return
    server = [int(pid) for pid in output('pgrep', '-u', str(os.getuid()), '-x', 'sftp-server').split()]
    try:
        with Sample(mounted / 'Смета.txt', near) as sample:
            say('the window opens with a file near by', sample.is_ready and wait(lambda: sample.shows('Файл на месте'), 5))
            for pid in server:
                os.kill(pid, signal.SIGSTOP)
            keys().press('down')
            begin = time.monotonic()
            slowest, told = 0, None
            while time.monotonic() - begin < 5:
                asked = time.monotonic()
                shown = sample.shows('Не удалось проверить')
                slowest = max(slowest, time.monotonic() - asked)
                told = told or (shown and time.monotonic() - begin)
            say('the state says after 2 s that the file could not be checked', bool(server) and told and 1.5 < told < 3.5, f'after {told or 0:.1f} s')
            say('the window answers all the time', bool(server) and slowest < 1, f'reading the whole window took at most {slowest * 1000:.0f} ms')
            picture('network-stopped')
            keys().press('up')
            say('another file is checked meanwhile', wait(lambda: sample.shows('Файл на месте'), 2))
            for pid in server:
                os.kill(pid, signal.SIGCONT)
            time.sleep(1)
            keys().press('down')
            say('the state is right when the drive answers again', wait(lambda: sample.shows('Смета.txt') and sample.shows('Файл на месте'), 5))
            picture('network-again')
    finally:
        for pid in server:
            os.kill(pid, signal.SIGCONT)
        subprocess.run(['fusermount3', '-u', str(mounted)], capture_output=True)


def scale_to(factor):
    """On a screen of 1920 x 1200: at 200 percent a smaller one has no room for the smallest window."""
    if ON_PLASMA:
        shown = output('sh', '-c', "kscreen-doctor -o | sed 's/\\x1b\\[[0-9;]*m//g'")
        screen = re.search(r'Output: \S+ (\S+)', shown)[1]
        mode = re.search(r'(\d+):1920x1200@', shown)[1]
        done = subprocess.run(['kscreen-doctor', f'output.{screen}.mode.{mode}', f'output.{screen}.scale.{factor}'], capture_output=True, text=True)
    else:
        shown = output('gdctl', 'show', '--modes')
        screen = re.search(r'Monitor (\S+)', shown)[1]
        mode = re.search(r'1920x1200@[\d.]+', shown)[0]
        done = subprocess.run(['gdctl', 'set', '--logical-monitor', '--primary', '--scale', str(factor), '--monitor', screen, '--mode', mode],
                              capture_output=True, text=True)
    time.sleep(3)
    return done.returncode == 0, f'{screen}, mode {mode} {done.stderr.strip()[-200:]}'


def scaling():
    make_files()
    try:
        for factor in (1.25, 2):
            good, note = scale_to(factor)
            say(f'the desktop is scaled to {factor * 100:.0f} percent', good, note)
            for theme in ('light', 'dark'):
                with Sample(FILES / 'Договор поставки.docx', options=('--theme', theme)) as sample:
                    keys().press(*(('leftmeta', 'pageup') if ON_PLASMA else ('leftmeta', 'up')))
                    ready = sample.is_ready and wait(lambda: sample.shows('Файл на месте'), 5)
                    time.sleep(2)
                    picture(f'scale-{factor}-{theme}-file')
                    ready = ready and sample.press('Картинки') and wait(lambda: sample.shows('Сохранить как'), 5)
                    time.sleep(2)
                    picture(f'scale-{factor}-{theme}-picture')
                    say(f'{factor * 100:.0f} percent, {theme}: pictures to look at', ready)
    finally:
        scale_to(1)


if __name__ == '__main__':
    step = sys.argv[1]
    print(f'== {step}', flush=True)
    run = {'prepare': prepare, 'open': open_files, 'show': show, 'save': save, 'network': network, 'scaling': scaling}[step]
    try:
        run()
    except Exception as error:
        say(f'the step {step} gets to its end', False, repr(error))
    sys.exit(check.failures != 0)
