#!/usr/bin/env bash
# The tests in gjs, inside the session of run-shell.sh: all, or those with these names.
set -uo pipefail
cd "$(dirname "$0")" || exit
rc=0
for file in *_test.js; do
  names=()
  for name; do grep -qF "test('$name'," "$file" && names+=("$name"); done
  [ $# = 0 ] || [ ${#names[@]} -gt 0 ] || continue
  gjs -m "$file" ${names[@]+"${names[@]}"} || rc=1
done
for name; do grep -qF "test('$name'," -- *_test.js || { echo "No such test: $name" >&2; rc=1; }; done
exit $rc
