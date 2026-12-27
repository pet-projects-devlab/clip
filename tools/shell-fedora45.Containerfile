# GNOME Shell 51 for the tests of Clip's extension: Fedora 45 with its own packages only.
# Without the repository of openh264, whose server often does not answer; nothing here needs it.
FROM registry.fedoraproject.org/fedora:45
RUN dnf install -y --setopt=install_weak_deps=False --setopt=fastestmirror=True --setopt=max_parallel_downloads=10 --disablerepo=fedora-cisco-openh264 gnome-shell xorg-x11-server-Xwayland xclip dbus-daemon gjs gtk4 glib2 mesa-dri-drivers \
      procps-ng \
 && dnf clean all
ENV LANG=C.UTF-8
