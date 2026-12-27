#!/usr/bin/env bash
# Bootstrap a disposable Ubuntu 22.04 build container.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install --no-install-recommends -y ca-certificates curl git xz-utils
mkdir -p /etc/apt/keyrings
curl -fsSL --retry 3 https://apt.llvm.org/llvm-snapshot.gpg.key > /etc/apt/keyrings/llvm.asc
echo 'deb [signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/jammy/ llvm-toolchain-jammy-22 main' \
  > /etc/apt/sources.list.d/llvm.list
apt-get update
apt-get install --no-install-recommends -y \
  build-essential cmake pkg-config ninja-build clang-22 libc++-22-dev libc++abi-22-dev libunwind-22-dev \
  python3-pip python3-setuptools python3-packaging python3-jinja2 python3-mako python3-yaml python3-docutils \
  gettext gperf sassc libsass-dev gobject-introspection libgirepository1.0-dev libxml2-utils libxml2-dev \
  libgtk-4-dev libadwaita-1-dev libappstream-dev nlohmann-json3-dev libssl-dev libdrm-dev \
  libxkbcommon-dev libgraphene-1.0-dev libfribidi-dev libfontconfig-dev libpixman-1-dev libpng-dev \
  libjpeg-dev libtiff-dev libwebp-dev libepoxy-dev libharfbuzz-dev libfreetype-dev libffi-dev \
  libexpat1-dev libpcre2-dev libmount-dev libzstd-dev liblzma-dev libbrotli-dev libcap-dev \
  dconf-gsettings-backend gsettings-desktop-schemas libgdk-pixbuf2.0-bin librsvg2-common \
  shared-mime-info adwaita-icon-theme pax-utils dbus-daemon weston
python3 -m pip install --no-deps meson==1.7.2
