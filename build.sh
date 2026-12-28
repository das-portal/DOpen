#!/usr/bin/env bash
set -euo pipefail
meson setup build --wipe 2>/dev/null || meson setup build
ninja -C build
printf '\nBuilt: %s/build/dopen\n' "$PWD"
printf 'Built: %s/build/dopen-pfs3fs\n' "$PWD"
