#!/usr/bin/env bash
# Checks the package of Clip in a clean container of its system, as root. tools/package.sh starts it.
#   check.sh <recipe> <step> <folder>    the folder has 0.0.1/ and new/ with one package file each
# Steps, each for a container of its own:
#   install   what the package contains and requires
#   record    the installed Clip in a headless Plasma session
#   update    install.sh installs, updates and goes back while Clip runs, on Debian for two users; then the package is removed
#   gnome     the installed extension beside the GNOME Shell of the system, with an update and a removal while it runs
#   names-gnome  does the extension of such a package name the GNOME of the system?
#   fits-gnome   the same, and does it record there? Exit code 2: it names it, but it does not work.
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
same_text() { [ -s "$1" ] && [ "$(cat "$1")" = "$(cat "$2")" ]; }     # Fedora has no cmp here
until_true() {               # until_true <seconds> <command...>
  local end=$((SECONDS + $1)); shift
  until "$@"; do [ $SECONDS -lt $end ] || return 1; sleep 0.2; done
}
# In a container root may not see what other users' processes were started from, so each user looks at their own.
# Before the old Clip takes over it starts the new one for about 0.1 s with --check, and that one its recorder: these do
# not count, nor does a process that is just being started and has no arguments yet.
running() {                  # running <program>: all its processes in one line, by the file they were started from
  local process words found=
  for process in /proc/[0-9]*; do
    [ "$(readlink "$process/exe" 2>/dev/null)" = "/usr/bin/$1" ] || continue
    words=$(tr '\0' ' ' 2>/dev/null < "$process/cmdline")
    case $words in '' | *' --check '*) continue ;; esac
    found+="${found:+ }${process#/proc/}"
  done
  [ -n "$found" ] && echo "$found"
}
of_clip() { ls -l /proc/[0-9]*/exe 2>/dev/null | sed -n 's|.*/proc/\([0-9]*\)/exe -> \(/usr/bin/clip.*\)|\1 \2|p'; }     # also of a file that is gone
is_only() {                  # is_only <process>: this is the only Clip; there is one recorder, and nothing of another version
  local recorder; recorder=$(running clip-recorder) || return
  [ "$(running clip)" = "$1" ] && [ "$recorder" = "${recorder%% *}" ] && [ -z "$(of_clip | grep '(deleted)$')" ]
}
any_of_clip() { [ -n "$(of_clip)" ]; }

# ----- in the session of an ordinary user

copy_and_look() {            # copy_and_look <text>: another program copies it; how often has the history it?
  local database=$HOME/.local/share/clip/history.db
  times() { sqlite3 -readonly "$database" "SELECT count(*) FROM entry WHERE title = '$1'" 2>&1; }
  printf %s "$1" | wl-copy --type text/plain || return    # else it guesses, wrongly without the tools for that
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
  sleep 12
  copy_and_look "copied in a package check" || { cat "$HOME/clip.log"; return 1; }
  [ "${1-}" != stay ] || { touch "$HOME/ready"; sleep infinity; }
}

everything() {               # the entries, by content: the file itself may change when it is closed
  sqlite3 -readonly "$HOME/.local/share/clip/history.db" 'SELECT id, title, last_copied_at FROM entry ORDER BY id'
  cat "$HOME/.config/clip/clip.conf"
}

# ----- as root

extension=/usr/share/gnome-shell/extensions/clip@devlab.by
extension_files() { (cd "$here/../gnome/extension" && ls -- *.js COPYING && echo metadata.json) | sed "s|^|$extension/|"; }

