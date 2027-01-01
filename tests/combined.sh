#!/usr/bin/env bash
set -euo pipefail
upstream=$1
scratch=$(mktemp -d)
trap 'if [[ -n "${pid:-}" ]]; then kill "$pid" 2>/dev/null || true; fi; rm -rf "$scratch"' EXIT
cc -std=c11 -Wno-deprecated-declarations -Isrc tests/combined.c src/{lister,drives,cloud,amiga_bridge,pfs3_mount,operations,workspace}.c $(pkg-config --cflags --libs gtk4 gdk-pixbuf-2.0 python3-embed gmodule-2.0) -o build/combined
for res in 1280x720x24 1920x1080x24; do
    fixture="$scratch/$res"; mkdir -p "$fixture"
    python3 collection/tests/gui_fixture_server.py "$fixture" &
    pid=$!
    for i in {1..100}; do [[ -s "$fixture/port" ]] && break; sleep .1; done
    test -s "$fixture/port"
    python3 - "$fixture" "$upstream" <<'PY'
import sys,zlib
from pathlib import Path
f=Path(sys.argv[1]);sys.path.insert(0,str(Path(sys.argv[2])/'gui'));import hdf
hdf.create(f/'two.hdf',[('System',32,True),('Games',64,False)],profile=hdf.INDEXED)
payload=(f/'server/Direct_v1.0_1234.lha').read_bytes()
(f/'server/single.dat').write_text(f'<datafile><machine name="Direct"><rom name="Direct_v1.0_1234.lha" size="{len(payload)}" crc="{zlib.crc32(payload):08x}"/></machine></datafile>')
port=(f/'port').read_text()
config=f/'config/whdget';config.mkdir(parents=True)
(config/'settings.ini').write_text(f'[View]\nexclusions=0\nbest_version=false\nmanual_checks=true\n[Sources]\ninitialized=true\n[Category0]\ndat=http://127.0.0.1:{port}/single.dat\narchives=http://127.0.0.1:{port}/\nnested=false\n[Layout]\nmode=0\n')
PY
    before=$(head -c $((33*1024*1024)) "$fixture/two.hdf" | sha256sum)
    env -u WHDGET_GUI_TEST XDG_CONFIG_HOME="$fixture/config" XDG_CACHE_HOME="$fixture/cache" XDG_DATA_HOME="$fixture/data" timeout 90 xvfb-run -a -s "-screen 0 $res" dbus-run-session build/combined "$fixture/two.hdf"
    after=$(head -c $((33*1024*1024)) "$fixture/two.hdf" | sha256sum)
    test "$before" = "$after"
    "$upstream/pfs3tool" verify "$fixture/two.hdf" --partition 2
    # Locate the archive independently of the selected layout.
    "$upstream/pfs3rw" cat "$fixture/two.hdf" /Direct_v1.0_1234.lha --partition 2 > "$fixture/readback"
    cmp "$fixture/server/Direct_v1.0_1234.lha" "$fixture/readback"
    test -f "$fixture/config/dopen/whdget/settings.ini"
    kill "$pid"; wait "$pid" || true; pid=
done
