# GNOME Shell 50 for the tests of Clip's extension: Ubuntu 26.04 with its own packages only.
FROM docker.io/library/ubuntu:26.04
RUN export DEBIAN_FRONTEND=noninteractive \
 && apt-get update \
 && apt-get install -y --no-install-recommends gnome-shell xwayland xclip dbus dbus-daemon gjs gir1.2-gtk-4.0 libglib2.0-bin procps \
 && rm -rf /var/lib/apt/lists/*
ENV LANG=C.UTF-8
