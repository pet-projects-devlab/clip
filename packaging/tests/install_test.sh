#!/usr/bin/env bash
# install_test.sh "<test name>": the script of the folder on made-up systems, with stand-ins for their package managers.
# Nothing outside a temporary folder is touched, and no real package manager can be found.
set -uo pipefail
script=$(cd "$(dirname "$0")/../folder" && pwd)/install.sh
root=$(mktemp -d); trap 'chmod -R u+w "$root"; rm -rf "$root"' EXIT
folder="$root/Папка с Clip"; bin=$root/bin
mkdir "$folder" "$bin"
for tool in sh cat mkdir dirname grep head sed sha256sum sort tail tr cut; do ln -s "$(type -P $tool)" "$bin/"; done
extension=$root/extension      # where the package puts it

stand_in() { printf '#!%s\n%s\n' "$(command -v sh)" "$2" > "$bin/$1"; chmod +x "$bin/$1"; }
stand_in uname 'echo "${MACHINE:-x86_64}"'
stand_in id 'echo "${USER_NUMBER:-1000}"'
stand_in sudo 'echo "sudo" >> "$LOG"; exec "$@"'
stand_in su '[ "$1 $2" = "- -c" ] && echo "su" >> "$LOG" && exec sh -c "$3"'
# What is installed is the file $INSTALLED. Each manager notes its call; the last word is the package.
stand_in dpkg-query '[ -s "$INSTALLED" ] && printf "installed %s" "$(cat "$INSTALLED")"'
stand_in rpm 'if [ -s "$INSTALLED" ]; then cat "$INSTALLED"; else echo "package is not installed"; exit 1; fi'
manager='for last; do :; done
printf "%s" "MANAGER" >> "$LOG"; for word; do printf "|%s" "$word" >> "$LOG"; done; echo >> "$LOG"
[ -z "${REFUSES-}" ] || exit 1
[ -r "$last" ] || exit 1
echo "${last##*/}" | sed "s/^clip[-_]//; s/_amd64.deb$//; s/.x86_64.rpm$//; s/-x86_64.*//; s/-arch.pkg.*//" > "$INSTALLED"
mkdir -p "$CLIP_EXTENSION"'
for name in apt-get dnf zypper; do stand_in $name "${manager/MANAGER/$name}"; done
stand_in pacman 'case $1 in -Q) [ -s "$INSTALLED" ] && echo "clip $(cat "$INSTALLED")"; exit ;; esac
'"${manager/MANAGER/pacman}"

# Only if $SHELL_SAYS is set there is a GNOME Shell.
shell='case $SHELL_SAYS in error) exit 1 ;; nothing) ;; *) echo "$SHELL_SAYS" ;; esac'

failed=0
fail() { echo "FAILED: $*"; echo "--- it said:"; cat "$root/said"; echo "--- calls:"; cat "$LOG"; failed=1; }
package() { echo "package $1" > "$folder/$1"; }      # a package file of the folder
sums() { (cd "$folder" && sha256sum clip* > SHA256SUMS); }
all_packages() {
  rm -f "$folder"/clip*
  local v=${1:-0.9.0}
  for file in "clip_$v-1+debian13_amd64.deb" "clip_$v-1+ubuntu26.04_amd64.deb" "clip-$v-1.fc45.x86_64.rpm" \
    "clip-$v-1.leap16.0.x86_64.rpm" "clip-$v-1.leap16.1.x86_64.rpm" "clip-$v-1.tw.x86_64.rpm" "clip-$v-1-x86_64.pkg.tar.zst"; do package "$file"; done
  sums
}
system() { { echo "ID=$1"; [ -z "${2-}" ] || echo "VERSION_ID=\"$2\""; echo "PRETTY_NAME=\"${3:-$1 ${2-}}\""; } > "$root/os-release"; }
# run <answers> <arguments...>: the script as a user calls it; settings come from the environment
run() {
  local answers=$1; shift
  : > "$LOG"
  rm -f "$bin/gnome-shell"
  [ -z "${SHELL_SAYS-}" ] || stand_in gnome-shell "$shell"
  printf '%s' "$answers" | env -i PATH="$bin" LANG="${SAYS:-en_US.UTF-8}" LOG="$LOG" INSTALLED="$INSTALLED" \
    CLIP_OS_RELEASE="$root/os-release" CLIP_EXTENSION="$extension" ${SHELL_SAYS:+SHELL_SAYS="$SHELL_SAYS"} ${MACHINE:+MACHINE=$MACHINE} ${USER_NUMBER:+USER_NUMBER=$USER_NUMBER} ${REFUSES:+REFUSES=1} \
    ${DESKTOP:+XDG_CURRENT_DESKTOP=$DESKTOP} ${SESSION:+XDG_SESSION_TYPE=$SESSION} sh "$folder/install.sh" "$@" > "$root/said" 2>&1
  code=$?
}
LOG=$root/log INSTALLED=$root/installed; : > "$LOG"; : > "$INSTALLED"
says() { grep -qF -- "$1" "$root/said" || fail "it does not say: $1"; }
says_not() { ! grep -qF -- "$1" "$root/said" || fail "it says: $1"; }
called() { [ "$(cat "$LOG")" = "$1" ] || fail "not called like this: $1"; }
succeeded() { [ $code = 0 ] || fail "code $code"; }
refused() { [ $code != 0 ] || fail "it did not refuse"; [ ! -s "$LOG" ] || fail "something was called"; }

