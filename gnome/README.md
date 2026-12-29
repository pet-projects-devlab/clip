# Clip's extension for GNOME: what a new GNOME release needs

GNOME loads the extension only if `extension/metadata.json.in` names the first number of its version. Until then Clip records nothing there; the package stays installable, and Clip says what is missing.

## When

GNOME brings a version each March and September. Arch, Manjaro and Tumbleweed get it within weeks, Fedora, Ubuntu and Debian with their next release. `tools/package.sh --still-fits` names a system whose GNOME is not in the list. Run it before each release of Clip and in the middle of March and September.

## Steps

1. Add the number of the version in `extension/metadata.json.in` and, for the tests, in `tests/helper/metadata.json`; nowhere else, because script, READMEs and messages take it from the first. Take out a version that no supported system has any more.
2. Make an image with the new GNOME: copy one of `tools/shell-*.Containerfile` to `tools/shell-<name>.Containerfile`. Then `tools/remote-test.sh --shell <name> --full`.
3. Read GNOME's guide for porting extensions to this version (gjs.guide, "Port Extensions to GNOME Shell <version>"), and compare what `extension/extension.js` and `extension/desktop.js` call of the Shell and of Mutter.
4. If a call had to be changed: a session on a real desktop, because the tests run without a screen.
5. Raise the version in the top `CMakeLists.txt`; `tools/package.sh all`, then `tools/package.sh --folder`.
6. Tell the GNOME users: install the new Clip with `sh install.sh`, log out and log in again.

A new build of the package alone (`--revision`) helps only with a new Qt, not with a new GNOME.

## The running extension stays the old one

After an update GNOME goes on with the loaded extension until the next login. So `INTERFACE_NUMBER` in `extension/channel.js` is raised only if there is no other way: recording and pasting then stop until that login.

## Licence

This folder is under the GNU General Public License, version 2 or later (`extension/COPYING`), as GNOME requires; the rest of Clip is not.
