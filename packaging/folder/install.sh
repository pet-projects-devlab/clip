#!/bin/sh
# Installs or updates Clip from this folder with the package manager of the system.
#   sh install.sh          asks where there is something to decide
#   sh install.sh --yes    answers every question with yes, also those of the package manager
# Exit codes: 0 Clip of this folder is installed, 1 it is not, 64 wrong call.

case ${LC_ALL:-${LC_MESSAGES:-${LANG-}}} in ru*) russian=1 ;; *) russian= ;; esac
say() { if [ -n "$russian" ]; then printf '%s\n' "$1"; else printf '%s\n' "$2"; fi; }     # say <Russian> <English>
refuse() { say "$@" >&2; exit 1; }

yes=
case "$#$*" in
  0) ;;
  1--yes) yes=1 ;;
  *) say "Вызов: sh install.sh [--yes]" "Usage: sh install.sh [--yes]" >&2; exit 64 ;;
esac

ask() {                      # ask <text>: 0 for a yes and for --yes, 1 for anything else
  [ -z "$yes" ] || return 0
  if [ -n "$russian" ]; then printf '%s [да/нет] ' "$1"; else printf '%s [yes/no] ' "$1"; fi
  answer=
  if ! read -r answer && [ -z "$answer" ]; then
    echo
    refuse "Ответа нет, поэтому ничего не установлено. Чтобы установить без вопросов: sh install.sh --yes" \
      "There is no answer, so nothing was installed. To install without questions: sh install.sh --yes"
  fi
  case $answer in да | Да | ДА | д | Д | yes | Yes | YES | y | Y) return 0 ;; *) return 1 ;; esac
}

# GNOME: which one is here, and does the extension of this package name it?
supported="@GNOME@"
has_gnome= gnome=            # gnome: the first number of its version, or nothing if it does not say
if command -v gnome-shell >/dev/null 2>&1; then
  has_gnome=1
  gnome=$(gnome-shell --version 2>/dev/null | sed -n 's/^GNOME Shell \([0-9][0-9]*\).*/\1/p')
fi
is_unsupported() { case ", $supported," in *", ${gnome:-none},"*) return 1 ;; esac; [ -n "$gnome" ]; }
ask_gnome() {
  case ${XDG_CURRENT_DESKTOP-}/${XDG_SESSION_TYPE-} in *GNOME*/wayland) ;; *) return 0 ;; esac
  is_unsupported || return 0
  if [ -n "$russian" ]; then
    ask "Эта версия Clip не поддерживает GNOME $gnome, поддерживаются GNOME $supported. Здесь Clip не будет ничего записывать. Установить всё равно?"
  else
    ask "This version of Clip does not support GNOME $gnome, only GNOME $supported. Clip will record nothing here. Install all the same?"
  fi
}
extension=${CLIP_EXTENSION:-/usr/share/gnome-shell/extensions/clip@devlab.by}     # the tests name another one
had_extension=; [ ! -e "$extension" ] || had_extension=1
what_is_left() {             # after the installation, also from KDE beside GNOME and without a session
  [ -n "$has_gnome" ] || return 0
  if is_unsupported; then
    say "В GNOME $gnome Clip ничего не записывает, пока нет версии Clip с его поддержкой." \
      "On GNOME $gnome Clip records nothing until there is a version of Clip that supports it."
  elif [ -n "$had_extension" ]; then
    say "В GNOME новая версия расширения начнёт работать после следующего входа в систему." \
      "On GNOME the new version of the extension works from the next login on."
  else
    say "В GNOME осталось два шага: выйдите из системы и войдите снова, затем откройте Clip и нажмите «Включить расширение»." \
      "Two steps are left on GNOME: log out and log in again, then open Clip and press \"Turn on the extension\"."
  fi
}

folder=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd) || exit 1

# The system.
facts=${CLIP_OS_RELEASE:-/etc/os-release}     # the tests name another one
fact() { [ -r "$facts" ] && (. "$facts"; eval "printf '%s' \"\${$1-}\""); }
id=$(fact ID) release=$(fact VERSION_ID) name=$(fact PRETTY_NAME)

packages_here() {            # the systems for which there are packages, by the names of the files
  for file in "$folder"/clip*; do
    base=${file##*/}
    case $base in
      *+debian*_amd64.deb) base=${base##*+debian}; echo "Debian ${base%_amd64.deb}" ;;
      *+ubuntu*_amd64.deb) base=${base##*+ubuntu}; echo "Ubuntu ${base%_amd64.deb}" ;;
      *.fc*.x86_64.rpm) base=${base##*.fc}; echo "Fedora ${base%.x86_64.rpm}" ;;
      *.leap*.x86_64.rpm) base=${base##*.leap}; echo "openSUSE Leap ${base%.x86_64.rpm}" ;;
      *.tw.x86_64.rpm) echo "openSUSE Tumbleweed" ;;
      *-x86_64.pkg.tar.zst) echo "Manjaro, Arch" ;;
    esac
  done | {
    list=
    while read -r system; do list=${list:+$list, }$system; done
    printf '%s' "$list"
  }
}
no_package() {
  found=${name:-$id}
  say "Система: ${found:-неизвестна}, процессор: $machine. Пакета для этой системы здесь нет. Здесь есть пакеты для x86_64: $(packages_here)." \
    "System: ${found:-unknown}, processor: $machine. There is no package for this system here. There are packages for x86_64: $(packages_here)." >&2
  exit 1
}
newest() {                   # newest <file...>: the file of the highest version, if there is any
  for file; do [ ! -f "$file" ] || printf '%s\n' "$file"; done | sort -V | tail -n 1
}

