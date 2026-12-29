# For packaging/check.sh: what Fedora and openSUSE have instead of the other systems' commands.
. /etc/os-release
case $ID in
  fedora)
    # The repository of openh264 is on a server of another company that often does not answer.
    dnf() { command dnf -y --setopt=keepcache=True "$@"; }
    prepare() {
      # As an override, so that it holds for install.sh too, wherever Fedora keeps the file of the repository.
      mkdir -p /etc/dnf/repos.override.d &&
        printf '[fedora-cisco-openh264]\nenabled=0\n' > /etc/dnf/repos.override.d/50-clip-check.repo || return
      if dnf repo list --enabled | grep openh264; then echo "the repository of openh264 is still on"; return 1; fi
      dnf --refresh upgrade
    }
    remove_clip() { dnf remove clip; }
    install_bare() { dnf install --setopt=install_weak_deps=False "$1"; }        # without recommended packages
    update_to() { install_bare "$1"; }
    install_desktop() { dnf install --setopt=install_weak_deps=False kwin wl-clipboard sqlite dbus-daemon util-linux shadow-utils; }
    install_gnome() { dnf install --setopt=install_weak_deps=False gnome-shell xorg-x11-server-Xwayland gjs mesa-dri-drivers dbus-daemon sqlite glib2 util-linux shadow-utils; }
    ;;
  *)
    zypper() { command zypper --non-interactive "$@"; }
    prepare() {
      # As on Fedora: that repository is on a server that often refuses.
      local repository
      for repository in $(sed -n 's/^\[\(.*openh264.*\)\]$/\1/p' /etc/zypp/repos.d/*.repo); do zypper modifyrepo --disable "$repository" || return; done
      zypper modifyrepo --keep-packages --all && zypper refresh || return
      case $ID in *tumbleweed) zypper dist-upgrade --no-recommends ;; *) zypper update --no-recommends ;; esac
    }
    install_bare() { zypper install --no-recommends --allow-unsigned-rpm "$1"; }
    update_to() { install_bare "$1"; }
    remove_clip() { zypper remove clip; }
    install_desktop() { zypper install --no-recommends kwin6 wl-clipboard sqlite3 dbus-1-daemon util-linux shadow; }
    # The fonts are only recommended there, and GNOME Shell crashes at its start when the system has none.
    # On Leap a script of gnome-session-wayland fails in a bare image. 107 says that everything is installed, but a script failed;
    # that is let through only here, not for the package of Clip.
    install_gnome() {
      zypper install --no-recommends gnome-shell dejavu-fonts xwayland gjs Mesa-dri dbus-1-daemon sqlite3 glib2-tools util-linux shadow ||
        { [ $? = 107 ] && rpm -q gnome-shell xwayland gjs; }
    }
    ;;
esac
gnome_version() { rpm -q --qf '%{VERSION}' gnome-shell; }
list_files() { rpm -ql clip; }
own_files() { printf '/usr/share/licenses/clip/%s\n' LICENSE NOTICE LGPL-2.1-or-later.txt; }
requirements() { rpm -q --requires clip; }
installed_version() { rpm -q --qf '%{VERSION}' clip; }
licence_name() { rpm -q --qf '%{LICENSE}' clip | sed 's/ AND / /g'; }
licence_text() { cat /usr/share/licenses/clip/LICENSE; }
parts_notice() { cat /usr/share/licenses/clip/NOTICE; }
parts_text() { cat /usr/share/licenses/clip/LGPL-2.1-or-later.txt; }
