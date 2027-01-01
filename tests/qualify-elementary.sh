#!/usr/bin/env bash
set -euo pipefail
repo=$(pwd)
if [[ -z "${DOPEN_COLLECTION_SOURCE:-}" && -f "$repo/collection/Makefile" ]]; then
    export DOPEN_COLLECTION_SOURCE="$repo/collection"
fi
upstream=$1
test -d "$upstream"
export GTK_A11Y=none # Headless qualification only; no desktop accessibility bus.
export XDG_CONFIG_HOME=$(mktemp -d)
export XDG_DATA_HOME=$(mktemp -d)
export XDG_CACHE_HOME=$(mktemp -d)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"' EXIT
test -c /dev/fuse && test -r /dev/fuse && test -w /dev/fuse
# All image fixtures are disposable.
for f in pfs3.c pfs3_write.c pfs3_transaction.c pfs3.h pfs3_internal.h; do
    cmp "vendor/libpfs3/$f" "$upstream/src/$f"
done
cmp src/pfs3fs.c "$upstream/src/fusepfs3.c"
make -C "$upstream" -j2 pfs3rw pfs3tool fusepfs3 extras/pfs3check-0.15.0/build/pfs3check
cd "$upstream"
python3 tests/image_creation.py
python3 tests/profile_operations.py --operations 2000
make safety-test
xvfb-run -a dbus-run-session /usr/bin/python3 tests/toolbox_gtk_gui.py
xvfb-run -a dbus-run-session /usr/bin/python3 tests/toolbox_gtk_mount.py
python3 tests/mounted_regression.py
python3 tests/indexed_mounted.py
cd "$repo"
bash package-deb.sh
sudo dpkg -i dist/*.deb
# Run from the same directory as the genuine build mount helper.
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/integration.c src/{lister,drives,cloud,amiga_bridge,pfs3_mount}.c $(pkg-config --cflags --libs gtk4) -o build/integration
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/operations_regression.c src/{lister,drives,cloud,amiga_bridge,pfs3_mount}.c $(pkg-config --cflags --libs gtk4) -o build/operations-regression
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/workspaces.c src/{lister,drives,cloud,amiga_bridge,pfs3_mount,operations,workspace}.c $(pkg-config --cflags --libs gtk4 gdk-pixbuf-2.0 python3-embed gmodule-2.0) -o build/workspaces
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/lister_compat.c src/{drives,cloud,amiga_bridge,pfs3_mount}.c $(pkg-config --cflags --libs gtk4) -o build/lister-compat
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/compat_workflow.c src/{lister,drives,cloud,amiga_bridge,pfs3_mount,operations,workspace}.c $(pkg-config --cflags --libs gtk4 gdk-pixbuf-2.0 python3-embed gmodule-2.0) -o build/compat-workflow
cc -std=c11 -O2 -D_FILE_OFFSET_BITS=64 -Itests/shim -Ivendor/libpfs3 tests/pfs_datestamp.c vendor/libpfs3/{pfs3,pfs3_write,pfs3_transaction}.c -pthread -o build/pfs-datestamp
timeout 90 xvfb-run -a dbus-run-session build/lister-compat
timeout 90 xvfb-run -a dbus-run-session build/compat-workflow
timeout 90 xvfb-run -a dbus-run-session build/operations-regression
for profile in CLASSIC LARGE_FILE INDEXED INDEXED_LARGE_FILE; do
    image="$scratch/profile-$profile.hdf"
    python3 -c "import sys; sys.path.insert(0,'$upstream/gui'); import hdf; hdf.create('$image',[('Work',64,False)],profile=hdf.$profile)"
    timeout 90 xvfb-run -a dbus-run-session build/integration "$image"
    stamp="$scratch/stamp-$profile.hdf"
    python3 -c "import sys; sys.path.insert(0,'$upstream/gui'); import hdf; hdf.create('$stamp',[('Stamp',64,False)],profile=hdf.$profile)"
    build/pfs-datestamp "$stamp" 1
    "$upstream/pfs3tool" verify "$stamp" --partition 1
    "$upstream/extras/pfs3check-0.15.0/build/pfs3check" --partition 1 "$stamp"
    test "$("$upstream/pfs3rw" cat "$image" /DOpenTest)" = original
    test ! -s "$image.pfs3-undo"
    "$upstream/pfs3tool" verify "$image" --partition 1
    "$upstream/extras/pfs3check-0.15.0/build/pfs3check" --partition 1 "$image"
done
test -z "$(find "$XDG_DATA_HOME" -type f -name '*.bak' -print -quit)"
test ! -d "$XDG_DATA_HOME/dopen/hdf-backups"
python3 -c "import sys; sys.path.insert(0,'$upstream/gui'); import hdf; hdf.create('$scratch/two.hdf',[('System',32,True),('Work',32,False)],profile=hdf.INDEXED)"
if [[ -n "${DOPEN_COLLECTION_SOURCE:-}" ]]; then
    export DOPEN_REQUIRE_COLLECTION=1
    export WHDGET_GUI_TEST="$scratch"
fi
# Capture the actual GIO launch in a test-only default directory application.
# Never launch or change the real desktop file manager during qualification.
export DOPEN_TEST_LINUX_CAPTURE="$scratch/linux mount path"
export DOPEN_TEST_LINUX_HANDLER="$scratch/linux-handler"
cat > "$DOPEN_TEST_LINUX_HANDLER" <<'SH'
#!/bin/sh
printf '%s' "$1" > "$DOPEN_TEST_LINUX_CAPTURE"
SH
chmod +x "$DOPEN_TEST_LINUX_HANDLER"
timeout 90 xvfb-run -a -s '-screen 0 1280x720x24' dbus-run-session build/workspaces "$scratch/two.hdf"
timeout 90 xvfb-run -a -s '-screen 0 1920x1080x24' dbus-run-session build/workspaces "$scratch/two.hdf"
test "$("$upstream/pfs3rw" cat "$scratch/two.hdf" /ExternalLinuxTest --partition 2)" = external-linux
"$upstream/pfs3tool" verify "$scratch/two.hdf" --partition 2
bash tests/combined.sh "$upstream"
# Real installed DOpen executable also starts with valid dependencies.
timeout 6 xvfb-run -a dbus-run-session /usr/bin/dopen || test $? = 124
(cd dist && sha256sum *.deb > SHA256SUMS)
