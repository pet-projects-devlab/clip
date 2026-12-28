# Builds the packages for Debian and Ubuntu: the system's own packages only.
ARG IMAGE
FROM $IMAGE
RUN export DEBIAN_FRONTEND=noninteractive \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential debhelper cmake ninja-build ccache pkgconf \
      qt6-base-dev qt6-svg-dev extra-cmake-modules libkf6guiaddons-dev libkf6windowsystem-dev libkf6globalaccel-dev \
      liblayershellqtinterface-dev libxcb-xfixes0-dev libxcb-keysyms1-dev libxcb-xtest0-dev libxcb-res0-dev libwayland-dev \
      libsqlite3-dev catch2 \
 && rm -rf /var/lib/apt/lists/*
ENV LANG=C.UTF-8
