# Build and test image for Clip: Debian 13 with Debian's own packages only.
FROM docker.io/library/debian:13
RUN export DEBIAN_FRONTEND=noninteractive \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      g++ cmake ninja-build ccache pkgconf git ca-certificates \
      qt6-base-dev qt6-svg-dev fonts-noto-core libqt6sql6-sqlite extra-cmake-modules libkf6guiaddons-dev libkf6windowsystem-dev libxcb-xfixes0-dev \
      liblayershellqtinterface-dev libkf6globalaccel-dev libxcb-keysyms1-dev libxcb-xtest0-dev libxcb-res0-dev plasma-wayland-protocols x11-xkb-utils \
      sqlite3 libsqlite3-dev catch2 \
      kwin-wayland qt6-wayland xwayland gnome-shell gir1.2-gtk-4.0 \
      xvfb xauth openbox dbus dbus-daemon gjs \
      clang-format clang-tidy \
 && rm -rf /var/lib/apt/lists/*
ENV LANG=C.UTF-8 CCACHE_DIR=/ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache
