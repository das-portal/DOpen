#!/usr/bin/env bash
set -euo pipefail

version=1.0.2~dev4
architecture=$(dpkg --print-architecture)
project_root=$(pwd)
stage="$project_root/package-root"
output="$project_root/dist/dopen_${version}_${architecture}.deb"

if [[ ! -f meson.build || ! -f src/pfs3fs.c ]]; then
  printf '%s\n' 'Run this script from the extracted dopen-1.0.2 directory.' >&2
  exit 1
fi

if [[ -f build/meson-private/coredata.dat ]]; then
  meson setup build --wipe --prefix=/usr --buildtype=release
else
  meson setup build --prefix=/usr --buildtype=release
fi
ninja -C build
rm -rf -- "$stage"
mkdir -p "$stage/DEBIAN" "$project_root/dist"
DESTDIR="$stage" meson install -C build

# Resolve actual package names and versioned dependencies from the ELF
# binaries. Debian 13 uses libfuse3-4 while Ubuntu 24.04 uses libfuse3-3.
deps_root=$(mktemp -d)
trap 'rm -rf -- "$deps_root"' EXIT
mkdir -p "$deps_root/debian"
cat >"$deps_root/debian/control" <<EOF
Source: dopen
Section: utils
Priority: optional
Maintainer: DOpen Project
Standards-Version: 4.7.0

Package: dopen
Architecture: any
Description: Directory Open dual-lister
EOF
deps=$(cd "$deps_root" && dpkg-shlibdeps -O -e"$stage/usr/bin/dopen" -e"$stage/usr/bin/dopen-pfs3fs" | sed -n 's/^shlibs:Depends=//p')
test -n "$deps"
cat >"$stage/DEBIAN/control" <<EOF
Package: dopen
Version: $version
Section: utils
Priority: optional
Architecture: $architecture
Depends: $deps, fuse3, python3
Maintainer: DOpen Project
Description: Directory Open dual-lister with PFS3 HDF mounting
 Fast GTK4 dual-pane file manager with archive, cloud, Amiga metadata and
 read-only/writable PFS3 HDF support. Writable mounts use LibPFS3 transaction journals.
EOF

dpkg-deb --root-owner-group --build "$stage" "$output"
printf '\nBuilt package: %s\n' "$output"
