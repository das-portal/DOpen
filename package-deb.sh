#!/usr/bin/env bash
set -euo pipefail

version=2.0.0~dev11+ubuntu24.04
. /etc/os-release
if [[ "${UBUNTU_CODENAME:-${VERSION_CODENAME:-}}" != noble || "$(dpkg --print-architecture)" != amd64 ]]; then
  echo 'The 2.0 development package must be built on Ubuntu 24.04 amd64 (elementary OS 8 base).' >&2
  exit 1
fi
architecture=$(dpkg --print-architecture)
project_root=$(pwd)
if [[ -z "${DOPEN_COLLECTION_SOURCE:-}" && -f "$project_root/collection/Makefile" ]]; then
  DOPEN_COLLECTION_SOURCE="$project_root/collection"
fi
stage="$project_root/package-root"
output="$project_root/dist/dopen_${version}_${architecture}.deb"

if [[ ! -f meson.build || ! -f src/pfs3fs.c ]]; then
  printf '%s\n' 'Run this script from the extracted DOpen source directory.' >&2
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
disk="$stage/usr/lib/dopen/disk"
ln -s ../../../bin/dopen-pfs3fs "$disk/dopen-pfs3fs"
ln -s dopen-pfs3fs "$disk/fusepfs3"
# Build the source-integrated WHDGet component in the same elementary package.
if [[ -n "${DOPEN_COLLECTION_SOURCE:-}" ]]; then
  component=$(realpath "$DOPEN_COLLECTION_SOURCE")
  make -C "$component" -j2 whdget.so whdget-drive-copy
  private="$stage/usr/lib/dopen/collection"
  install -d "$private"
  install -m755 "$component/whdget.so" "$stage/usr/lib/dopen/whdget.so"
  install -m755 "$component/tools/drive.py" "$component/whdget-drive-copy" "$private/"
  ln -s ../disk "$private/gui"
  ln -s ../disk/pfs3tool "$private/pfs3tool"
  ln -s ../disk/fusepfs3 "$private/fusepfs3"
fi

# Resolve actual package names and versioned dependencies from the ELF
# binaries. Debian 13 uses libfuse3-4 while Ubuntu 24.04 uses libfuse3-3.
deps_root=$(mktemp -d)
trap 'rm -rf -- "$deps_root"' EXIT
mkdir -p "$deps_root/debian"
cat >"$deps_root/debian/control" <<EOF
Source: dopen
Section: utils
Priority: optional
Maintainer: Directory Open Project
Standards-Version: 4.7.0

Package: dopen
Architecture: any
Description: Directory Open dual-lister
EOF
elfs=(-e"$stage/usr/bin/dopen" -e"$stage/usr/bin/dopen-pfs3fs"
      -e"$disk/pfs3tool" -e"$disk/pfs3rw" -e"$disk/pfs3check")
if [[ -n "${DOPEN_COLLECTION_SOURCE:-}" ]]; then
  elfs+=(-e"$stage/usr/lib/dopen/whdget.so" -e"$stage/usr/lib/dopen/collection/whdget-drive-copy")
fi
deps=$(cd "$deps_root" && dpkg-shlibdeps -O "${elfs[@]}" | sed -n 's/^shlibs:Depends=//p')
test -n "$deps"
cat >"$stage/DEBIAN/control" <<EOF
Package: dopen
Version: $version
Section: utils
Priority: optional
Architecture: $architecture
Depends: $deps, fuse3, python3, python3-gi, python3-gi-cairo, gir1.2-gtk-4.0, zstd, lhasa, jlha-utils
Maintainer: Directory Open Project
Description: Directory Open integrated Amiga file and disk manager
 Fast GTK4 dual-pane file manager with archive, cloud, Amiga metadata and
 read-only/writable PFS3 HDF support. Writable mounts use LibPFS3 transaction journals.
EOF

dpkg-deb --root-owner-group --build "$stage" "$output"
printf '\nBuilt package: %s\n' "$output"
