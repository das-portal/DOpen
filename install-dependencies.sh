#!/usr/bin/env bash
set -euo pipefail

printf '%s\n' 'Installing Directory Open build and core feature dependencies…'
sudo apt update
sudo apt install -y \
  build-essential dpkg-dev meson ninja-build libgtk-4-dev libfuse3-dev pkg-config python3 \
  fuse3 curl ca-certificates rsync

# Install the standard optional tools when their package names are available on
# the current Debian/Raspberry Pi OS release. A missing optional package must not
# prevent DOpen itself, Cloud or the build toolchain from being installed.
optional_packages=(
  jlha-utils zip unzip 7zip libarchive-tools
  ffmpeg zenity libnotify-bin
)
available_packages=()
for package in "${optional_packages[@]}"; do
  if apt-cache show "$package" >/dev/null 2>&1; then
    available_packages+=("$package")
  else
    printf 'Optional package not available on this release: %s\n' "$package"
  fi
done
if ((${#available_packages[@]} > 0)); then
  sudo apt install -y "${available_packages[@]}"
fi

# Raspberry Pi OS / Debian may provide a very old rclone build. It can browse
# OneDrive metadata while failing every file read with "Unauthenticated". Do
# not install the distro rclone package: install the current upstream release.
if dpkg-query -W -f='${Status}' rclone 2>/dev/null | grep -q 'install ok installed'; then
  printf '%s\n' 'Removing the old distribution rclone package…'
  sudo apt remove -y rclone
fi

printf '%s\n' 'Installing the current official rclone release…'
sudo -v
curl --fail --silent --show-error --location \
  --proto '=https' --tlsv1.2 \
  https://rclone.org/install.sh | sudo bash

printf '\n%s\n' 'Installed versions:'
meson --version
pkg-config --modversion gtk4
pkg-config --modversion fuse3
rclone version | sed -n '1p'
printf '\n%s\n' 'Dependencies are ready. Run ./build.sh to build Directory Open.'
