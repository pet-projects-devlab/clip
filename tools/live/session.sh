#!/usr/bin/env bash
# Checks of Clip in a real desktop session on a test machine.
#   CLIP_SSH="<command that runs a command in the machine>" tools/live/session.sh <step> [...]
#   build                 release build in the test container, packed into ~/clip-test/live.tar on the laptop (needs no machine)
#   build-inside FILE     Fedora: build the committed state in the machine itself and fetch it as FILE, for prepare; a build from
#                         Debian does not fit the Qt there
#   prepare FILE          unpack that build (or the file) into the machine, install what is missing, note the versions; then a new
#                         login, except on GNOME, where Clip has something to say before it
#   packages EARLIER NEW [HANDED]  instead of prepare: copy these folders with install.sh into the machine as ~/packages/earlier,
#                         new and handed, and install the programs that packages.py or gnome_package.py uses; then "run packages.py
#                         STEP..." on Plasma, "run gnome_package.py STEP..." on GNOME
#   recording             everything clip-offer can offer, as a Wayland and as an X11 program
#   programs [NAME...]    copies in real programs: kate kate-x11 dolphin writer calc firefox keepassxc keepassxc-x11 focus
#   life [pause]          start at login, crashes, pause, logging out and in; or only the last two
#   logins [N [OPTIONS]]  N times: what Clip has never seen is on the clipboard, log out and in; when does the desktop put it
#                         back, and is it recorded? OPTIONS for clip-offer, for example: xcb --mark secret
#   window                light, dark, closing, and a history that is locked, with pictures to look at
#   trouble               the last of these alone
#   x11                   Plasma: from the next login on a session on X11, and log in again
#   login                 log out and in; what follows is a check of its own, such as "run gnome.py login"
#   monitor               GNOME: from now on note every 10 s the memory of the Shell and how long it takes to answer
#   run FILE [ARGUMENTS]  other checks, such as sources.py and hotkeys.py; the helpers they use lie beside them in the machine
#   shots FOLDER          fetch the pictures and the results
# Every check prints one line: "ok" or "FAILED" and its name. Only invented data; never on somebody's own desktop.
# Needed in the machine: a login without password into Plasma or GNOME, sudo without password, a user that may write to
# /dev/uinput after prepare.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
usage() { sed -n '2,/^set /{/^#/p}' "$0" >&2; exit 64; }
step=${1-}; [ -n "$step" ] || usage; shift

if [ "$step" = build ]; then
  cd "$here/../.." || exit
  exec tools/remote-test.sh --exec bash -c '
    set -e
    cmake -S /src --preset release -B /build/live -DCMAKE_INSTALL_PREFIX=/usr -DCLIP_PERFORMANCE_TESTS=OFF -DBUILD_TESTING=OFF >/dev/null
    cmake --build /build/live | tail -n 1
    rm -rf /build/live-root
    DESTDIR=/build/live-root cmake --install /build/live >/dev/null
    install -D -t /build/live-root/usr/bin /build/live/recorder/clip-offer /build/live/app/dev/clip-sample
    tar -cf /build/live.tar -C /build/live-root .
    tar -tf /build/live.tar | grep -v "/$"'
fi

read -ra remote <<< "${CLIP_SSH:?the command that runs a command in the machine}"
# Everything goes through the standard input, so nothing has to be quoted for the shells on the way.
# A function is read to its end before it runs, so no command in it can take the rest of the script for its input.
in_machine() { { echo 'main() {'; cat; echo '}'; echo 'main </dev/null'; } | "${remote[@]}" bash -s; }

# Commands started over SSH do not have the environment of the desktop session.
session='export XDG_RUNTIME_DIR=/run/user/$(id -u); export DBUS_SESSION_BUS_ADDRESS=unix:path=$XDG_RUNTIME_DIR/bus
while read -r line; do case $line in WAYLAND_DISPLAY=*|DISPLAY=*|XAUTHORITY=*|XDG_*=*|KDE_*=*|QT_*=*|LANG=*) export "$line";; esac
done < <(systemctl --user show-environment)
# The number of the session is known to its programs only.
shell=$(pgrep -xo -u "$(id -u)" plasmashell || pgrep -xo -u "$(id -u)" gnome-shell) &&
  while IFS= read -r -d "" line; do case $line in XDG_*=*) export "$line";; esac; done <"/proc/$shell/environ"
mkdir -p ~/clip-live
'
# Only one of Clip's own virtual machines: the steps install packages, change settings and log out.
echo 'case $(hostname) in clip-*) systemd-detect-virt -q --vm && echo "test machine";; esac' | in_machine | grep -qx "test machine" ||
  { echo "refused: CLIP_SSH does not lead to a virtual machine named clip-*" >&2; exit 1; }
