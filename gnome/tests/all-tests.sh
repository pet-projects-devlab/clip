#!/usr/bin/env bash
# The tests in gjs, inside the session of run-shell.sh: all, or those with these names. Those without a Shell run beside
# the others, each file on a bus of its own.
set -uo pipefail
cd "$(dirname "$0")" || exit
rc=0 pids=() logs=()
for file in *_test.js; do
  names=()
  for name; do grep -qF "test('$name'," "$file" && names+=("$name"); done
  [ $# = 0 ] || [ ${#names[@]} -gt 0 ] || continue
  if [ "$file" = shell_test.js ]; then
    shell_names=(gjs -m "$file" ${names[@]+"${names[@]}"})
    continue
  fi
  log=$CLIP_SHELL_HOME/$file.log
  folder=$CLIP_SHELL_HOME/${file%.js}
  mkdir -pm 700 "$folder"
  XDG_RUNTIME_DIR=$folder dbus-run-session -- gjs -m "$file" ${names[@]+"${names[@]}"} > "$log" 2>&1 &
  pids+=($!) logs+=("$log")
done
for i in "${!pids[@]}"; do wait "${pids[i]}" || rc=1; cat "${logs[i]}"; done
# These alone, because some measure the time.
[ -z "${shell_names+x}" ] || "${shell_names[@]}" || rc=1
for name; do grep -qF "test('$name'," -- *_test.js || { echo "No such test: $name" >&2; rc=1; }; done
exit $rc
