#!/usr/bin/env bash
# Checks of pictures and files in a real desktop session.
# Built on session.sh, which says what the machine must be and how the build is made.
#   CLIP_SSH="<command that runs a command in the machine>" tools/live/previews.sh <step> [...]
#   prepare FILE    unpack the build of "session.sh build" into the machine, install the other programs, note the versions
#   open            files, folders and programs: what opens, comes to the front, and what is not started
#   show            "Show in folder": the file is selected, also when the file manager is already open
#   save            "Save as...": the desktop's dialog, its suggestions, replacing a file, the original bytes
#   network         a folder on a network drive that stops answering
#   scaling         pictures at 125 and 200 percent, light and dark, to look at
#   shots FOLDER    fetch the pictures and the results
# Every check prints one line: "ok" or "FAILED" and its name. Only invented data; never on somebody's own desktop.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
case ${1-} in
  prepare)
    [ $# = 2 ] || exit 64
    "$here/session.sh" prepare "$2" && "$here/session.sh" run "$here/previews.py" prepare ;;
  open | show | save | network | scaling) "$here/session.sh" run "$here/previews.py" "$@" ;;
  shots) "$here/session.sh" "$@" ;;
  *) sed -n '2,/^set /{/^#/p}' "$0" >&2; exit 64 ;;
esac