check() { run "$here/check.py" "$@"; }
run() {
  for file in "$here"/{check,previews,sources,quick,paste,gnome,gnome_quick,packages,privacy}.py "$1"; do
    { echo "mkdir -p ~/clip-live; cat > ~/clip-live/$(basename "$file") <<'END OF CHECK'"; cat "$file"; echo 'END OF CHECK'; } | in_machine
  done
  { echo "$session"; printf 'set -o pipefail; python3 -u ~/clip-live/%s' "$(basename "$1")"; shift; printf ' %q' "$@"
    echo ' 2>&1 | tee -a ~/clip-live/results.txt'; } | in_machine
}
# Logs out as a user does; the login manager logs in again by itself, or after a restart.
log_in_again() {
  { echo "$session"; cat <<'END'
old=$(pgrep -xo -u "$(id -u)" 'plasmashell|gnome-shell')
# Which of the programs that ran before the logout are there 4 seconds after it.
left() { sleep 4; for p in $clips; do ps -o pid=,comm= -p "$p"; done > ~/clip-live/between.txt; }
new() { local now; now=$(pgrep -xo -u "$(id -u)" 'plasmashell|gnome-shell') && [ "$now" != "$old" ]; }
clips=$(pgrep -u "$(id -u)" -x 'clip|clip-recorder' | xargs)
gone=
if pgrep -x plasmashell >/dev/null; then busctl --user call org.kde.Shutdown /Shutdown org.kde.Shutdown logout
else busctl --user call org.gnome.SessionManager /org/gnome/SessionManager org.gnome.SessionManager Logout u 2; fi >/dev/null 2>&1
for i in $(seq 160); do
  [ -n "$gone" ] || pgrep -xo -u "$(id -u)" 'plasmashell|gnome-shell' >/dev/null || { gone=$i; left; }
  new && break
  [ "$i" -ne 40 ] || sudo systemctl restart display-manager
  sleep 0.5
done
[ -n "$gone" ] || left
new || { echo "FAILED the session did not start again"; exit 1; }
sleep 12
END
  } | in_machine
}

