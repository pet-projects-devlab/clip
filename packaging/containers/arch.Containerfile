# Builds the package for Manjaro and Arch: the system's own packages only.
ARG IMAGE
FROM $IMAGE
RUN pacman -Syu --noconfirm --needed base-devel cmake ninja ccache extra-cmake-modules catch2 \
      qt6-base qt6-svg kguiaddons kwindowsystem kglobalaccel layer-shell-qt \
      libxcb xcb-util-keysyms wayland sqlite \
 && rm -rf /var/cache/pacman/pkg/*
ENV LANG=C.UTF-8
