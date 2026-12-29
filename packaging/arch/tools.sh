# For packaging/check.sh: what Manjaro and Arch have instead of the other systems' commands.
pacman() { command pacman --noconfirm "$@"; }
prepare() { pacman -Syu; }
install_bare() { pacman -U "$1"; }           # there are no recommended packages
update_to() { pacman -U "$1"; }
install_desktop() { pacman -S --needed kwin wl-clipboard sqlite dbus util-linux shadow; }
install_gnome() { pacman -S --needed gnome-shell xorg-xwayland gjs dbus sqlite glib2 util-linux shadow; }
gnome_version() { command pacman -Q gnome-shell | sed 's/^gnome-shell //; s/^[0-9]*://'; }
remove_clip() { pacman -R clip; }
list_files() { command pacman -Qlq clip; }
own_files() { printf '/usr/share/licenses/clip/%s\n' LICENSE NOTICE LGPL-2.1-or-later.txt; }
requirements() { LC_ALL=C command pacman -Qi clip | sed -n 's/^Depends On *: //p' | tr -s ' ' '\n'; }
installed_version() { command pacman -Q clip | sed 's/^clip //; s/-.*//'; }
licence_name() { LC_ALL=C command pacman -Qi clip | sed -n 's/^Licenses *: //p' | sed 's/  */ /g; s/ $//'; }
licence_text() { cat /usr/share/licenses/clip/LICENSE; }
parts_notice() { cat /usr/share/licenses/clip/NOTICE; }
parts_text() { cat /usr/share/licenses/clip/LGPL-2.1-or-later.txt; }
