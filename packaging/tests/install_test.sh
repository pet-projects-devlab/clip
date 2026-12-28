#!/usr/bin/env bash
# install_test.sh "<test name>": the script of the folder on made-up systems, with stand-ins for their package managers.
# Nothing outside a temporary folder is touched, and no real package manager can be found.
set -uo pipefail
script=$(cd "$(dirname "$0")/../folder" && pwd)/install.sh
root=$(mktemp -d); trap 'chmod -R u+w "$root"; rm -rf "$root"' EXIT
folder="$root/Папка с Clip"; bin=$root/bin
mkdir "$folder" "$bin"
for tool in sh cat dirname grep head sed sha256sum sort tail tr cut; do ln -s "$(type -P $tool)" "$bin/"; done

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
echo "${last##*/}" | sed "s/^clip[-_]//; s/_amd64.deb$//; s/.x86_64.rpm$//; s/-x86_64.*//; s/-arch.pkg.*//" > "$INSTALLED"'
for name in apt-get dnf zypper; do stand_in $name "${manager/MANAGER/$name}"; done
stand_in pacman 'case $1 in -Q) [ -s "$INSTALLED" ] && echo "clip $(cat "$INSTALLED")"; exit ;; esac
'"${manager/MANAGER/pacman}"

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
  printf '%s' "$answers" | env -i PATH="$bin" LANG="${SAYS:-en_US.UTF-8}" LOG="$LOG" INSTALLED="$INSTALLED" \
    CLIP_OS_RELEASE="$root/os-release" ${MACHINE:+MACHINE=$MACHINE} ${USER_NUMBER:+USER_NUMBER=$USER_NUMBER} ${REFUSES:+REFUSES=1} \
    ${DESKTOP:+XDG_CURRENT_DESKTOP=$DESKTOP} ${SESSION:+XDG_SESSION_TYPE=$SESSION} sh "$folder/install.sh" "$@" > "$root/said" 2>&1
  code=$?
}
LOG=$root/log INSTALLED=$root/installed; : > "$LOG"; : > "$INSTALLED"
says() { grep -qF -- "$1" "$root/said" || fail "it does not say: $1"; }
called() { [ "$(cat "$LOG")" = "$1" ] || fail "not called like this: $1"; }
succeeded() { [ $code = 0 ] || fail "code $code"; }
refused() { [ $code != 0 ] || fail "it did not refuse"; [ ! -s "$LOG" ] || fail "something was called"; }

cp "$script" "$folder/install.sh" || exit 1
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

  "GNOME is asked first")
    system ubuntu 26.04
    export DESKTOP=ubuntu:GNOME SESSION=wayland
    run "n
"; refused; says "does not record"
    run ""; refused; says "There is no answer, so nothing was installed. To install without questions: sh install.sh --yes"
    SAYS=ru_RU.UTF-8 run ""; refused
    says "Ответа нет, поэтому ничего не установлено. Чтобы установить без вопросов: sh install.sh --yes"
    run "y
"; succeeded; called "sudo
apt-get|install|$folder/clip_0.9.0-1+ubuntu26.04_amd64.deb"
    : > "$INSTALLED"; SAYS=ru_RU.UTF-8 run "да
"; succeeded; says "не записывает"
    : > "$INSTALLED"; run "" --yes; succeeded; called "sudo
apt-get|-y|install|$folder/clip_0.9.0-1+ubuntu26.04_amd64.deb"
    : > "$INSTALLED"; SESSION=x11 run ""; succeeded
    : > "$INSTALLED"; DESKTOP=KDE run ""; succeeded ;;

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
  *) echo "no such test: ${1-}"; exit 1 ;;
esac
exit $failed
