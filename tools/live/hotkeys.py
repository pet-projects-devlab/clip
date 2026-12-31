#!/usr/bin/python3
"""The page of the hotkeys in a real session; started by "session.sh run hotkeys.py STEP[=VALUE]...".

A combination is entered as a user does it: Tab to the field, Space, the keys. Whether it works is seen by the window that
opens and by the text of the program below, which may hold no letter of it."""
import contextlib
import os
import pathlib
import re
import signal
import subprocess
import sys
import threading
import time

import check
import gnome
import paste
import previews
import privacy
import quick
import sources
from check import ON_GNOME, RUNTIME, WORK, keys, output, picture, pids, say, wait
from previews import ON_PLASMA, active_window

if ON_GNOME:
    import gnome_quick
    Editor, set_layouts, layout = gnome_quick.Editor, gnome_quick.set_layouts, gnome_quick.layout
else:
    Editor, set_layouts, layout = paste.Editor, paste.set_layouts, paste.layout

SMALL, HISTORY, PLAIN, PAUSE = 'Быстрая вставка', 'Открыть всю историю', 'Вставить без оформления', 'Приостановить или возобновить запись'
PRESS, NOT_SET, BACK = 'Нажмите сочетание…', 'Не задано', 'Вернуть '
PAGE, GENERAL, APPEARANCE = 'Горячие клавиши', 'Общие', 'Внешний вид'
START, ICON = 'Запускать при входе', 'Показывать значок'
ENTRY = pathlib.Path(os.environ.get('XDG_CONFIG_HOME', check.HOME / '.config')) / 'autostart/org.clip.Clip.desktop'
OTHER = 'net.local.other-tool'
CHOSEN = ('leftmeta', 'b') if ON_GNOME else ('leftmeta', 'leftshift', 'j')
CHOSEN_TEXT = 'Win+B' if ON_GNOME else 'Win+Shift+J'
paused = RUNTIME / 'paused'


# ---- the page

def is_settings():
    return active_window()[0] == 'clip' and 'настройки' in active_window()[1]


def open_page(page=PAGE):
    if not is_settings():
        if ON_GNOME:  # it brings nothing forward that the user has not asked for
            gnome.open_window()
            keys().press('leftctrl', 'comma')
        else:
            subprocess.run(['clip', '--settings'], timeout=10)
    came = wait(is_settings, 5)
    if came and page:
        came = privacy.push(page)
        time.sleep(0.5)
    return came


def close_windows():
    for _ in range(3):
        if active_window()[0] != 'clip':
            break
        keys().press('leftalt', 'f4')
        time.sleep(0.8)


def shown():
    """Everything Clip says at the moment."""
    return [text for window in quick.of_clip() for part in previews.parts(window) if (text := previews.name_of(part)) and previews.has(part, 'SHOWING')]


def says(*words):
    return next((text for text in shown() if all(word in text for word in words)), '')


def field(function):
    """The field of a function; its button "back to" has the same beginning."""
    for window in quick.of_clip():
        for part in previews.parts(window):
            name = previews.name_of(part)
            if name.startswith(f'{function}: ') and not name.startswith(f'{function}: {BACK}') and previews.has(part, 'SHOWING'):
                return part
    return None


def value(function):
    found = field(function)
    return previews.name_of(found).partition(': ')[2] if found else None


def to_field(function):
    for _ in range(45):
        found = field(function)
        if found and previews.has(found, 'FOCUSED'):
            return True
        keys().press('tab')
        time.sleep(0.05)
    print(f'    the field of {function!r} was not reached with the Tab key')
    return False


def begin(function):
    if not to_field(function):
        return False
    keys().press('space')
    return wait(lambda: value(function) == PRESS, 3)


def enter(function, *chord):
    """What the field shows after the keys were pressed in it."""
    if not begin(function):
        return 'entering did not begin'
    keys().press(*chord)
    wait(lambda: value(function) != PRESS, 4)
    time.sleep(0.4)
    if value(function) == PRESS:  # refused; the reason stays
        keys().press('esc')
        time.sleep(0.3)
    return value(function)


def tell_next_login():
    """The Clip that the session starts by itself speaks Russian too, and tells what it shows."""
    file = check.HOME / '.config/environment.d/90-clip-live.conf'
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text('LANGUAGE=ru\nQT_LINUX_ACCESSIBILITY_ALWAYS_ON=1\n')
    subprocess.run(['systemctl', '--user', 'set-environment', *file.read_text().split()])


def to_default():
    open_page()
    if says(f'{BACK}стандартные'):
        privacy.push(f'{BACK}стандартные')
        time.sleep(0.5)


def start_clip():
    tell_next_login()
    set_layouts()
    layout('us')
    return paste.start_clip()


