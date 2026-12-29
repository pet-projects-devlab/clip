#!/usr/bin/env bash
# The part of packaging/check.sh inside a session of gnome/tests/run-shell.sh, as an ordinary user, with the extension from
# the place where the package puts it.
#   gnome-check.sh records              it is off at first; it is turned on as Clip's button does it; a copy is recorded
#   gnome-check.sh whole FOLDER VERSION  the same, then an update to VERSION and a removal beside the running Shell. Root does
#                                       both: a file "want-..." in FOLDER asks for it, "done-..." answers.
#   gnome-check.sh loads VERSION        the Shell has this version of the extension, and it works
#   gnome-check.sh gone                 the Shell knows no such extension
# Prints "PASS: <scenario>" or "FAIL: <scenario>".
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
uuid=clip@devlab.by installed=/usr/share/gnome-shell/extensions/clip@devlab.by

until_true() {               # until_true <seconds> <command...>
  local end=$((SECONDS + $1)); shift
  until "$@"; do [ $SECONDS -lt $end ] || return 1; sleep 0.2; done
}
ask_shell() {                # ask_shell <method>
  gdbus call --session --timeout 10 -d org.gnome.Shell -o /org/gnome/Shell -m "org.gnome.Shell.Extensions.$1" "$uuid"
}
says() {                     # says <part of what the Shell says about the extension> ...
  local info part; info=$(ask_shell GetExtensionInfo) || { echo "the Shell does not answer"; return 1; }
  for part; do [[ $info == *"$part"* ]] || { echo "not in the answer of the Shell: $part"; echo "$info"; return 1; }; done
}
is_active() { says "'state': <1.0>" "'enabled': <true>" >/dev/null; }

offering=
offer() {                    # offer <text>: another program has it on the clipboard
  [ -z "$offering" ] || kill "$offering"
  rm -f "$HOME/offered"
  gjs -m "$here/../gnome/tests/offer_text.js" "$1" > "$HOME/offered" 2>&1 &
  offering=$!
  until_true 10 grep -q '^offered$' "$HOME/offered" || { echo "nothing could be copied:"; cat "$HOME/offered"; return 1; }
}
times() { sqlite3 -readonly "$XDG_DATA_HOME/clip/history.db" "SELECT count(*) FROM entry WHERE title = '$1'" 2>&1; }
is_recorded() { [ "$(times "$1")" != 0 ]; }
copy_and_look() {            # copy_and_look <text>: how often has the history it?
  offer "$1" || return
  until_true 10 is_recorded "$1"
  sleep 2
  [ "$(times "$1")" = 1 ] || { echo "in the history $(times "$1") times: $1"; return 1; }
}
running() { bash "$here/check.sh" --running "$1"; }
both_run() { running clip && running clip-recorder; }

records() {
  local command
  says "'enabled': <false>" "'path': <'$installed'>" || return
  command=$(sed -n 's/^Exec=//p' /etc/xdg/autostart/org.clip.Clip.desktop) && [ -n "$command" ] || return
  $command > "$HOME/clip.log" 2>&1 &
  until_true 20 both_run > /dev/null || { echo "Clip does not run"; return 1; }
  sleep 2
  says "'enabled': <false>" || { echo "Clip has turned it on by itself"; return 1; }
  ask_shell EnableExtension > /dev/null
  until_true 10 is_active || { says "'state': <1.0>" "'enabled': <true>"; return 1; }
  # As soon as the recorder has met the extension.
  sleep 5
  copy_and_look "copied beside GNOME"
}

want() {                     # want <what>: root does it
  touch "$folder/want-$1"
  until_true 1200 test -e "$folder/done-$1" || { echo "nobody did it: $1"; return 1; }
}
updated() {
  local before; before=$(running clip) || return
  want update || return
  until_true 180 bash "$here/check.sh" --is-only "$before" ||
    { echo "Clip was process $before; now there are:"; bash "$here/check.sh" --of-clip; return 1; }
  [ "$(clip --version | sed 's/.* //')" = "$version" ] || { echo "installed is $(clip --version)"; return 1; }
  says "'version-name': <'0.0.1'>" "'state': <1.0>" || return
  sleep 5
  copy_and_look "copied after the update" && [ "$(times "copied beside GNOME")" = 1 ] || return
  want next && [ -e "$folder/next-loads" ]      # root starts another Shell, which has to load the new extension
}
removed() {
  local clip; clip=$(running clip) || return
  want remove || return
  [ ! -e $installed ] || { echo "still there:"; ls -R $installed; return 1; }
  says "'state': <1.0>" || return        # the loaded one goes on
  kill -TERM "$clip"
  until_true 20 eval "! bash '$here/check.sh' --any" || { echo "Clip does not end"; return 1; }
  sleep 2
  says "'state': <1.0>"
}

scenario() {                 # scenario <name> <command>
  if "$2"; then echo "PASS: $1"; else echo "FAIL: $1"; tail -n 20 "$HOME/clip.log" 2>/dev/null; exit 1; fi
}
trap '[ -z "$offering" ] || kill "$offering" 2>/dev/null' EXIT
case ${1-} in
  records) records ;;
  whole)
    folder=$2 version=$3
    scenario "Installed extension records a copy" records
    scenario "Update beside a running GNOME" updated
    # Root says how this one ended, because it goes on after the end of this Shell.
    removed ;;
  loads) until_true 10 is_active; says "'state': <1.0>" "'path': <'$installed'>" "'version-name': <'$2'>" ;;
  gone) [ "$(ask_shell GetExtensionInfo)" = "(@a{sv} {},)" ] || { echo "the Shell knows an extension"; ask_shell GetExtensionInfo; exit 1; } ;;
  *) echo "unknown: ${1-}" >&2; exit 64 ;;
esac || exit
# GNOME Shell 48 can crash by itself when it is ended in its first second (3 of 14, without any extension; after 3 s 0 of 14).
sleep 3
