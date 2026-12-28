# Builds the packages for openSUSE Leap and Tumbleweed: the system's own packages only.
# --allow-downgrade: a base image can have newer libraries than the repository has headers for (seen with SQLite on 16.1).
ARG IMAGE
FROM $IMAGE
RUN zypper --non-interactive refresh \
 && if grep -q tumbleweed /etc/os-release; then zypper --non-interactive dist-upgrade --no-recommends; fi \
 && zypper --non-interactive install --no-recommends --allow-downgrade \
      rpm-build gcc-c++ cmake ninja ccache gawk tar gzip \
      'cmake(Qt6Widgets)' 'cmake(Qt6DBus)' 'cmake(Qt6Network)' 'cmake(Qt6Svg)' \
      'cmake(KF6GuiAddons)' 'cmake(KF6WindowSystem)' 'cmake(KF6GlobalAccel)' 'cmake(LayerShellQt)' 'cmake(Catch2)' \
      'pkgconfig(sqlite3)' 'pkgconfig(wayland-client)' 'pkgconfig(xcb-keysyms)' 'pkgconfig(xcb-res)' 'pkgconfig(xcb-xfixes)' 'pkgconfig(xcb-xtest)' \
 && zypper --non-interactive clean --all
ENV LANG=C.UTF-8
