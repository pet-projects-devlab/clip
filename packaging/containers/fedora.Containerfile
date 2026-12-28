# Builds the package for Fedora: the system's own packages only.
# Without the repository of openh264, whose server often does not answer; nothing here needs it.
ARG IMAGE
FROM $IMAGE
RUN dnf install -y --setopt=install_weak_deps=False --disablerepo=fedora-cisco-openh264 \
      rpm-build gcc-c++ cmake ninja-build ccache \
      'cmake(Qt6Widgets)' 'cmake(Qt6DBus)' 'cmake(Qt6Network)' 'cmake(Qt6Svg)' \
      'cmake(KF6GuiAddons)' 'cmake(KF6WindowSystem)' 'cmake(KF6GlobalAccel)' 'cmake(LayerShellQt)' 'cmake(Catch2)' \
      'pkgconfig(sqlite3)' 'pkgconfig(wayland-client)' 'pkgconfig(xcb-keysyms)' 'pkgconfig(xcb-res)' 'pkgconfig(xcb-xfixes)' 'pkgconfig(xcb-xtest)' \
 && dnf clean all
ENV LANG=C.UTF-8
