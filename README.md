# Clip

**Website: [devlab.by/clip](https://devlab.by/clip)** · **Downloads: [Releases](https://github.com/pet-projects-devlab/clip/releases)** · **Licence: [MIT](LICENSE)**

Clip keeps what you copy on Linux: texts, links, pictures and files. It finds any of it again by words and pastes it into the
program you are working in. It works on KDE Plasma and on GNOME, in Russian and in English.

> [!IMPORTANT]
> **New to Clip? Read the illustrated guide: [clip-guide-ru.pdf](guide/clip-guide-ru.pdf)** (PDF, 17 pages, in Russian). It shows every step
> in the windows of Clip: installing it, the first start, the two steps on GNOME, pasting, the history and the settings, and what to do
> when something does not work.

## What it does

Press **Ctrl+Alt+V** in any program: a small window with your latest copies opens. Choose one with the arrow keys, or type a word of
it, and press **Enter**. The entry is pasted where the cursor was.

| Keys | Action |
|---|---|
| **Ctrl+Alt+V** | Quick paste: the small window over the program you are working in |
| **Ctrl+Alt+H** | The whole history: search, filters, preview |
| **Enter** | Paste the chosen entry |
| **Shift+Enter** | Paste it without fonts and colours |
| **Ctrl+C** | Only copy it |
| **Alt+1** … **Alt+9**, **Alt+0** | In the small window: paste one of the first ten entries in view |
| **Ctrl+P**, **Del**, **Ctrl+Z** | In the main window: pin, delete, bring back within ten seconds |
| **F1** | Help |

- The search goes through the whole history. Words can be in any order and incomplete.
- Entries can be filtered by kind, by time and by the program they were copied from.
- Pinned entries stand at the top and stay when old ones are deleted.
- The two combinations can be changed in the settings. Others can be added there: one that pauses recording and, except on GNOME, one
  that pastes the latest copy without formatting.
- Clip deletes nothing by itself. You can limit the history by age, number of entries and size, or clear a part of it.
- Theme, language, text size and density can be chosen. An icon near the clock shows whether Clip is recording.

Everything else is in the help: open Clip and press **F1**.

## Systems

For x86_64 processors:

| System | Desktop | Checked |
|---|---|---|
| Fedora 45 | KDE Plasma | by hand in real sessions |
| Debian 13 | KDE Plasma | by hand in real sessions |
| Ubuntu 26.04 | GNOME 50 | by hand in real sessions |
| openSUSE Leap 16.0 and 16.1, openSUSE Tumbleweed, Manjaro, Arch | KDE Plasma, GNOME | only automatically |

"Only automatically" means that the package was installed in a container of that system, where Clip recorded copies beside KWin and
beside GNOME Shell without a screen. The same holds for GNOME on Fedora and Debian and for Plasma on Ubuntu.

Clip works with GNOME 48, 50 and 51, on Wayland and on X11 where the system still has it. On other desktops it records only in X11
sessions.

## Installation

The same steps **with pictures**, also for the script and for GNOME, are in sections 1 to 3 of the
[illustrated guide](guide/clip-guide-ru.pdf) (PDF, in Russian).

Download the file for your system from [Releases](https://github.com/pet-projects-devlab/clip/releases) and install it from the
folder that holds it:

```bash
# Ubuntu 26.04
sudo apt install ./clip_0.10.0-1+ubuntu26.04_amd64.deb
# Debian 13
sudo apt install ./clip_0.10.0-1+debian13_amd64.deb
# Fedora 45
sudo dnf install ./clip-0.10.0-1.fc45.x86_64.rpm
# openSUSE Leap 16.0
sudo zypper install --allow-unsigned-rpm ./clip-0.10.0-1.leap16.0.x86_64.rpm
# openSUSE Leap 16.1
sudo zypper install --allow-unsigned-rpm ./clip-0.10.0-1.leap16.1.x86_64.rpm
# openSUSE Tumbleweed
sudo zypper install --allow-unsigned-rpm ./clip-0.10.0-1.tw.x86_64.rpm
# Manjaro, Arch
sudo pacman -U ./clip-0.10.0-1-x86_64.pkg.tar.zst
```

Then start Clip from the application menu, or log in again. From then on it starts together with the desktop.

### With the script

`install.sh` finds the right package, checks that it is complete, shows the command and runs it. Download it together with
`SHA256SUMS` and the package for your system (or all of them) into one folder, keep the names, and run there:

```bash
sh install.sh
```

### Two more steps on GNOME

GNOME does not let ordinary programs watch the clipboard, so Clip has an extension for GNOME Shell, which is in the package.
Without it nothing is recorded there.

1. Log out and log in again.
2. Open Clip and press **Turn on the extension**.

The icon near the clock needs one more extension, AppIndicator, which Ubuntu has already. Clip works without the icon too.

### Update

Install the new file the same way, or run `sh install.sh` in the folder with the new files. History and settings stay. A running Clip
changes to the new version by itself when its windows are closed and something has been copied in another program after the last
entry chosen in Clip, at the latest at the next login. On GNOME the new version of the extension works from the next login on.

After an update of GNOME to a version that Clip does not know yet, Clip records nothing until there is a new version of Clip. The
history stays.

### Removal

```bash
# Ubuntu, Debian
sudo apt purge clip
# Fedora
sudo dnf remove clip
# openSUSE
sudo zypper remove clip
# Manjaro, Arch
sudo pacman -R clip
```

History and settings stay. To delete them too, quit Clip in its menu and run this; it cannot be undone:

```bash
rm -r ~/.local/share/clip ~/.config/clip
```

## Privacy

- The history stays on your computer. Clip sends nothing to the internet.
- **The history is not encrypted.** Whoever can read your files can read it, for example the administrator of the computer.
- Kept out are copies that the password manager has marked as secret, and everything copied in the window of an excluded program. Excluded from the
  start are KeePassXC, KeePass, Bitwarden, 1Password, Enpass, Proton Pass and GNOME Secrets; you can add others.
- **Any other password looks like ordinary text and gets into the history**: from a mail, from notes, or copied through a password
  manager's browser extension. To be certain, pause recording before you copy.
- Of a copied file Clip keeps the path, not the file. Pictures are kept whole.
- Deleted entries are also erased from the history file, not only hidden. No program can promise that nothing is left: old data can remain on an SSD, in
  snapshots and in backups.
- `clip --check` prints whether Clip fits your system. It has no names, paths or copies in it, so you can add it to a report.

## Known limits

- Clip pastes only when it is certain of the window. Otherwise it copies the entry and names the keys to press. In xterm, urxvt and st it
  only copies.
- On GNOME, in programs that run through X11, a text can in rare cases reach another window if you change windows in the moment of
  pasting. Clip then says that this may have happened.
- On GNOME Clip cannot always see whether a program has taken a text; it then names the keys just in case.
- Copies larger than 64 MB are not recorded; Clip says so. Of a very long text the search covers the first million characters.
- What was copied before Clip started is recorded without the name of a program, also if that program is excluded.
- On KDE the first copy within ten seconds after the login can be missed.
- On KDE with Wayland an update of Qt can make the installed Clip lose the names of programs and pasting until there is a new package. Clip says so.

The help lists more of them.

## Architecture

- `core/`: the library for the history, an SQLite file with a full-text index: saving, search, limits, erasing. Qt Core only.
- `app/`: the program `clip`, one for each session, with all windows. Only it opens the history. The texts of the help are in `app/help/`.
- `recorder/`: the program `clip-recorder`. It reads the clipboard on KDE, X11 and GNOME and hands each copy to `clip`. If one of the two crashes, the other
  starts it again.
- `gnome/`: the extension for GNOME Shell, in JavaScript. It reports changes of the clipboard, holds the key combinations and presses the
  keys for pasting. [gnome/README.md](gnome/README.md) says what a new version of GNOME needs.
- `packaging/`: recipes and checks of the packages, and the script `install.sh`.

## Building from source

The packages from [Releases](https://github.com/pet-projects-devlab/clip/releases) are the recommended way. What you install from source is not
known to the package manager: you update and remove it yourself. Remove the package of Clip first, because both write the same
files.

1\. Install what the build needs:

```bash
# Ubuntu 26.04, Debian 13
sudo apt install git build-essential cmake ninja-build pkgconf qt6-base-dev qt6-svg-dev qt6-wayland extra-cmake-modules \
  libkf6guiaddons-dev libkf6windowsystem-dev libkf6globalaccel-dev liblayershellqtinterface-dev libxcb-xfixes0-dev \
  libxcb-keysyms1-dev libxcb-xtest0-dev libxcb-res0-dev libwayland-dev libsqlite3-dev
# Fedora 45
sudo dnf install git gcc-c++ cmake ninja-build 'cmake(Qt6Widgets)' 'cmake(Qt6DBus)' 'cmake(Qt6Network)' 'cmake(Qt6Svg)' \
  'cmake(KF6GuiAddons)' 'cmake(KF6WindowSystem)' 'cmake(KF6GlobalAccel)' 'cmake(LayerShellQt)' 'pkgconfig(sqlite3)' \
  'pkgconfig(wayland-client)' 'pkgconfig(xcb-keysyms)' 'pkgconfig(xcb-res)' 'pkgconfig(xcb-xfixes)' 'pkgconfig(xcb-xtest)'
# openSUSE Leap 16, Tumbleweed
sudo zypper install git gcc-c++ cmake ninja qt6-wayland 'cmake(Qt6Widgets)' 'cmake(Qt6DBus)' 'cmake(Qt6Network)' 'cmake(Qt6Svg)' \
  'cmake(KF6GuiAddons)' 'cmake(KF6WindowSystem)' 'cmake(KF6GlobalAccel)' 'cmake(LayerShellQt)' 'pkgconfig(sqlite3)' \
  'pkgconfig(wayland-client)' 'pkgconfig(xcb-keysyms)' 'pkgconfig(xcb-res)' 'pkgconfig(xcb-xfixes)' 'pkgconfig(xcb-xtest)'
# Manjaro, Arch (this also updates the system)
sudo pacman -Syu --needed git base-devel cmake ninja extra-cmake-modules qt6-base qt6-svg kguiaddons kwindowsystem kglobalaccel \
  layer-shell-qt libxcb xcb-util-keysyms wayland sqlite
```

2\. Build and install Clip:

```bash
git clone https://github.com/pet-projects-devlab/clip.git
cd clip
cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build
sudo cmake --install build
```

Keep the folder: the list of the installed files is in `build/install_manifest.txt`. On GNOME the [two more steps](#two-more-steps-on-gnome)
follow. After an update of Qt build Clip again.

To remove it, quit Clip and run in that folder:

```bash
sudo xargs rm -v < build/install_manifest.txt
```

## Development

Clip needs CMake 3.25, a C++20 compiler, Qt 6.8, KDE Frameworks 6.13, LayerShellQt 6.3, SQLite 3.46 and, for the tests, Catch2 3
or later. The tests start real window systems without a screen (KWin, Openbox, GNOME Shell);
[tools/remote-test.Containerfile](tools/remote-test.Containerfile) names everything they use on Debian 13. With these packages installed:

```bash
cmake --preset debug          # with checks of memory and undefined behaviour; "release" is the optimised build
cmake --build build/debug
```

`tools/remote-test.sh "<name of a test>"` builds and tests in a container on another computer, which needs podman, rsync and an SSH
login with a key: `CLIP_TEST_HOST=<user@host> tools/remote-test.sh "Deleted entries can be restored"`. With `--full` it runs all tests in both builds.
`tools/package.sh all` builds and checks the packages there. The comments at the top of the scripts say more.

## Licence

MIT, see [LICENSE](LICENSE). Two parts have others, as [NOTICE](NOTICE) says:

- The extension for GNOME Shell in `gnome/extension/`: GPL 2 or later ([text](gnome/extension/COPYING)).
- The descriptions of Wayland interfaces in `app/protocols/`, from which code is generated: those of KDE are under LGPL 2.1 or later
  ([text](LICENSES/LGPL-2.1-or-later.txt)), those in `app/protocols/wayland/` under MIT, with the copyright that each file names.