sed 's/@GNOME@/48, 50, 51/' "$script" > "$folder/install.sh" || exit 1
all_packages
case ${1-} in
  "Install and update with one command")
    while read -r id release file command; do
      system "$id" "${release/-/}"; : > "$INSTALLED"
      run ""; succeeded; called "sudo
${command//FILE/$folder/$file}"
      says "Clip 0.9.0"; says "menu"; says "${command%%|*}"
      echo "$(sed 's/0\.9\.0/0.8.0/' "$INSTALLED")" > "$INSTALLED"
      run ""; succeeded; says "0.8.0"; says "windows of Clip are closed"
    done <<'S'
debian 13 clip_0.9.0-1+debian13_amd64.deb apt-get|install|FILE
ubuntu 26.04 clip_0.9.0-1+ubuntu26.04_amd64.deb apt-get|install|FILE
fedora 45 clip-0.9.0-1.fc45.x86_64.rpm dnf|install|FILE
opensuse-leap 16.0 clip-0.9.0-1.leap16.0.x86_64.rpm zypper|install|--allow-unsigned-rpm|FILE
opensuse-leap 16.1 clip-0.9.0-1.leap16.1.x86_64.rpm zypper|install|--allow-unsigned-rpm|FILE
opensuse-tumbleweed 20261228 clip-0.9.0-1.tw.x86_64.rpm zypper|install|--allow-unsigned-rpm|FILE
manjaro - clip-0.9.0-1-x86_64.pkg.tar.zst pacman|-U|FILE
arch - clip-0.9.0-1-x86_64.pkg.tar.zst pacman|-U|FILE
S
    # A package of its own for Arch, in case the common one does not fit there.
    package clip-0.9.0-1-arch.pkg.tar.zst; sums
    system arch; : > "$INSTALLED"; run ""; called "sudo
pacman|-U|$folder/clip-0.9.0-1-arch.pkg.tar.zst"
    system manjaro; : > "$INSTALLED"; run ""; called "sudo
pacman|-U|$folder/clip-0.9.0-1-x86_64.pkg.tar.zst"
    # From a place where nothing can be written, as root, and without sudo.
    system debian 13
    chmod a-w "$folder" "$folder"/*; : > "$INSTALLED"
    run ""; succeeded
    : > "$INSTALLED"; USER_NUMBER=0 run ""; succeeded; called "apt-get|install|$folder/clip_0.9.0-1+debian13_amd64.deb"
    rm "$bin/sudo"
    : > "$INSTALLED"; run ""; succeeded; called "su
apt-get|install|$folder/clip_0.9.0-1+debian13_amd64.deb"
    run ""; succeeded; says "already"; called ""
    # The package manager gives up, or the user says no to it.
    : > "$INSTALLED"; REFUSES=1 run ""; [ $code != 0 ] || fail "it hides that nothing was installed"; says "was not installed"
    SAYS=ru_RU.UTF-8 REFUSES=1 run ""; says "не установлен" ;;

  "System without a package")
    says_what_is_there() {
      local system
      for system in "Debian 13" "Ubuntu 26.04" "Fedora 45" "openSUSE Leap 16.0" "openSUSE Leap 16.1" "openSUSE Tumbleweed" "Manjaro, Arch"; do says "$system"; done
    }
    while read -r id release name; do
      system "$id" "${release/-/}" "$name"
      run "y" --yes; refused; says "$name"; says_what_is_there
      SAYS=ru_RU.UTF-8 run ""; refused; says "$name"; says "Пакета для этой системы здесь нет"; says_what_is_there
    done <<'S'
linuxmint 22 Linux Mint 22
neon 24.04 KDE neon
debian 12 Debian GNU/Linux 12
debian - Debian GNU/Linux forky/sid
ubuntu 25.10 Ubuntu 25.10
fedora 46 Fedora Linux 46
opensuse-leap 15.6 openSUSE Leap 15.6
S
    system debian 13; MACHINE=aarch64 run "" --yes; refused; says "aarch64"
    rm "$root/os-release"; run "" --yes; refused
    system debian 13; run "" --what; refused ;;

  "Damaged package file")
    system fedora 45
    echo x >> "$folder/clip-0.9.0-1.fc45.x86_64.rpm"
    run "" --yes; refused; says "Copy the whole folder again"
    SAYS=ru_RU.UTF-8 run "" --yes; refused; says "Скопируйте всю папку ещё раз"
    all_packages; sed -i '/fc45/d' "$folder/SHA256SUMS"; run "" --yes; refused
    rm "$folder/SHA256SUMS"; run "" --yes; refused
    all_packages; run "" --yes; succeeded; called "sudo
dnf|-y|install|$folder/clip-0.9.0-1.fc45.x86_64.rpm" ;;

  "Steps left on GNOME")
    system ubuntu 26.04
    export SHELL_SAYS="GNOME Shell 50.1" DESKTOP=ubuntu:GNOME SESSION=wayland
    steps_english='Two steps are left on GNOME: log out and log in again, then open Clip and press "Turn on the extension".'
    steps_russian="В GNOME осталось два шага: выйдите из системы и войдите снова, затем откройте Clip и нажмите «Включить расширение»."
    next_login="On GNOME the new version of the extension works from the next login on."
    run ""; succeeded; says "$steps_english"; says_not "yes/no"; says_not "$next_login"
    : > "$INSTALLED"; rm -r "$extension"; SAYS=ru_RU.UTF-8 run ""; succeeded; says "$steps_russian"; says_not "да/нет"
    # Later, from the folder of a newer version.
    echo 0.8.0-1+ubuntu26.04 > "$INSTALLED"
    run ""; succeeded; says "$next_login"; says_not "Two steps"
    echo 0.8.0-1+ubuntu26.04 > "$INSTALLED"
    SAYS=ru_RU.UTF-8 run ""; succeeded; says "В GNOME новая версия расширения начнёт работать после следующего входа в систему."
    # An installed Clip without the extension, as 0.9.0 was.
    echo 0.8.0-1+ubuntu26.04 > "$INSTALLED"; rm -r "$extension"
    run ""; succeeded; says "$steps_english"
    # GNOME beside KDE, and over SSH or with sudo, where nothing of a session is known; without a version it is not judged.
    : > "$INSTALLED"; rm -r "$extension"; DESKTOP=KDE run ""; succeeded; says "$steps_english"
    : > "$INSTALLED"; rm -r "$extension"; DESKTOP= SESSION= USER_NUMBER=0 run ""; succeeded; says "$steps_english"
    : > "$INSTALLED"; rm -r "$extension"; SHELL_SAYS=nothing run ""; succeeded; says "$steps_english"
    : > "$INSTALLED"; rm -r "$extension"; SHELL_SAYS="GNOME Shell 5" DESKTOP=KDE run ""; succeeded; says_not "$steps_english"
    # No GNOME.
    : > "$INSTALLED"; rm -r "$extension"; SHELL_SAYS= DESKTOP=KDE run ""; succeeded; says_not GNOME
    # What the package manager refuses leaves no steps.
    : > "$INSTALLED"; REFUSES=1 run ""; [ $code != 0 ] || fail "it hides that nothing was installed"; says_not "$steps_english" ;;

  "GNOME version unknown to the extension")
    system ubuntu 26.04
    export DESKTOP=ubuntu:GNOME SESSION=wayland
    for SHELL_SAYS in "GNOME Shell 52.0" "GNOME Shell 52.beta" "GNOME Shell 5" "GNOME Shell 49.2"; do
      export SHELL_SAYS; version=${SHELL_SAYS##* } version=${version%%.*}
      : > "$INSTALLED"; rm -rf "$extension"
      run "n
"; refused; says "This version of Clip does not support GNOME $version, only GNOME 48, 50, 51. Clip will record nothing here. Install all the same?"
      run "y
"; succeeded; called "sudo
apt-get|install|$folder/clip_0.9.0-1+ubuntu26.04_amd64.deb"
      says "On GNOME $version Clip records nothing until there is a version of Clip that supports it."; says_not "Turn on the extension"
    done
    : > "$INSTALLED"; SAYS=ru_RU.UTF-8 run "нет
"; refused
    says "Эта версия Clip не поддерживает GNOME 49, поддерживаются GNOME 48, 50, 51. Здесь Clip не будет ничего записывать. Установить всё равно?"
    SAYS=ru_RU.UTF-8 run "да
"; succeeded; says "В GNOME 49 Clip ничего не записывает, пока нет версии Clip с его поддержкой."; says_not "Включить расширение"
    : > "$INSTALLED"; run "" --yes; succeeded; says "On GNOME 49 Clip records nothing"
    # From KDE, on X11 and over SSH it does not ask, but says it.
    : > "$INSTALLED"; DESKTOP=KDE run ""; succeeded; says_not "yes/no"; says "On GNOME 49 Clip records nothing"
    : > "$INSTALLED"; SESSION=x11 run ""; succeeded; says_not "yes/no"
    : > "$INSTALLED"; DESKTOP= SESSION= run ""; succeeded; says_not "yes/no"; says "On GNOME 49 Clip records nothing"
    # Without a version there is nothing to ask.
    for SHELL_SAYS in nothing error "" "Something else 49"; do : > "$INSTALLED"; run ""; succeeded; says_not "yes/no"; done ;;

  "Nobody answers")
    nobody() {               # at whatever the script asks now
      run ""; refused; says "There is no answer, so nothing was installed. To install without questions: sh install.sh --yes"
      SAYS=ru_RU.UTF-8 run ""; refused
      says "Ответа нет, поэтому ничего не установлено. Чтобы установить без вопросов: sh install.sh --yes"
      run "" --yes; succeeded
    }
    system ubuntu 26.04
    SHELL_SAYS="GNOME Shell 49.2" DESKTOP=ubuntu:GNOME SESSION=wayland nobody
    echo 0.10.0-1+ubuntu26.04 > "$INSTALLED"
    nobody
    # An answer without the end of its line is one.
    : > "$INSTALLED"; SHELL_SAYS="GNOME Shell 49.2" DESKTOP=ubuntu:GNOME SESSION=wayland run "y"; succeeded ;;

  "Older than the installed version")
    while read -r id release newer command; do
      system "$id" "${release/-/}"; echo "$newer" > "$INSTALLED"
      run "n
"; refused; says "$newer"; says "0.9.0"
      run ""; refused
      run "y
"; succeeded; called "sudo
${command//FILE/$folder}"
    done <<'S'
debian 13 0.10.0-1+debian13 apt-get|--allow-downgrades|install|FILE/clip_0.9.0-1+debian13_amd64.deb
fedora 45 0.10.0-1.fc45 dnf|downgrade|FILE/clip-0.9.0-1.fc45.x86_64.rpm
opensuse-leap 16.1 0.10.0-1.leap16.1 zypper|install|--allow-unsigned-rpm|--oldpackage|FILE/clip-0.9.0-1.leap16.1.x86_64.rpm
manjaro - 0.10.0-1 pacman|-U|FILE/clip-0.9.0-1-x86_64.pkg.tar.zst
S
    ;;
  "README is short")
    # What one needs before Clip runs, and the way to the rest.
    readme() {               # readme <language> <needed...> -- <limits that only the help has...>
      tr -s ' \n' ' ' < "$(dirname "$script")/README-$1.txt.in" > "$root/said"; shift
      while [ "$1" != -- ]; do says "$1"; shift; done
      shift
      for word; do says_not "$word"; done
    }
    readme ru "GNOME @GNOME@" "выйдите из системы и войдите снова, затем откройте Clip и нажмите «Включить расширение»" \
      "не установите новую версию Clip" "История не зашифрована" "если его пометила программа или если он скопирован в исключённой программе" "семь известных менеджеров паролей исключены с самого начала" \
      "поставьте Clip на паузу" "Всё остальное есть в справке: откройте Clip и нажмите F1." \
      -- "МБ" "X11" "10 секунд" "Qt" "только путь"
    readme en "GNOME @GNOME@" "log out and log in again, then open Clip and press \"Turn on the extension\"" \
      "installed a new version of Clip" "The history is not encrypted" "if the program has marked it or if it is copied in an excluded program" "seven known password managers are excluded from the start" \
      "pause Clip" "Everything else is in the help: open Clip and press F1." \
      -- "MB" "X11" "10 seconds" "Qt" "only the path" ;;

  *) echo "no such test: ${1-}"; exit 1 ;;
esac
exit $failed
