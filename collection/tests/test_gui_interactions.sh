#!/bin/bash
set -euo pipefail
out=${1:-audit-evidence}
mkdir -p "$out"
out=$(realpath "$out")
dir=$(mktemp -d)
trap 'if [ -n "${server_pid:-}" ]; then kill "$server_pid" 2>/dev/null || true; fi; rm -rf "$dir"' EXIT
gcc -std=c11 -D_XOPEN_SOURCE=700 -O1 -g $(pkg-config --cflags gtk4 libcurl libxml-2.0 libarchive zlib x11) tests/gui_interaction_052.c src/{hdf_session,management,core,best,cleanup,filters,layout,prefs,state,remote,publish}.c $(pkg-config --libs gtk4 libcurl libxml-2.0 libarchive zlib x11) -lm -o "$dir/gui-audit"
ln -s "$(realpath tools)" "$dir/tools"
for res in 1280x720x24 1920x1080x24; do
    fixture="$dir/$res"
    mkdir -p "$fixture/collection" "$fixture/config" "$fixture/cache"
    python3 - "$fixture" <<'PY'
from pathlib import Path
import sys,xml.etree.ElementTree as ET,zlib
d=Path(sys.argv[1]);doc=ET.Element('datafile')
def add(name,installed=False,data=b'dummy fixture'):
    g=ET.SubElement(doc,'machine',name=name[:-4]);ET.SubElement(g,'rom',name=name,size=str(len(data)),crc=f'{zlib.crc32(data):08x}')
    if installed:(d/'collection'/name).write_bytes(data)
for i in range(5200):add(f'Fixture{i:04d}_v1.0.lha',i%20==0)
add('Swap_v1.0_1234.lha',True,b'original')
add('Swap_v2.0_1234.lha',True,b'preferred version')
add('Swap_v1.0_AGA_1234.lha',True,b'distinct platform')
add('Absent_v1.0_5678.lha',True)
add('Absent_v2.0_5678.lha',False)
add('Sort_v1.2_1234.lha');add('Sort_v1.10_1234.lha')
ET.ElementTree(doc).write(d/'catalogue.dat',encoding='utf-8',xml_declaration=True)
PY
    python3 tests/gui_fixture_server.py "$fixture" &
    server_pid=$!
    for attempt in {1..100}; do [ -s "$fixture/port" ] && break; sleep .1; done
    test -s "$fixture/port"
    timeout 300s xvfb-run -a -s "-screen 0 $res" dbus-run-session -- env GDK_BACKEND=x11 GSK_RENDERER=cairo GTK_USE_PORTAL=0 G_DEBUG=fatal-criticals WHDGET_SCREEN="$res" WHDGET_GUI_TEST="$fixture" XDG_CONFIG_HOME="$fixture/config" XDG_CACHE_HOME="$fixture/cache" "$dir/gui-audit" |& tee "$out/gui-interactions-$res.log"
    kill "$server_pid"; wait "$server_pid" || true; server_pid=
done
