#!/usr/bin/env bash
set -euo pipefail

version=1.0.2~dev1
architecture=$(dpkg --print-architecture)
project_root=$(pwd)
stage="$project_root/package-root"
output="$project_root/dist/dopen_${version}_${architecture}.deb"

if [[ ! -f meson.build || ! -f src/pfs3fs.c ]]; then
  printf '%s\n' 'Run this script from the extracted dopen-1.0.2 directory.' >&2
  exit 1
fi

meson setup build --wipe --prefix=/usr --buildtype=release
ninja -C build
rm -rf -- "$stage"
mkdir -p "$stage/DEBIAN" "$project_root/dist"
DESTDIR="$stage" meson install -C build

cat >"$stage/DEBIAN/control" <<EOF
Package: dopen
Version: $version
Section: utils
Priority: optional
Architecture: $architecture
Depends: libgtk-4-1 (>= 4.10), libgdk-pixbuf-2.0-0, libfuse3-3 (>= 3.14), fuse3, python3, libc6
Maintainer: DOpen Project
Description: Directory Open dual-lister with PFS3 HDF mounting
 Fast GTK4 dual-pane file manager with archive, cloud, Amiga metadata and
 read-only/writable PFS3 HDF support. Writable mounts default to a verified backup.
EOF

dpkg-deb --root-owner-group --build "$stage" "$output"
printf '\nBuilt package: %s\n' "$output"
