# For packaging/check.sh: what Debian and Ubuntu have instead of the other systems' commands.
export DEBIAN_FRONTEND=noninteractive
apt() { apt-get -y -o APT::Keep-Downloaded-Packages=true "$@"; }

prepare() {
  rm -f /etc/apt/apt.conf.d/docker-clean          # it throws away what was downloaded
  apt update && apt upgrade
}
install_bare() { apt install --no-install-recommends "$1"; }          # without recommended packages
update_to() { apt install --no-install-recommends "$1"; }
install_desktop() { apt install --no-install-recommends kwin-wayland wl-clipboard sqlite3 dbus-daemon util-linux; }
install_gnome() { apt install --no-install-recommends gnome-shell xwayland gjs dbus-daemon sqlite3 libglib2.0-bin util-linux; }
gnome_version() { dpkg-query -W -f '${Version}' gnome-shell | sed 's/^[0-9]*://'; }
remove_clip() { apt remove clip; }
list_files() { dpkg-query -L clip; }
own_files() { printf '%s\n' /usr/share/doc/clip/copyright /usr/share/doc/clip/changelog.Debian.gz; }
requirements() { dpkg-query -W -f '${Pre-Depends}, ${Depends}' clip | tr ',|' '\n\n' | sed 's/^ *//; /^$/d'; }
installed_version() { dpkg-query -W -f '${Version}' clip | sed 's/-.*//'; }
# Clip's own and that of KDE's interfaces, as elsewhere; Expat is Debian's name for MIT.
licence_name() { sed -n '/^Files: /,/^$/s/^License: //p' /usr/share/doc/clip/copyright | grep -vx Expat | paste -sd ' '; }
licence_text() { sed -n '/^License:/,$p' /usr/share/doc/clip/copyright | sed 's/^ //; s/^\.$//'; }
parts_notice() { sed -n '/^Files: app\/protocols/,/^$/p' /usr/share/doc/clip/copyright; }
parts_text() { cat "$(licence_text | grep -o '/usr/share/common-licenses/LGPL[^ ]*[0-9]')"; }