# ---- how it is used

def opens_small(chord):
    keys().press(*chord)
    came = wait(quick.is_open, 3)
    keys().press('esc')
    return came and wait(lambda: not quick.is_open(), 2)


def used(chord, names, times=10):
    """So often over each program; none of them gets a letter."""
    for make in names:
        with make() as target:
            good = 0
            for _ in range(times):
                good += opens_small(chord) and wait(target.is_active, 3)
            found = target.text()
            say(f'{target.name}: {"+".join(chord)} opens the small window {times} times', good == times, f'{good} of {times}')
            say(f'{target.name}: got no letter of it', found.strip() == '', repr(found[:40]))


def keys_step(times='10'):
    """1 to 4 on Plasma, 1 to 3 on GNOME."""
    say('Clip runs', start_clip())
    say('the page opens', open_page())
    picture('hotkeys-page')
    for name in ('us', 'ru'):
        to_default()
        layout(name)
        got = enter(SMALL, *CHOSEN)
        say(f'{CHOSEN_TEXT} entered with the layout {name}', got == CHOSEN_TEXT, got)
        if name == 'ru':
            picture('hotkeys-chosen')
        close_windows()
        used(CHOSEN, (Editor, paste.Firefox), int(times))
        say(f'the combination of before opens nothing, layout {name}', quick.opens_nothing(quick.QUICK))
    layout('us')
    (on_gnome if ON_GNOME else on_plasma)()


def on_plasma():
    open_page()
    say('entering begins', begin(SMALL))
    keys().press('leftmeta')
    time.sleep(1.5)
    say('Win alone while entering: the application menu stays closed', is_settings() and value(SMALL) == PRESS, active_window())
    picture('hotkeys-win-alone')
    keys().press('esc')

    profile = lambda: output('busctl', 'get-property', 'net.hadess.PowerProfiles', '/net/hadess/PowerProfiles', 'net.hadess.PowerProfiles', 'ActiveProfile')
    before = profile()
    print(f'    power profile: {before or "not there"}')
    for letter, name in (('e', 'Win+E'), ('b', 'Win+B'), ('v', 'Win+V')):
        got = enter(SMALL, 'leftmeta', letter)
        reason = says(name, 'занято')
        say(f"Plasma's {name} is refused, with who has it", got == CHOSEN_TEXT and '«' in reason, f'{got}; {reason}')
        time.sleep(1.5)
        picture(f'hotkeys-refused-{letter}')
        say(f"    and Plasma's own does nothing", is_settings() and not any(previews.name_of(each) == 'dolphin' for each in previews.programs())
            and profile() == before, active_window())
    pause_and_plain()


def pause_and_plain():
    open_page()
    say('a hotkey for pausing', (got := enter(PAUSE, 'leftmeta', 'leftshift', 'u')) == 'Win+Shift+U', got)
    say('a hotkey for pasting without formatting', (got := enter(PLAIN, 'leftmeta', 'leftshift', 'y')) == 'Win+Shift+Y', got)
    close_windows()
    with Editor():
        keys().press('leftmeta', 'leftshift', 'u')
        say('it pauses', wait(paused.exists, 3))
        time.sleep(0.5)
        picture('hotkeys-paused')
        keys().press('leftmeta', 'leftshift', 'u')
        say('and goes on', wait(lambda: not paused.exists(), 3))
    plain_again('5')


def plain_after_pause(times='6'):
    """With combinations that have just been entered, at once after recording goes on."""
    good = 0
    for turn in range(int(times)):
        to_default()
        entered = [enter(PAUSE, 'leftmeta', 'leftshift', 'u'), enter(PLAIN, 'leftmeta', 'leftshift', 'y')]
        close_windows()
        text = f'after a pause {turn} {time.time():.0f}'
        with Editor() as target:
            for is_paused in (True, False):
                keys().press('leftmeta', 'leftshift', 'u')
                wait(lambda: paused.exists() == is_paused, 3)
                time.sleep(0.5 * is_paused)
            paste.copy('--text', text, '--html', f'<b>{text}</b>')
            wait(target.is_active, 3)
            keys().press('leftmeta', 'leftshift', 'y')
            came = target.got(text)
            good += came
            if not came:
                picture(f'hotkeys-plain-after-pause-{turn}')
                print(f'    not pasted: {target.text()[:60]!r}; entered {entered}; Clip says {shown()}')
    say(f'it pastes {times} times after a pause', good == int(times), f'{good} of {times}')