machine=$(uname -m)
[ "$machine" = x86_64 ] || no_package
file=
case $id in
  debian | ubuntu) [ -z "$release" ] || file=$(newest "$folder"/clip*"+$id${release}_amd64.deb") ;;
  fedora) [ -z "$release" ] || file=$(newest "$folder"/clip*".fc$release.x86_64.rpm") ;;
  opensuse-leap) [ -z "$release" ] || file=$(newest "$folder"/clip*".leap$release.x86_64.rpm") ;;
  opensuse-tumbleweed) file=$(newest "$folder"/clip*.tw.x86_64.rpm) ;;
  arch) file=$(newest "$folder"/clip*-arch.pkg.tar.zst); [ -n "$file" ] || file=$(newest "$folder"/clip*-x86_64.pkg.tar.zst) ;;
  manjaro) file=$(newest "$folder"/clip*-x86_64.pkg.tar.zst) ;;
esac
[ -n "$file" ] || no_package

# The file.
base=${file##*/}
expected=$(while read -r sum listed; do [ "$listed" != "$base" ] || echo "$sum"; done 2>/dev/null < "$folder/SHA256SUMS")
actual=$(sha256sum < "$file") && actual=${actual%% *}
{ [ -n "$expected" ] && [ "$expected" = "$actual" ]; } ||
  refuse "Файл $base повреждён или скопирован не полностью. Скопируйте всю папку ещё раз. Ничего не изменено." \
    "The file $base is damaged or was not copied completely. Copy the whole folder again. Nothing was changed."

# The versions, as the package manager writes them.
version=${base#clip?}
version=${version%_amd64.deb}; version=${version%.x86_64.rpm}; version=${version%-x86_64.pkg.tar.zst}; version=${version%-arch.pkg.tar.zst}
installed_version() {
  case $id in
    debian | ubuntu) dpkg-query -W -f '${db:Status-Status} ${Version}' clip 2>/dev/null | sed -n 's/^installed //p' ;;
    fedora | opensuse-*) rpm -q --qf '%{VERSION}-%{RELEASE}\n' clip 2>/dev/null | grep -v ' ' ;;
    *) pacman -Q clip 2>/dev/null | cut -d' ' -f2 ;;
  esac
}
short() { printf '%s' "${1%%-*}"; }
installed=$(installed_version)
back=
if [ "$installed" = "$version" ]; then
  say "Clip $(short "$version") уже установлен." "Clip $(short "$version") is installed already."
  exit 0
elif [ -n "$installed" ] && [ "$(printf '%s\n%s\n' "$installed" "$version" | sort -V | tail -n 1)" = "$installed" ]; then
  back=1
  say "Установлен Clip $installed, а в этой папке более старая версия $version." \
    "Clip $installed is installed, and this folder has the older version $version."
  if [ -n "$russian" ]; then ask "Вернуться к $version?"; else ask "Go back to $version?"; fi ||
    refuse "Ничего не изменено." "Nothing was changed."
fi

ask_gnome || refuse "Ничего не изменено." "Nothing was changed."

# The command.
case $id in
  debian | ubuntu) set -- apt-get ${yes:+-y} ${back:+--allow-downgrades} install "$file" ;;
  fedora) if [ -n "$back" ]; then set -- dnf ${yes:+-y} downgrade "$file"; else set -- dnf ${yes:+-y} install "$file"; fi ;;
  # The packages are not signed; zypper is told so for this one file.
  opensuse-*) set -- zypper ${yes:+--non-interactive} install --allow-unsigned-rpm ${back:+--oldpackage} "$file" ;;
  *) set -- pacman ${yes:+--noconfirm} -U "$file" ;;
esac
quoted() {                   # quoted <word...>: as one would type them in a shell
  line=
  for word; do
    case $word in
      *[!A-Za-z0-9_./+=:-]*) word="'$(printf '%s' "$word" | sed "s/'/'\\\\''/g")'" ;;
    esac
    line="${line:+$line }$word"
  done
  printf '%s' "$line"
}
if [ "$(id -u)" != 0 ]; then
  if command -v sudo >/dev/null 2>&1; then set -- sudo "$@"
  else set -- su - -c "$(quoted "$@")"; fi
fi
say "Команда: $(quoted "$@")" "Command: $(quoted "$@")"
"$@"

[ "$(installed_version)" = "$version" ] ||
  refuse "Clip $(short "$version") не установлен: выше написано, что сообщил менеджер пакетов." \
    "Clip $(short "$version") was not installed: see above what the package manager said."
if [ -n "$installed" ]; then
  say "Готово: Clip $(short "$version") вместо $(short "$installed"). Если Clip запущен, он перейдёт на эту версию сам, когда окна Clip закрыты, самое позднее при следующем входе в систему." \
    "Done: Clip $(short "$version") instead of $(short "$installed"). If Clip is running, it changes to this version by itself when the windows of Clip are closed, at the latest at your next login."
else
  say "Готово: Clip $(short "$version") установлен. Запустите Clip из меню программ или войдите в систему заново." \
    "Done: Clip $(short "$version") is installed. Start Clip from the menu of programs, or log in again."
fi
what_is_left
