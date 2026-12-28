#!/usr/bin/env bash
# Checks the package of Clip in a clean container of its system, as root. tools/package.sh starts it.
#   check.sh <recipe> <step> <folder>    the folder has 0.0.1/ and new/ with one package file each
# Steps, each for a container of its own:
#   install   what the package contains and requires
#   record    the installed Clip in a headless Plasma session
#   fits      both in short, for a package that was built some time ago. If there is also a folder played/ with a package of
#             Debian, its programs take the place of the installed ones: they do not fit, and the check has to notice it.
# Prints "PASS: <scenario>" or "FAIL: <scenario>". Exit codes: 0, 1 a check failed, 70 the system could not be prepared.
set -uo pipefail
[ -e /run/.containerenv ] || { echo "The checks run only in a container." >&2; exit 64; }
export LC_ALL=C.UTF-8
here=$(cd "$(dirname "$0")" && pwd)

failed=0
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1"; failed=1; }
quietly() {                  # what a package manager says matters only when it fails
  "$@" > /tmp/said 2>&1 && return
  tail -n 40 /tmp/said; return 1
}
until_true() {               # until_true <seconds> <command...>
  local end=$((SECONDS + $1)); shift
  until "$@"; do [ $SECONDS -lt $end ] || return 1; sleep 0.2; done
}
running() {                  # running <program>: its process, by the file it was started from
  local process
  for process in /proc/[0-9]*; do
    [ "$(readlink "$process/exe" 2>/dev/null)" != "/usr/bin/$1" ] || { echo "${process#/proc/}"; return; }
  done
  return 1
}

# ----- in the session of an ordinary user

copy_and_look() {            # copy_and_look <text>: another program copies it; how often has the history it?
  local database=$HOME/.local/share/clip/history.db
  times() { sqlite3 -readonly "$database" "SELECT count(*) FROM entry WHERE title = '$1'" 2>&1; }
  printf %s "$1" | wl-copy || return
  until_true 10 eval '[ "$(times "'"$1"'")" != 0 ]'
  sleep 2
  [ "$(times "$1")" = 1 ] || { echo "in the history $(times "$1") times: $1"; return 1; }
}

session() {
  export XDG_CURRENT_DESKTOP=KDE XDG_SESSION_TYPE=wayland WAYLAND_DISPLAY=clip-check
  # A copy, because the package gives KWin a right that a container may not grant.
  cp "$(readlink -f "$(command -v kwin_wayland)")" "$HOME/kwin_wayland"
  KWIN_COMPOSE=Q QT_QPA_PLATFORM=offscreen WAYLAND_DISPLAY='' "$HOME/kwin_wayland" --virtual --no-lockscreen --no-global-shortcuts \
    --socket clip-check > "$HOME/kwin.log" 2>&1 &
  until_true 30 test -S "$XDG_RUNTIME_DIR/clip-check" || { echo "KWin does not start:"; tail -n 20 "$HOME/kwin.log"; return 70; }

  local entry=/etc/xdg/autostart/org.clip.Clip.desktop command
  command=$(sed -n 's/^Exec=//p' "$entry") && [ -n "$command" ] && [ -x "$(sed -n 's/^TryExec=//p' "$entry")" ] ||
    { echo "the entry for the start with the session starts nothing"; return 1; }
  $command > "$HOME/clip.log" 2>&1 &
  until_true 20 eval 'running clip && running clip-recorder' >/dev/null || { echo "Clip does not run:"; cat "$HOME/clip.log"; return 1; }
  clip --check > "$HOME/check.txt" && [ "$(grep -c '^Wayland: fits$' "$HOME/check.txt")" = 2 ] ||
    { echo "clip --check says:"; cat "$HOME/check.txt"; return 1; }
  # On KDE the first offer within 10 seconds after a login is left out.
  sleep 11
  copy_and_look "copied in a package check" || { cat "$HOME/clip.log"; return 1; }
}

# ----- as root