def plain_again(option='5'):
    """Plasma puts the copy back when its program has closed; a user is not quicker than that."""
    times, _, settle = option.partition(':')
    settle = settle or '1'
    open_page()
    if value(PLAIN) != 'Win+Shift+Y':
        enter(PLAIN, 'leftmeta', 'leftshift', 'y')
    close_windows()
    good = 0
    heard = WORK / 'notifications.txt'
    listener = subprocess.Popen(['dbus-monitor', "interface='org.freedesktop.Notifications',member='Notify'"], stdout=open(heard, 'w'), stderr=subprocess.DEVNULL)
    notified = lambda: re.findall(r'string "([^"\n]*(?:вставить|читает|Нажмите|копи)[^"\n]*)"', heard.read_text())
    time.sleep(0.5)
    for turn in range(int(times)):
        text = f'without formatting {turn} {time.time():.0f}'
        with Editor() as target:
            paste.copy('--text', text, '--html', f'<b>{text}</b>')
            time.sleep(float(settle))
            wait(target.is_active, 3)
            keys().press('leftmeta', 'leftshift', 'y')
            came = target.got(text)
            good += came
            if not came:
                print(f'    not pasted in turn {turn}: {target.text()[:60]!r}; the last notification: {notified()[-1:]}')
    listener.terminate()
    say(f'it pastes {times} times', good == int(times), f'{good} of {times}')


def on_gnome():
    open_page()
    say('entering begins', begin(SMALL))
    keys().press('leftmeta', 'v')
    time.sleep(1.5)
    picture('hotkeys-gnome-own')
    print(f'    while entering, after Win+V: active {active_window()}, the field shows {value(SMALL)!r}')
    for _ in range(3):  # GNOME's list, then the field
        if value(SMALL) == CHOSEN_TEXT and is_settings():
            break
        keys().press('esc')
        time.sleep(0.8)
    say("GNOME's own Win+V: the combination of before stays", value(SMALL) == CHOSEN_TEXT, value(SMALL))
    open_page()
    say('entering begins again', begin(HISTORY))
    keys().press(*CHOSEN)
    time.sleep(1)
    say("while entering Clip's own hotkey opens nothing and is refused as Clip's", not quick.is_open() and is_settings() and bool(says(CHOSEN_TEXT, 'в Clip это')),
        says(CHOSEN_TEXT))
    picture('hotkeys-gnome-of-clip')
    keys().press('esc')
    say('entering begins once more', begin(HISTORY))
    keys().press('esc')
    close_windows()
    with Editor():
        say('after Esc both hotkeys work', opens_small(CHOSEN) and gnome_quick.opens(quick.HISTORY, gnome_quick.is_history))
        gnome_quick.close_history()


# ---- Plasma's own settings, another program

def settings():
    open_page()
    say('the page shows the chosen combination', value(SMALL) == CHOSEN_TEXT, value(SMALL))
    say('changed in Plasma: the page follows', quick.combination('quick-paste', quick.META + quick.SHIFT + ord('K')) is not None
        and wait(lambda: value(SMALL) == 'Win+Shift+K', 3), value(SMALL))
    quick.combination('history', 0)
    say('removed in Plasma: the page follows', wait(lambda: value(HISTORY) == NOT_SET, 3), value(HISTORY))
    picture('hotkeys-from-plasma')
    got = enter(SMALL, *CHOSEN)
    code = quick.combination('quick-paste')
    say('changed on the page: Plasma has it', got == CHOSEN_TEXT and str(quick.META + quick.SHIFT + ord('J')) in code, f'{got}; {code}')
    shared()
    to_default()
    say('all back to the default', value(HISTORY) == 'Ctrl+Alt+H' and value(SMALL) == 'Ctrl+Alt+V', f'{value(SMALL)}, {value(HISTORY)}')
    enter(SMALL, *CHOSEN)
    close_windows()


def shared():
    """5a: another program asks for the same one. The page must say what Plasma says."""
    code = quick.META + quick.SHIFT + ord('J')
    names = ('4', OTHER, 'other', 'Other tool', 'other')
    quick.plasma('doRegister', 'as', *names)
    quick.plasma('setShortcut', 'asaiu', *names, '1', str(code), '6')
    if str(code) not in quick.combination('other', component=OTHER):
        print('    Plasma did not give it to the other program; now as the settings do it')
        quick.plasma('setForeignShortcut', 'asai', *names, '1', str(code))
    holders = quick.plasma('getGlobalShortcutsByKey', 'i', str(code))
    print(f'    Plasma says: {holders}')
    close_windows()
    open_page()
    time.sleep(1)
    both = 'Other tool' in holders and 'org.clip.Clip' in holders
    say('both programs have the combination now', both, holders)
    say('the page says that both have it', bool(says('есть и у программы')), says('есть и у программы'))
    picture('hotkeys-shared')
    quick.plasma('unregister', 'ss', OTHER, 'other')