case $step in
  build-inside)
    [ $# = 1 ] || usage
    { echo 'mkdir -p ~/clip-live/src; base64 -d <<END | tar -x -C ~/clip-live/src'; git -C "$here/../.." archive HEAD | base64; echo END; } | in_machine || exit
    in_machine <<'END' || exit
set -e
sudo dnf install -y -q --setopt=install_weak_deps=False gcc-c++ cmake ninja-build pkgconf-pkg-config extra-cmake-modules qt6-qtbase-private-devel \
  'cmake(Qt6Svg)' 'cmake(KF6GuiAddons)' 'cmake(KF6WindowSystem)' 'cmake(KF6GlobalAccel)' 'cmake(LayerShellQt)' 'cmake(PlasmaWaylandProtocols)' \
  'pkgconfig(sqlite3)' 'pkgconfig(xcb-keysyms)' 'pkgconfig(xcb-xfixes)' 'pkgconfig(xcb-xtest)' 'pkgconfig(xcb-res)' 'pkgconfig(wayland-client)' 2>&1 | tail -n 3
cd ~/clip-live/src
cmake --preset release -B ~/clip-live/build -DCMAKE_INSTALL_PREFIX=/usr -DCLIP_PERFORMANCE_TESTS=OFF -DBUILD_TESTING=OFF -DCLIP_WERROR=OFF >/dev/null
cmake --build ~/clip-live/build | tail -n 1
DESTDIR=~/clip-live/root cmake --install ~/clip-live/build >/dev/null
install -D -t ~/clip-live/root/usr/bin ~/clip-live/build/recorder/clip-offer ~/clip-live/build/app/dev/clip-sample
tar -cf ~/clip-live/clip.tar -C ~/clip-live/root .
END
    echo 'cat ~/clip-live/clip.tar; rm -rf ~/clip-live/{src,build,root,clip.tar}' | in_machine > "$1"
    tar -tf "$1" | grep -q 'usr/bin/clip$' && echo "ok built in the machine: $1" ;;
  prepare)
    [ $# = 1 ] || usage
    { echo 'base64 -d > /tmp/clip-live.tar <<END'; base64 "$1"; echo END; } | in_machine || exit
    in_machine <<'END'
if command -v dnf >/dev/null; then
  sudo dnf install -y -q qt6-qtbase-gui qt6-qtwayland qt6-qtsvg kf6-kguiaddons kf6-kwindowsystem libxcb libwayland-client python3-evdev \
    kf6-kglobalaccel layer-shell-qt xcb-util-keysyms fcitx5 konsole \
    wl-clipboard kate dolphin spectacle keepassxc libreoffice-writer libreoffice-calc firefox 2>&1 | tail -n 3
elif command -v apt-get >/dev/null; then
  sudo apt-get update -qq
  sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends qt6-wayland libqt6svg6 python3-pil libkf6guiaddons6 libkf6windowsystem6 \
    libqt6sql6-sqlite python3-evdev wl-clipboard keepassxc kwrite \
    libkf6globalaccel6 liblayershellqtinterface6 libxcb-keysyms1 libxcb-xtest0 libxcb-res0 fcitx5 \
    kate konsole dolphin libreoffice-writer libreoffice-qt6 $(apt-cache madison firefox-esr 2>/dev/null | grep -q . && echo firefox-esr) 2>&1 | tail -n 3 # Ubuntu has none
fi
echo 'KERNEL=="uinput", MODE="0666"' | sudo tee /etc/udev/rules.d/99-clip-live.rules >/dev/null
sudo modprobe uinput; sudo chmod 666 /dev/uinput
sudo tar -xf /tmp/clip-live.tar -C / --no-same-owner --keep-directory-symlink
sudo gtk-update-icon-cache -qf /usr/share/icons/hicolor 2>/dev/null || sudo touch /usr/share/icons/hicolor  # as a package does
missing=$(ldd /usr/bin/clip /usr/bin/clip-recorder /usr/bin/clip-offer | grep "not found")
[ -z "$missing" ] && echo "ok the build starts here" || { echo "FAILED missing libraries:"; echo "$missing"; }
. /etc/os-release; echo "system: $PRETTY_NAME"
if command -v rpm >/dev/null; then rpm -q kwin plasma-workspace kf6-kguiaddons qt6-qtbase gnome-shell | grep -v "not installed"
else dpkg-query -W kwin-wayland plasma-workspace libkf6guiaddons6 libqt6gui6 gnome-shell 2>/dev/null; fi
END
    [ -n "$(echo 'pgrep -x gnome-shell' | in_machine)" ] || log_in_again ;;
  packages)
    [ $# = 2 ] || [ $# = 3 ] || usage
    for name; do [ -f "$name/install.sh" ] || usage; done
    { echo 'rm -rf ~/packages'
      for name in earlier new handed; do
        [ $# -gt 0 ] || break
        echo "mkdir -p ~/packages/$name; base64 -d <<END | tar -x -C ~/packages/$name"; tar -c -C "$1" . | base64; echo END; shift
      done; } | in_machine || exit
    in_machine <<'END'
if command -v dnf >/dev/null; then
  sudo dnf install -y -q python3-evdev python3-pillow wl-clipboard kate spectacle 2>&1 | tail -n 3
else
  sudo apt-get update -qq
  sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends python3-evdev python3-pil wl-clipboard python3-gi gir1.2-atspi-2.0 \
    $(pgrep -x gnome-shell >/dev/null || echo kate kde-spectacle) 2>&1 | tail -n 3
fi
echo 'KERNEL=="uinput", MODE="0666"' | sudo tee /etc/udev/rules.d/99-clip-live.rules >/dev/null
sudo modprobe uinput; sudo chmod 666 /dev/uinput
. /etc/os-release; echo "system: $PRETTY_NAME"
ls ~/packages/*/clip* && echo "ok the folders are in the machine"
END
    ;;
  recording | programs | window | trouble) check "$step" "$@" ;;
  login) log_in_again ;;
  x11)
    in_machine <<'END' || exit
command -v apt-get >/dev/null && sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends kwin-x11 2>&1 | tail -n 3
session=$(basename "$(ls /usr/share/xsessions/plasma*.desktop 2>/dev/null | head -n 1)" .desktop)
[ -n "$session" ] || { echo "FAILED there is no X11 session of Plasma"; exit 1; }
files=$(sudo grep -rls '^Session=' /etc/sddm.conf /etc/sddm.conf.d /etc/plasmalogin.conf /etc/plasmalogin.conf.d)
[ -n "$files" ] || { echo "FAILED no automatic login was found"; exit 1; }
sudo sed -i "s/^Session=.*/Session=$session/" $files
echo "the next login starts $session"
END
    log_in_again
    { echo "$session"; echo '[ "$XDG_SESSION_TYPE" = x11 ] && echo "ok Plasma runs on X11" || { echo "FAILED the session is $XDG_SESSION_TYPE"; exit 1; }'; } | in_machine ;;
  monitor)
    { echo "$session"; echo 'sudo systemd-run -q --collect --unit=clip-live-monitor --uid="$(id -u)" --setenv=HOME="$HOME" \
  --setenv=XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" --setenv=DBUS_SESSION_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" \
  python3 ~/clip-live/gnome.py monitor && echo "ok the Shell is watched"'; } | in_machine ;;
  run) [ $# -ge 1 ] || usage; run "$@" ;;
  life)
    [ $# != 0 ] || { check life-login; check life-crash; }
    check life-pause
    log_in_again
    check life-after ;;
  logins)
    [ $# != 0 ] || set -- 3
    for i in $(seq "$1"); do
      check login-before "${@:2}"
      { echo "$session"; echo 'rm -f ~/clip-live/watching ~/clip-live/watched.txt
sudo systemd-run -q --collect --uid="$(id -u)" --setenv=HOME="$HOME" --setenv=XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" python3 ~/clip-live/check.py login-watch
until [ -e ~/clip-live/watching ]; do sleep 0.1; done'; } | in_machine
      log_in_again
      { echo 'for i in $(seq 200); do [ -s ~/clip-live/watched.txt ] && break; sleep 0.1; done'; } | in_machine
      check login-after
    done ;;
  shots)
    [ $# = 1 ] || usage
    mkdir -p "$1"
    echo 'tar -c -C ~/clip-live --exclude="*.py" --exclude=__pycache__ .' | in_machine | tar -x -C "$1" ;;
  *) usage ;;
esac