contents() {
  local files
  list_files | while read -r file; do [ -d "$file" ] || echo "$file"; done | sort > /tmp/files
  { echo "/usr/bin/clip
/usr/bin/clip-recorder
/usr/share/applications/org.clip.Clip.desktop
/etc/xdg/autostart/org.clip.Clip.desktop
/usr/share/icons/hicolor/scalable/apps/org.clip.Clip.svg"; own_files; } | sort > /tmp/expected
  files=$(comm -3 /tmp/expected /tmp/files) && [ -z "$files" ] || { echo "files that are missing, and further right those not expected:"; echo "$files"; return 1; }
  # Debug information makes them more than ten times as big.
  [ "$(stat -c %s /usr/bin/clip)" -lt 10000000 ] || { echo "not stripped:"; ls -l /usr/bin/clip; return 1; }
  missing_libraries || return
  clip --check > /tmp/check.txt 2>&1 || { echo "clip --check: $?"; cat /tmp/check.txt; return 1; }
  icon_is_known
}

missing_libraries() {
  local missing
  missing=$(ldd /usr/bin/clip /usr/bin/clip-recorder 2>&1 | grep -v '=> /\|^/usr/bin/\|linux-vdso\|^[[:space:]]*/lib')
  [ -z "$missing" ] || { echo "libraries: $missing"; return 1; }
}

icon_is_known() {
  local cache=/usr/share/icons/hicolor/icon-theme.cache
  [ ! -e $cache ] || grep -qa 'org\.clip\.Clip' $cache || { echo "the icon cache does not know the icon"; return 1; }
}

licence_is() {               # licence_is <name> <a line of its text>
  [ "$(licence_name)" = "$1" ] && licence_text | grep -qxF "$2" ||
    { echo "expected $1, \"$2\"; the package shows: $(licence_name)"; licence_text | head -n 5; return 1; }
}

no_upper_limit() {
  local bad
  requirements > /tmp/requirements
  grep -qi qt /tmp/requirements || { echo "no requirement of Qt found"; return 1; }
  # rpmlib(...) and config(clip) are what rpm says about itself and about this package.
  bad=$(grep -v '^rpmlib(\|^config(clip)' /tmp/requirements | sed 's/>=//g' | grep -i '[<=]\|private')
  [ -z "$bad" ] || { echo "limits:"; echo "$bad"; return 1; }
}

step_install() {
  quietly prepare || return 70
  if quietly install_bare "$early"; then
    if licence_is ISC "Licence that was changed for the check"; then pass "Licence from one place"; else fail "Licence from one place"; fi
  else
    fail "Package brings what Clip needs"; return
  fi
  if quietly update_to "$new" && contents && licence_is "$(sed -n '1s/.*: //p' "$here/../LICENSE")" "MIT License"; then
    pass "Package brings what Clip needs"
  else fail "Package brings what Clip needs"; fi
  if no_upper_limit; then pass "No upper limit for Qt"; else fail "No upper limit for Qt"; fi
}

in_session() {               # as an ordinary user; 0, 1 or 70
  install -m 755 "$0" /tmp/check.sh         # the checkout is not readable for others
  useradd -m tester && mkdir -pm 700 /run/tester && chown tester /run/tester || return 70
  runuser -u tester -- env HOME=/home/tester XDG_RUNTIME_DIR=/run/tester dbus-run-session -- bash /tmp/check.sh --session
}

step_record() {
  quietly prepare || return 70
  quietly install_bare "$new" || { fail "Installed Clip records a copy"; return; }
  quietly install_desktop || return 70
  in_session
  case $? in
    0) if icon_is_known; then pass "Installed Clip records a copy"; else fail "Installed Clip records a copy"; fi ;;
    70) return 70 ;;
    *) fail "Installed Clip records a copy" ;;
  esac
}

step_fits() {
  quietly prepare || return 70
  quietly install_bare "$new" || { echo "the package cannot be installed"; failed=1; return; }
  quietly install_desktop || return 70
  if [ -d "$(dirname "$new")/../played" ]; then
    quietly dnf install binutils xz tar && ar p "$(dirname "$new")"/../played/*.deb data.tar.xz | tar -xJ -C / ./usr/bin || return 70
  fi
  missing_libraries || { failed=1; return; }
  in_session; case $? in 0) ;; 70) return 70 ;; *) failed=1 ;; esac
}

[ "${1-}" != --session ] || { session; exit; }
. "$here/$1/tools.sh" || exit 64
early=$(ls "$3"/0.0.1/* 2>/dev/null) new=$(ls "$3"/new/*)
"step_$2" || exit
exit $failed