def layout_switch():
    """6: does Ctrl+Shift+B switch the layout too, when Ctrl+Shift does? A result, no condition."""
    call = lambda method: output('busctl', '--user', 'call', 'org.kde.keyboard', '/Layouts', 'org.kde.KeyboardLayouts', method)
    close_windows()
    quick.write('kxkbrc', 'Layout', 'ResetOldOptions', value='true')
    quick.write('kxkbrc', 'Layout', 'Options', value='grp:ctrl_shift_toggle')
    subprocess.run(['dbus-send', '--session', '--type=signal', '/Layouts', 'org.kde.keyboard.reloadConfig'])
    time.sleep(2)
    layout('us')
    with Editor():
        before = call('getLayout')
        keys().press('leftctrl', 'leftshift')
        time.sleep(0.5)
        say('Ctrl+Shift alone switches the layout', call('getLayout') != before, f'{before} -> {call("getLayout")}')
        quick.combination('quick-paste', quick.CTRL + quick.SHIFT + ord('B'))
        time.sleep(1)
        changes = opened = 0
        for _ in range(5):
            before = call('getLayout')
            opened += opens_small(('leftctrl', 'leftshift', 'b'))
            time.sleep(0.5)
            changes += call('getLayout') != before
        print(f'    RESULT: Ctrl+Shift+B opened the small window {opened} of 5 times, the layout changed {changes} of 5 times')
    quick.write('kxkbrc', 'Layout', 'Options', value='')
    subprocess.run(['dbus-send', '--session', '--type=signal', '/Layouts', 'org.kde.keyboard.reloadConfig'])
    time.sleep(1)
    layout('us')
    open_page()
    enter(SMALL, *CHOSEN)
    close_windows()


# ---- logins; between the steps: session.sh login

def switch(words, wanted):
    """Turns a switch of the page "Общие"."""
    open_page(GENERAL)
    state = lambda: next((previews.has(part, 'CHECKED') for window in quick.of_clip() for part in previews.parts(window)
                          if words in previews.name_of(part) and previews.has(part, 'FOCUSABLE')), None)
    if state() is None:
        print(f'    there is no switch {words!r}')
        return False
    if state() != wanted:
        privacy.push(words)
    return wait(lambda: state() == wanted, 3)


def after_login():
    """7: what was chosen works, and nothing is reported. Then no start at the next login."""
    previews.screen_reader()
    say('Clip runs after the login', wait(lambda: pids('clip') and pids('clip-recorder'), 15))
    with Editor():
        say(f'{CHOSEN_TEXT} opens the small window', opens_small(CHOSEN))
    open_page()
    say('the page shows it, without a reason', value(SMALL) == CHOSEN_TEXT and not says('не работает'), f'{value(SMALL)} {says("не работает")}')
    close_windows()
    gnome.open_window()
    say('what the main window says can be read', wait(lambda: says('Приостановить'), 5), shown()[:5])
    if ON_GNOME and gnome_quick.PRESSED.exists() | ('clip-live' in gnome_quick.setting('get', 'org.gnome.settings-daemon.plugins.media-keys', 'custom-keybindings')):
        say('the main window names the one that GNOME has now', bool(says('занято')), says('занято'))
    else:
        say('the main window reports no combination', not says('занято'), says('занято'))
    picture('hotkeys-after-login')
    close_windows()
    say('start with the session switched off', switch(START, False), ENTRY.read_text()[-120:] if ENTRY.exists() else 'no file')
    picture('hotkeys-no-start')
    close_windows()


def after_off():
    """8: nothing has started. On again; the next login shows it."""
    time.sleep(5)
    say('no Clip runs after the login', not pids('clip') and not pids('clip-recorder'))
    say('Clip starts by hand', start_clip())
    say('start with the session switched on', switch(START, True))
    close_windows()


def after_on():
    say('Clip runs again after the login', wait(lambda: pids('clip') and pids('clip-recorder'), 15))


# ---- the icon

def tray():
    start_clip()
    say('the icon is there', wait(lambda: sources.find_icon() is not None, 10))
    say('the icon is switched off', switch(ICON, False))
    ways = says('Без значка')
    picture('hotkeys-no-icon')
    print(f'    the page says: {ways}')
    close_windows()
    say('it has gone', wait(lambda: sources.find_icon() is None, 6))
    said = re.search(r'(Win|Ctrl)\+\S+', ways)
    with Editor():
        chord = [{'Win': 'leftmeta', 'Ctrl': 'leftctrl', 'Alt': 'leftalt', 'Shift': 'leftshift'}.get(key, key.lower()) for key in said[0].split('+')] if said else []
        keys().press(*chord) if chord else None
        say('the combination named there opens Clip', bool(chord) and wait(lambda: active_window()[0] == 'clip' or quick.is_open(), 4), chord)
        keys().press('esc')
        close_windows()
    check.start_from_menu()
    say('the application menu opens it', wait(lambda: active_window()[0] == 'clip', 5), active_window())
    close_windows()
    say('the icon is switched on', switch(ICON, True))
    close_windows()
    say('it is back', wait(lambda: sources.find_icon() is not None, 8))


