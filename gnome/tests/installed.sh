#!/usr/bin/env bash
# installed.sh CMAKE FOLDER: what an installation from this build folder contains.
set -euo pipefail
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
DESTDIR=$root "$1" --install "$2" --prefix /usr >/dev/null
cd "$root/usr/share/gnome-shell/extensions/clip@devlab.by"
source=$(dirname "$0")/../extension
expected=$( (cd "$source" && ls -- *.js; echo COPYING; echo metadata.json) | sort)
[ "$(find . -type f -printf '%P\n' | sort)" = "$expected" ] || { echo "wrong files:"; ls -R; exit 1; }
for file in *.js; do
  [ "$(head -n 1 "$file")" = "// SPDX-License-Identifier: GPL-2.0-or-later" ] || { echo "no licence notice in $file"; exit 1; }
done
grep -q '"uuid": "clip@devlab.by"' metadata.json
! grep '@[A-Z_]*@' metadata.json
