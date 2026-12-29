#!/usr/bin/env bash
# Runs a command beside a headless GNOME Shell that has Clip's extension, and checks what the Shell has logged.
#   run-shell.sh COMMAND...      its exit code, or 1 if the Shell complained about the extension
#   run-shell.sh --all           every test in this folder that needs no other program
#   run-shell.sh --tests NAME... these of them
# CLIP_SHELL_MONITORS=2: with a second screen; --all and --tests have it.
# CLIP_SHELL_VERSIONS=50,51: the extension names only these versions of GNOME. CLIP_SHELL_OFF=1: it is switched off at the start.
# CLIP_SHELL_OLDER=1: the extension is as before it had hotkeys and pasting.
# CLIP_SHELL_INSTALLED=1: the extension that is installed in the system, not the one of this checkout; the two above do nothing.
# Everything happens in a temporary home with buses of its own; nothing of the user's session is touched.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)

case ${1-} in
  --all | --tests) export CLIP_SHELL_MONITORS=2 ;;&
  --all) shift; set -- bash "$here/all-tests.sh" ;;
  --tests) shift; set -- bash "$here/all-tests.sh" "$@" ;;
esac

if [ -z "${CLIP_SHELL_HOME-}" ]; then
  CLIP_SHELL_HOME=$(mktemp -d /tmp/clip-shell-XXXXXX); export CLIP_SHELL_HOME
  # The Shell asks for services of the system; on this second bus it learns that there are none.
  dbus-daemon --session --nofork --address="unix:path=$CLIP_SHELL_HOME/system-bus" 2>/dev/null &
  system_bus=$!
  trap 'kill $system_bus; rm -rf "$CLIP_SHELL_HOME"' EXIT
  export HOME=$CLIP_SHELL_HOME XDG_RUNTIME_DIR=$CLIP_SHELL_HOME/runtime DBUS_SYSTEM_BUS_ADDRESS=unix:path=$CLIP_SHELL_HOME/system-bus
  export XDG_CONFIG_HOME=$HOME/config XDG_DATA_HOME=$HOME/data XDG_CACHE_HOME=$HOME/cache XDG_STATE_HOME=$HOME/state
  export GSETTINGS_BACKEND=keyfile XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland LANG=C.UTF-8
  unset DISPLAY XAUTHORITY WAYLAND_DISPLAY XDG_SESSION_ID
  mkdir -pm 700 "$XDG_RUNTIME_DIR"
  [ -d /tmp/.X11-unix ] || mkdir -m 1777 /tmp/.X11-unix
  dbus-run-session -- bash "$0" "$@"
  exit
fi

extensions=$XDG_DATA_HOME/gnome-shell/extensions
mkdir -p "$extensions"
[ ! -d "$here/programs" ] || cp -r "$here/programs" "$XDG_DATA_HOME/applications"
if [ -z "${CLIP_SHELL_INSTALLED-}" ]; then
  cp -r "$here/../extension" "$extensions/clip@devlab.by"
  sed 's/@PROJECT_VERSION@/test/' "$here/../extension/metadata.json.in" > "$extensions/clip@devlab.by/metadata.json"
  [ -z "${CLIP_SHELL_VERSIONS-}" ] ||
    sed -i "s/\"shell-version\": \[[^]]*\]/\"shell-version\": [\"${CLIP_SHELL_VERSIONS//,/\", \"}\"]/" "$extensions/clip@devlab.by/metadata.json"
  [ -z "${CLIP_SHELL_OLDER-}" ] || sed -i '/this\._desktop\.start();/d' "$extensions/clip@devlab.by/extension.js"
fi
enabled=()
[ ! -d "$here/helper" ] || { cp -r "$here/helper" "$extensions/clip-test@localhost"; enabled+=("'clip-test@localhost'"); }
[ -n "${CLIP_SHELL_OFF-}" ] || enabled+=("'clip@devlab.by'")
gsettings set org.gnome.shell enabled-extensions "[$(IFS=,; echo "${enabled[*]}")]"
gsettings set org.gnome.shell disable-user-extensions false
gsettings set org.gnome.shell welcome-dialog-last-shown-version 999

log=$CLIP_SHELL_HOME/shell.log
second=()
[ "${CLIP_SHELL_MONITORS-1}" = 1 ] || second=(--virtual-monitor 1920x1200)
gnome-shell --headless --wayland-display=clip-shell --virtual-monitor 1280x800 ${second[@]+"${second[@]}"} > "$log" 2>&1 &
shell=$!
started=
for ((i = 0; i < 150; i++)); do
  kill -0 $shell 2>/dev/null || break
  [ -S "$XDG_RUNTIME_DIR/clip-shell" ] && gdbus call --session --timeout 2 -d org.gnome.Shell -o /org/gnome/Shell \
    -m org.gnome.Shell.Extensions.GetExtensionInfo clip@devlab.by >/dev/null 2>&1 &&
    { [ ! -d "$here/helper" ] || gdbus call --session --timeout 2 -d org.gnome.Shell -o /org/clip/Test -m org.clip.Test1.HasStarted 2>/dev/null | grep -q true; } &&
    { started=1; break; }
  sleep 0.2
done
[ -n "$started" ] || { echo "GNOME Shell did not start:"; tail -n 60 "$log"; kill $shell 2>/dev/null; exit 1; }

export WAYLAND_DISPLAY=clip-shell CLIP_SHELL_LOG=$log CLIP_SHELL_PID=$shell
DISPLAY=$(sed -n 's/.*Using public X11 display \(:[0-9]*\).*/\1/p' "$log" | head -n 1); export DISPLAY
for XAUTHORITY in "$XDG_RUNTIME_DIR"/.mutter-Xwaylandauth.*; do export XAUTHORITY; done
"$@"; rc=$?

kill -0 $shell 2>/dev/null || { echo "GNOME Shell has ended"; rc=1; }
kill $shell 2>/dev/null
for ((i = 0; i < 50; i++)); do kill -0 $shell 2>/dev/null || break; sleep 0.1; done
kill -9 $shell 2>/dev/null && { echo "GNOME Shell did not end when it was asked to"; rc=1; }
# For a package this counts too: on Wayland the end of the Shell is the end of the login.
wait $shell 2>/dev/null; ended=$?
[ -z "${CLIP_SHELL_INSTALLED-}" ] || [ $ended -lt 128 ] || [ $ended = 143 ] || { echo "GNOME Shell crashed when it was ended (code $ended)"; rc=1; }
if grep -E 'JS ERROR|CRITICAL' "$log" | grep -q 'clip@devlab.by' || grep -A 8 'JS ERROR' "$log" | grep -q 'clip@devlab.by'; then
  echo "GNOME Shell complains about the extension:"; rc=1
  grep -E -A 8 'JS ERROR|CRITICAL' "$log"
fi
[ $rc = 0 ] || { echo "--- the end of the Shell's log"; tail -n 60 "$log"; }
exit $rc