# ---- GNOME

def users():
    """4: a shortcut of the user on the same combination, made while Clip has it."""
    base = 'org.gnome.settings-daemon.plugins.media-keys'
    gnome_quick.PRESSED.unlink(missing_ok=True)
    gnome_quick.setting('set', base, 'custom-keybindings', f"['{gnome_quick.SHORTCUT.partition(':')[2]}']")
    for key, text in (('name', 'invented'), ('command', f'touch {gnome_quick.PRESSED}'), ('binding', '<Super>b')):
        gnome_quick.setting('set', gnome_quick.SHORTCUT, key, text)
    time.sleep(2)
    users_now('now')


def users_now(when='after the login'):
    previews.screen_reader()
    gnome_quick.PRESSED.unlink(missing_ok=True)
    with Editor():
        keys().press(*CHOSEN)
        of_clip = wait(quick.is_open, 2)
        keys().press('esc')
        time.sleep(1)
        print(f'    RESULT {when}: Win+B is the one of {"Clip" if of_clip else "nobody" if not gnome_quick.PRESSED.exists() else "the user"}'
              f'{" and of both" if of_clip and gnome_quick.PRESSED.exists() else ""}')
        say('the sentence of the page is true', of_clip == (when == 'now') and gnome_quick.PRESSED.exists() == (when != 'now'))
    if when != 'now':
        open_page()
        say('the page says it', bool(says(CHOSEN_TEXT, 'не работает')), says(CHOSEN_TEXT))
        picture('hotkeys-users-own')
        close_windows()


def users_end():
    gnome_quick.setting('set', 'org.gnome.settings-daemon.plugins.media-keys', 'custom-keybindings', '[]')


def locked():
    """5: while entering, then with only the page open."""
    gnome_quick.setting('set', 'org.gnome.desktop.lockdown', 'disable-lock-screen', 'false')
    for number, entering in enumerate((True, False), 1):
        open_page()
        if entering:
            say('entering begins', begin(HISTORY))
        subprocess.run(['loginctl', 'lock-session', check.session_number()])
        time.sleep(4)
        picture(f'hotkeys-locked-{number}')
        keys().press(*CHOSEN)
        time.sleep(1)
        say('locked: nothing of Clip has the keyboard', active_window()[0] != 'clip' and not quick.is_open(), active_window())
        picture(f'hotkeys-locked-{number}-pressed')
        gnome.unlock()
        time.sleep(1)
        say('afterwards nothing is being entered', value(HISTORY) == 'Ctrl+Alt+H', value(HISTORY))
        close_windows()
        with Editor():
            say('both hotkeys work again', opens_small(CHOSEN) and gnome_quick.opens(quick.HISTORY, gnome_quick.is_history))
            gnome_quick.close_history()