contents() {
  local files
  list_files | while read -r file; do [ -d "$file" ] || echo "$file"; done | sort > /tmp/files
  { echo "/usr/bin/clip
/usr/bin/clip-recorder
/usr/share/applications/org.clip.Clip.desktop
/etc/xdg/autostart/org.clip.Clip.desktop
/usr/share/icons/hicolor/scalable/apps/org.clip.Clip.svg"; own_files; extension_files; } | sort > /tmp/expected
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
  [ "$(licence_name)" = "$1 LGPL-2.1-or-later GPL-2.0-or-later" ] && licence_text | grep -qxF "$2" ||
    { echo "expected $1, \"$2\"; the package shows: $(licence_name)"; licence_text | head -n 5; return 1; }
}
parts_are_named() {          # parts_are_named <file with copyright lines>: those of KDE's interfaces, and the text of their licence
  local line
  [ -s "$1" ] || return
  while read -r line; do
    parts_notice | grep -qF "$line" || { echo "not in the package: $line"; parts_notice; return 1; }
  done < "$1"
  [ "$(parts_text | grep -c '^ *GNU LESSER GENERAL PUBLIC LICENSE$\|Version 2.1, February 1999')" -ge 2 ] ||
    { echo "the text of the LGPL is missing"; return 1; }
}

has_extension() {
  local version file; version=$(installed_version)
  while read -r file; do [ -s "$file" ] || { echo "missing: $file"; return 1; }; done < <(extension_files)
  grep -qF "\"version-name\": \"$version\"" $extension/metadata.json || { echo "its version is not $version:"; cat $extension/metadata.json; return 1; }
  same_text $extension/COPYING "$here/../gnome/extension/COPYING" || { echo "COPYING is not the text of the repository"; return 1; }
  [[ " $(licence_name) " == *" GPL-2.0-or-later "* ]] || { echo "the package names only $(licence_name)"; return 1; }
  ! command -v gnome-shell || { echo "GNOME Shell was installed with it"; return 1; }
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
    { sed -n 's/^ *SPDX-FileCopyrightText: //p' "$here"/../app/protocols/*.xml
      sed -n 's/^ *\(Copyright © \)/\1/p' "$here"/../app/protocols/wayland/*.xml; } > /tmp/copyright
    sed 's/^2019 .*/Somebody else for the check/' /tmp/copyright > /tmp/changed
    if ! same_text /tmp/copyright /tmp/changed && licence_is ISC "Licence that was changed for the check" && parts_are_named /tmp/changed; then pass "Licence from one place"; else fail "Licence from one place"; fi
  else
    fail "Package brings what Clip needs"; return
  fi
  if quietly update_to "$new" && contents && licence_is "$(sed -n '1s/ License$//p' "$here/../LICENSE")" "MIT License" && parts_are_named /tmp/copyright; then
    pass "Package brings what Clip needs"
  else fail "Package brings what Clip needs"; fi
  if has_extension; then pass "Extension is in the package"; else fail "Extension is in the package"; fi
  if no_upper_limit; then pass "No upper limit for Qt"; else fail "No upper limit for Qt"; fi
}

make_user() {                # make_user <name>
  install -m 755 "$0" /tmp/check.sh         # the checkout is not readable for others
  useradd -m "$1" && mkdir -pm 700 "/run/$1" && chown "$1" "/run/$1" || return 70
}
as_user() {                  # as_user <name> <command...>
  local user=$1; shift
  runuser -u "$user" -- env HOME="/home/$user" XDG_RUNTIME_DIR="/run/$user" WAYLAND_DISPLAY=clip-check "$@"
}
in_session() {               # as an ordinary user; 0, 1 or 70
  make_user tester && as_user tester dbus-run-session -- bash /tmp/check.sh --session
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

# The folder that is handed over, with one package.
supported_gnome() { sed -n 's/.*"shell-version": *\[\(.*\)\].*/\1/p' "$1" | tr -d '"'; }     # supported_gnome <metadata.json>: 48, 50, 51
folder_of() {                # folder_of <name> <package>
  mkdir -p "/tmp/$1" && cp "$2" "/tmp/$1/" &&
    sed "s/@GNOME@/$(supported_gnome "$here/../gnome/extension/metadata.json.in")/" "$here/folder/install.sh" > "/tmp/$1/install.sh" && (cd "/tmp/$1" && sha256sum clip* > SHA256SUMS)
}
changes_to() {               # changes_to <version>: every user's Clip becomes the installed version in the same process
  local user program
  [ "$(installed_version)" = "$1" ] || { echo "installed is $(installed_version)"; return 1; }
  for user in $users; do
    for program in clip clip-recorder; do
      until_true $((until - SECONDS)) as_user "$user" bash /tmp/check.sh --running $program >/dev/null || { echo "$program of $user does not change to $1"; ps -eo user,pid,args | grep clip; return 1; }
    done
    if ! until_true 5 as_user "$user" bash /tmp/check.sh --is-only "${process[$user]}"; then
      echo "Clip of $user was process ${process[$user]}; now there are:"; as_user "$user" bash /tmp/check.sh --of-clip; ps -eo user,pid,ppid,etimes,args | grep '[c]lip'
      return 1
    fi
    as_user "$user" bash /tmp/check.sh --copy "copied with $1" || return 1
    as_user "$user" bash /tmp/check.sh --has "copied in a package check" || return 1
  done
}

step_update() {
  local user users=tester until before; declare -A process
  [ "$1" != debian ] || users="tester second"
  local late=$(basename "$new" | sed 's/^clip[-_]\([0-9.]*\)-.*/\1/')
  quietly prepare || return 70
  folder_of 1 "$early" && folder_of 2 "$new" || return 70
  sh /tmp/1/install.sh --yes > /tmp/first 2>&1 && grep -q '^Done: Clip 0.0.1 is installed' /tmp/first ||
    { tail -n 40 /tmp/first; fail "Install and update with one command"; return; }
  quietly install_desktop || return 70
  for user in $users; do
    make_user "$user" || return
    as_user "$user" bash -c 'mkdir -p ~/.config/clip && printf "[history]\nmaxEntries=5000\n" > ~/.config/clip/clip.conf' || return 70
    as_user "$user" dbus-run-session -- bash /tmp/check.sh --session stay &
  done
  for user in $users; do
    until_true 90 test -e "/home/$user/ready" || { fail "Update while the installed Clip runs"; return; }
    process[$user]=$(as_user "$user" bash /tmp/check.sh --running clip)
  done

  until=$((SECONDS + 180))
  sh /tmp/2/install.sh --yes > /tmp/second 2>&1 && grep -q "^Done: Clip $late instead of 0.0.1. If Clip is running" /tmp/second ||
    { tail -n 40 /tmp/second; fail "Install and update with one command"; return; }
  pass "Install and update with one command"
  if changes_to "$late"; then pass "Update while the installed Clip runs"; else fail "Update while the installed Clip runs"; return; fi

  until=$((SECONDS + 180))
  sh /tmp/1/install.sh --yes > /tmp/third 2>&1 || { tail -n 40 /tmp/third; fail "Going back to the earlier version"; return; }
  if changes_to 0.0.1 && as_user tester bash /tmp/check.sh --has "copied with $late"; then pass "Going back to the earlier version"
  else fail "Going back to the earlier version"; return; fi

  before=$(as_user tester bash /tmp/check.sh --everything)
  list_files > /tmp/files
  if quietly remove_clip && removed_well; then pass "Removed package leaves the history"; else fail "Removed package leaves the history"; fi
}

removed_well() {
  local left entry=/etc/xdg/autostart/org.clip.Clip.desktop user
  left=$(grep '^/usr/' /tmp/files | while read -r file; do [ ! -f "$file" ] || echo "$file"; done)
  [ -z "$left" ] || { echo "still there: $left"; return 1; }
  # A desktop starts nothing, and says nothing, if the program of TryExec is missing.
  [ ! -e $entry ] || [ ! -e "$(sed -n 's/^TryExec=//p' $entry)" ] || { echo "a login would still start something"; return 1; }
  for user in $users; do
    kill -TERM "${process[$user]}"         # as at the end of the session
    until_true 10 eval "! as_user $user bash /tmp/check.sh --any" || { echo "Clip of $user does not end"; return 1; }
  done
  [ -n "$before" ] && [ "$(as_user tester bash /tmp/check.sh --everything)" = "$before" ] || { echo "the history or the settings have changed"; return 1; }
}

beside_gnome() {             # beside_gnome <arguments of gnome-check.sh>: in a session of its own, as an ordinary user
  as_user tester CLIP_SHELL_INSTALLED=1 bash /tmp/gnome/gnome/tests/run-shell.sh bash /tmp/gnome/packaging/gnome-check.sh "$@"
}
user_beside_gnome() {
  make_user tester || return
  # The checkout is not readable for this user. Without the helper of the tests, which run-shell.sh then leaves out.
  mkdir -p /tmp/gnome/gnome/tests /tmp/gnome/packaging /tmp/gnome/talk && chmod 1777 /tmp/gnome/talk &&
    install -m 755 -t /tmp/gnome/gnome/tests "$here"/../gnome/tests/{run-shell.sh,harness.js,offer.js,offer_text.js} &&
    install -m 755 -t /tmp/gnome/packaging "$here"/{check,gnome-check}.sh || return 70
}

step_gnome() {
  local session late last="Removed while the extension is on" talk=/tmp/gnome/talk
  quietly prepare || return 70
  quietly install_bare "$early" || { fail "Installed extension records a copy"; return; }
  quietly install_gnome || return 70
  echo "GNOME Shell $(gnome_version)"
  user_beside_gnome || return
  late=$(basename "$new" | sed 's/^clip[-_]\([0-9.]*\)-.*/\1/')
  CLIP_SHELL_OFF=1 beside_gnome whole $talk "$late" & session=$!

  asked() { [ -e "$talk/want-$1" ] || ! kill -0 $session 2>/dev/null; }
  until_true 300 asked update && [ -e $talk/want-update ] || { wait $session; failed=1; return; }
  quietly update_to "$new"               # whether it worked is seen by the session: other files, another version
  touch $talk/done-update
  until_true 300 asked next && [ -e $talk/want-next ] || { wait $session; failed=1; return; }
  # A Shell that starts now has the new extension; the first one still runs.
  # The session waits with its word about the update until this file says how that went.
  if beside_gnome loads "$late"; then touch $talk/next-loads; else echo "the next GNOME Shell does not load the new extension"; fi
  touch $talk/done-next
  until_true 60 asked remove && [ -e $talk/want-remove ] || { wait $session; failed=1; return; }
  quietly remove_clip; local removed=$?
  touch $talk/done-remove
  if wait $session && [ $removed = 0 ] && beside_gnome gone; then pass "$last"; else fail "$last"; fi
  [ "${ID-}" != fedora ] || if notices_newer_gnome; then pass "System has a newer GNOME"; else fail "System has a newer GNOME"; fi
}

names_gnome() {              # names_gnome <version>: does the installed extension name it? GNOME compares the first number
  local number=${1%%[!0-9]*} list; list=$(supported_gnome $extension/metadata.json)
  [[ ", $list," == *", ${number:-none},"* ]] || { echo "GNOME $number is not one that the extension names: $list"; return 1; }
}
notices_newer_gnome() {      # a GNOME that the extension does not name is played by taking its number out of the installed list
  local number said next; number=$(gnome_version) number=${number%%[!0-9]*}
  quietly install_bare "$new" || return
  names_gnome "$(gnome_version)" && names_gnome "$number.beta" || { echo "a GNOME that is named was not found"; return 1; }
  next=$(($(supported_gnome $extension/metadata.json | tr ',' '\n' | sort -n | tail -n 1) + 1))
  sed -i "s/, \"$number\"//; s/\"$number\", //" $extension/metadata.json
  for number in "$(gnome_version)" $next.beta $next~rc-1 ${next%?}; do
    said=$(names_gnome "$number") && { echo "GNOME $number is not named, and nothing noticed it"; return 1; }
    [[ $said == *"GNOME ${number%%[!0-9]*} "* ]] || { echo "the version is not in: $said"; return 1; }
  done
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

step_names-gnome() {
  quietly prepare || return 70
  quietly install_bare "$new" || { echo "the package cannot be installed, so GNOME was not looked at"; return; }
  [ -e $extension/metadata.json ] || { echo "this package has no extension, so GNOME was not looked at"; return; }
  quietly install_gnome || return 70
  names_gnome "$(gnome_version)" || { fail "System has a newer GNOME"; return; }
  echo "GNOME $(gnome_version) is named"
}
step_fits-gnome() {          # like fits, but beside GNOME
  step_names-gnome || return
  [ $failed = 0 ] && command -v gnome-shell >/dev/null || return 0
  user_beside_gnome || return
  CLIP_SHELL_OFF=1 beside_gnome records || return 2
  echo "GNOME $(gnome_version): Clip records there"
}

case ${1-} in
  --session) session "${2-}"; exit ;;
  --running) running "$2"; exit ;;
  --any) any_of_clip; exit ;;
  --of-clip) of_clip; exit ;;
  --is-only) is_only "$2"; exit ;;
  --copy) copy_and_look "$2"; exit ;;
  --has) [ "$(sqlite3 -readonly "$HOME/.local/share/clip/history.db" "SELECT count(*) FROM entry WHERE title = '$2'")" = 1 ] || { echo "not once in the history: $2"; exit 1; }; exit ;;
  --everything) everything; exit ;;
esac
. "$here/$1/tools.sh" || exit 64
early=$(ls "$3"/0.0.1/* 2>/dev/null) new=$(ls "$3"/new/*)
"step_$2" "$1" || exit
exit $failed