def stops(option='20'):
    """The screen is locked, and the extension switched off, around a choice, while its keys go out. Option: times:first:last, the
    milliseconds from Enter to the command; before about 120 the command comes before the paste, later after it."""
    times, first_ms, last_ms = (option.split(':') + ['50', '150'])[:3]
    shell = lambda: output('pgrep', '-xo', '-u', str(os.getuid()), 'gnome-shell')
    first, since = shell(), time.strftime('%Y-%m-%d %H:%M:%S')
    gnome_quick.setting('set', 'org.gnome.desktop.lockdown', 'disable-lock-screen', 'false')
    start_clip()
    end()
    # Started beforehand, because a new process takes longer than the keys.
    call = lambda *words: subprocess.Popen(['sh', '-c', 'read go; exec "$@"', 'sh', *words], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ways = {'locked': (('loginctl', 'lock-session', check.session_number()), gnome.unlock),
            'switched off': (('busctl', '--user', 'call', 'org.gnome.Shell', '/org/gnome/Shell', 'org.gnome.Shell.Extensions', 'DisableExtension', 's', gnome.UUID),
                             lambda: (gnome.extension('EnableExtension', gnome.UUID), time.sleep(2)))}
    for name, (command, back) in ways.items():
        good = arrived = 0
        with Editor() as target:
            for turn in range(int(times)):
                target.clean()
                text = paste.offer_text()
                stopping = call(*command)
                if not gnome_quick.opens(quick.QUICK, quick.is_open):
                    print(f'    {name}, turn {turn}: the small window did not open')
                    back()
                    continue
                keys().press('down')
                delay = (int(first_ms) + (int(last_ms) - int(first_ms)) * turn / max(1, int(times) - 1)) / 1000
                said = len(paste.told())
                stop = threading.Timer(max(0, delay), stopping.communicate, (b'\n',))
                stop.start()
                time.sleep(max(0, -delay))
                keys().press('enter')
                stop.join(10)
                time.sleep(1.5)
                if turn == 0:
                    picture(f'stops-{name.replace(" ", "-")}')
                back()
                if shell() != first:
                    raise paste.Stop(f'{name}, turn {turn}: the Shell has crashed')
                wait(target.is_active, 3)
                before = target.text()
                keys().type('b')  # no key is left down
                time.sleep(0.4)
                now = target.text()
                arrived += text in before
                print(f'    {name}, {delay * 1000:.0f} ms: {"pasted" if text in before else "not pasted"}; {[each[1] for each in paste.told()[said:]]}')
                false = 'arrived' in [each[1] for each in paste.told()[said:]] and text not in before
                fine = before.strip() in ('', text) and now == before + 'b' and not false
                good += fine
                if not fine:
                    print(f'    {name}, turn {turn}: {before!r}, then {now!r}')
            say(f'{name} right after a choice, {times} times: the Shell lives, no key is left down, no stray letter', good == int(times), f'{good} of {times}; pasted {arrived}')
    with Editor() as target:
        gnome_quick.rounds(target, 3, 'afterwards')
    say('the Shell complains about nothing', not gnome.complaints(since), gnome.complaints(since))


# ---- hotkeys with Ins and its neighbours

INS, INS_TEXT = ('leftmeta', 'insert'), 'Win+Ins'


def pasted(chord, make, times=5):
    """The second entry, chosen in the small window that this combination opens, arrives in the program below. Also for the Clip
    that the session has started, which keeps no log."""
    with make() as target:
        good = 0
        for turn in range(times):
            text = paste.offer_text()
            wait(target.is_active, 3)
            target.clean()
            keys().press(*chord)
            if not wait(quick.is_open, 3):
                print(f'    turn {turn}: the small window did not open')
                continue
            if turn == 0:
                picture(f'navigation-small-{target.name}')
            keys().press('down')
            time.sleep(0.1)
            keys().press('enter')
            came = wait(target.is_active, 3) and target.got(text)
            good += came
            if not came:
                print(f'    turn {turn}: {active_window()}, {target.text()[:60]!r}')
        picture(f'navigation-pasted-{target.name}')
        say(f'{target.name}: opened with {"+".join(chord)}, chosen, pasted {times} times', good == times, f'{good} of {times}')


def of_desktop():
    """Win+PgUp is Plasma's, Win+Home GNOME's: neither becomes one of Clip's."""
    if not ON_GNOME:
        got = enter(HISTORY, 'leftmeta', 'pageup')
        reason = says('Win+PgUp', 'занято')
        say("Plasma's Win+PgUp is refused, with who has it", got == 'Ctrl+Alt+H' and '«' in reason, f'{got}; {reason}')
        picture('navigation-refused')
        return
    # GNOME acts itself and the page never gets the keys, so there is nothing that it could refuse.
    say('entering begins', begin(HISTORY))
    keys().press('leftmeta', 'home')
    time.sleep(1.5)
    print(f'    while entering, after Win+Home: active {active_window()}, the field shows {value(HISTORY)!r}')
    picture('navigation-gnome-own')
    keys().press('esc')
    open_page()
    say("GNOME's own Win+Home: the combination of before stays", value(HISTORY) == 'Ctrl+Alt+H', value(HISTORY))


def named_on_gnome():
    """Win+Home in the settings file of Clip, as if it had been free before: named as taken."""
    close_windows()
    file = pathlib.Path(os.environ.get('XDG_CONFIG_HOME', check.HOME / '.config')) / 'clip/clip.conf'
    say('Clip ends', check.quit_clip())
    text = file.read_text()
    file.write_text(text.replace('[hotkeys]\n', '[hotkeys]\nhistoryKeys=Meta+Home\n'))
    say('Clip runs', start_clip())
    gnome.open_window()
    say('the main window names Win+Home as taken', wait(lambda: says('Win+Home', 'занято'), 5), says('Win+Home'))
    picture('navigation-named')
    close_windows()
    open_page()
    say('the page says that it does not work', bool(says('Win+Home', 'не работает')), says('Win+Home'))
    picture('navigation-named-page')
    end()


def navigation():
    say('Clip runs', start_clip())
    for name in ('ru', 'us'):
        open_page()
        to_default()
        layout(name)
        got = enter(SMALL, *INS)
        say(f'{INS_TEXT} entered with the layout {name}', got == INS_TEXT, got)
    picture('navigation-page')
    of_desktop()
    close_windows()
    used(INS, (Editor, paste.Firefox), 5)
    pasted(INS, Editor)
    say('the combination of before opens nothing', quick.opens_nothing(quick.QUICK))


def navigation_after():
    """After a new login, with the Clip that the session has started."""
    previews.screen_reader()
    say('Clip runs after the login', wait(lambda: pids('clip') and pids('clip-recorder'), 15))
    used(INS, (Editor,), 5)
    pasted(INS, Editor)
    open_page()
    say('the page shows it, without a reason', value(SMALL) == INS_TEXT and not says('не работает'), f'{value(SMALL)} {says("не работает")}')
    picture('navigation-after-login')
    close_windows()
    if ON_GNOME:
        named_on_gnome()


# ---- "Live checks" of settings-appearance, and this page looked at in the same way

ORDER = {'Тема': ('Как в системе', 'Светлая', 'Тёмная'), 'Размер текста': ('Мелкий', 'Обычный', 'Крупный'),
         'Язык': ('Как в системе', 'Русский', 'English'), 'Language': ('As in the system', 'Русский', 'English')}


def choose(setting, words, page=APPEARANCE):
    """One of the choices of the page "Внешний вид": the themes with the arrow keys, the others in the menu of their button."""
    if page:
        open_page(page)
    if not privacy.tab_to(f'{setting}: '):
        print(f'    {setting!r} was not reached with the Tab key')
        return False
    place = ORDER[setting].index(words)
    if setting == 'Тема':
        moves = ['left'] * 2 + ['right'] * place
    else:
        now = says(f'{setting}: ').partition(': ')[2]
        moves = ['space'] + ['down'] * ((place - ORDER[setting].index(now)) % 3) + ['enter']  # from the present one, round and round
    for key in moves:
        keys().press(key)
        time.sleep(0.5)
    time.sleep(1)
    return bool(says(f'{setting}: {words}') if setting != 'Тема' else privacy.find('clip', f'{setting}: {words}', 'CHECKED'))


def large():
    say('large text is chosen', choose('Размер текста', 'Крупный'))
    for factor in (1.25, 2):
        say(f'{factor * 100:.0f} percent', *previews.scale_to(factor))
        for page, name in ((APPEARANCE, 'appearance'), (GENERAL, 'general'), (PAGE, 'hotkeys')):
            open_page(page)
            picture(f'look-{factor}-{name}')
        close_windows()
        gnome.open_window()
        time.sleep(1)
        picture(f'look-{factor}-main')
        close_windows()
    previews.scale_to(1)
    say('usual text again', choose('Размер текста', 'Обычный'))


def look():
    scheme = lambda name: subprocess.run(['plasma-apply-colorscheme', name], capture_output=True) and time.sleep(2)
    start_clip()
    scheme('BreezeLight')
    say('dark is chosen', choose('Тема', 'Тёмная'))
    picture('look-dark-plasma-light')
    scheme('BreezeDark')
    picture('look-dark-plasma-dark')
    scheme('BreezeLight')
    say('light is chosen while Plasma is dark', choose('Тема', 'Светлая'))
    scheme('BreezeDark')
    picture('look-light-plasma-dark')
    scheme('BreezeLight')
    say('as in the system', choose('Тема', 'Как в системе'))
    large()

    choose('Язык', 'English')
    say('English is chosen', bool(says('Appearance')), shown()[:6])
    close_windows()
    sources.click_icon('RIGHT')
    time.sleep(0.7)
    picture('look-tray-english')
    keys().press('esc')
    os.environ['LANGUAGE'] = 'ru'
    subprocess.run(['clip', '--settings'], timeout=10)
    wait(lambda: active_window()[0] == 'clip', 5)
    privacy.push('Appearance')
    choose('Language', 'Русский', page=None)
    say('Russian again', bool(says(APPEARANCE)), shown()[:6])
    close_windows()

    gnome.open_window()
    for place, reach in (('the search field', lambda: None), ('the list', lambda: keys().press('down'))):
        reach()
        for name, chord in (('menu key', ('compose',)), ('Shift+F10', ('leftshift', 'f10'))):
            keys().press(*chord)
            time.sleep(0.7)
            picture(f'look-menu-{place.replace(" ", "-")}-{name.replace(" ", "-")}')
            print(f'    {name} in {place}: a menu? The picture shows it')  # it is not among the parts of a window
            keys().press('esc')
            time.sleep(0.4)
    close_windows()


# ---- checks that other changes left for this session

def from_small(times='20'):
    """A Tab in the small window, then a choice in the main window: pasted into the program below, each time once."""
    def choice():
        keys().press(*quick.QUICK)
        if not wait(quick.is_open, 3):
            return False
        keys().press('tab')
        if not wait(lambda: active_window()[0] == 'clip' and not quick.is_open(), 4):
            return False
        time.sleep(0.5)
        keys().type(str(paste.number))
        time.sleep(0.8)
        keys().press('enter')
        return True
    start_clip()
    end()
    with paste.witness(), Editor() as target:
        paste.rounds(target, int(times), 'Tab in the small window, chosen in the main window', limit=0, choose=choice)


def files():
    end()
    paste.kinds()


def pairs(count='20'):
    """Ordinary copies in quick pairs; then passwords while an X11 program copies."""
    say('a throwaway database', privacy.make_base())
    privacy.settings_of_keepassxc(clears=False)
    privacy.set_list()
    say('Clip runs', privacy.start_clip())
    wanted = []
    with Editor() as target:
        for turn in range(int(count)):
            for half in 'ab':
                word = f'pair {turn} {half} {time.time():.0f}'
                target.clean()
                keys().type(word)
                keys().press('leftctrl', 'a')
                keys().press('leftctrl', 'c')
                wanted.append(word)
    time.sleep(3)
    found = set(check.titles(500))
    say(f'{len(wanted)} ordinary copies in quick pairs, all recorded', all(word in found for word in wanted), [word for word in wanted if word not in found])

    manager = privacy.KeePassXC()
    made, offset = 0, len(privacy.log())
    with manager:
        manager.unlock()
        for turn in range(10):
            other = subprocess.Popen(['clip-offer', '-platform', 'xcb', '--text', f'from X11 {turn} {time.time():.0f}', '--rapid', '3', '150'],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(0.05 * turn)
            keys().press('leftctrl', 'c')
            time.sleep(0.9)
            made += privacy.clipboard() == privacy.PASSWORD
            keys().press('leftctrl', 'c')
            time.sleep(0.5)
            other.kill()
            other.wait()
    kept = privacy.kept_out(offset)
    print(f'    {made} of 10 passwords were on the clipboard after the copies of the X11 program; kept out {len(kept)}')
    leaked = privacy.PASSWORD in check.titles(500) or privacy.traces(privacy.PASSWORD)
    say('no password recorded, in no file of Clip', not leaked, leaked)
    say('they were kept out because of their program', len(kept) >= 10, len(kept))
    if leaked:
        raise paste.Stop('a password was recorded')


def do(words):
    """By hand: do=press:leftmeta+v,type:clip,click:0.3:0.4,sleep:2,picture:name,say"""
    for word in words.split(','):
        what, *values = word.split(':')
        if what == 'press':
            keys().press(*values[0].split('+'))
        elif what == 'type':
            keys().type(values[0])
        elif what == 'click':
            sources.pointer().click(float(values[0]), float(values[1]), *values[2:])
        elif what == 'sleep':
            time.sleep(float(values[0]))
        elif what == 'picture':
            picture(values[0])
        else:
            print(f'    {active_window()}: {shown()}')


def end():
    """The combinations of the beginning."""
    to_default()
    close_windows()


STEPS = {'start': lambda: say('Clip runs', start_clip()), 'keys': keys_step, 'settings': settings, 'layout': layout_switch, 'after-login': after_login,
         'after-off': after_off, 'after-on': after_on, 'tray': tray, 'look': look, 'large': large, 'users': users, 'users-after': users_now, 'users-end': users_end,
         'locked': locked, 'stops': stops, 'from-small': from_small, 'pairs': pairs, 'files': files, 'plain': plain_again, 'plain-after-pause': plain_after_pause,
         'navigation': navigation, 'navigation-after': navigation_after, 'do': do, 'end': end}

if __name__ == '__main__':
    os.environ['LANGUAGE'] = 'ru'
    WORK.mkdir(exist_ok=True)
    previews.screen_reader()
    for argument in sys.argv[1:]:
        step, _, option = argument.partition('=')
        print(f'== {step}', flush=True)
        begun = time.monotonic()
        try:
            STEPS[step](*([option] if option else []))
        except paste.Stop as reason:
            say(f'STOP: {reason}; keep the pictures and the logs, and report', False)
            sys.exit(3)
        except Exception as error:  # the time in the machine is short: the next step can still tell something
            say(step, False, f'{type(error).__name__}: {error}')
        print(f'   {step} took {time.monotonic() - begun:.0f} s', flush=True)
    sys.exit(check.failures != 0)
