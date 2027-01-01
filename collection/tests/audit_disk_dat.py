#!/usr/bin/env python3
"""Read-only metadata audit using the actual C selector, never game archives.
Usage: python3 tests/audit_disk_dat.py GAMES.dat [BETA.dat]
"""
import ctypes as C
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

class Record(C.Structure):
    _fields_ = [
        ("name", C.c_char_p), ("local_path", C.c_char_p),
        ("remote_folder", C.c_char_p), ("size", C.c_uint64),
        ("crc", C.c_uint32), ("observed_crc", C.c_uint32),
        ("matches", C.c_uint), ("category", C.c_uint), ("status", C.c_int),
        ("has_observed_crc", C.c_bool), ("dat_changed", C.c_bool),
        ("file_dev", C.c_uint64), ("file_ino", C.c_uint64), ("file_size", C.c_uint64),
        ("mtime_sec", C.c_uint64), ("mtime_ns", C.c_uint64), ("ctime_sec", C.c_uint64),
        ("ctime_ns", C.c_uint64), ("fingerprint", C.c_bool), ("dat_new", C.c_bool),
    ]

class BestOptions(C.Structure):
    _fields_ = [("profile", C.c_uint), ("chip_kib", C.c_uint), ("fast_kib", C.c_uint)]

def title(record):
    return record.name.decode().split("_", 1)[0].casefold()

def disk_tokens(record):
    return [
        int(m.group(1)) for token in record.name.decode().rsplit(".", 1)[0].split("_")
        if (m := re.fullmatch(r"(\d+)Disks?", token, re.I))
    ]

def main():
    if not 2 <= len(sys.argv) <= 3:
        raise SystemExit(__doc__)
    rows = []
    for category, path in zip((0, 2), sys.argv[1:]):
        payload = pathlib.Path(path).read_bytes()
        root = ET.fromstring(payload)
        roms = root.findall(".//rom")
        print(f"{root.find('header/name').text}: {len(roms)} records; DAT SHA256 {hashlib.sha256(payload).hexdigest()}")
        rows.extend(Record(name=r.attrib["name"].encode(), size=int(r.attrib["size"]),
                           crc=int(r.attrib["crc"], 16), category=category) for r in roms)
    n = len(rows)
    records = (Record * n)(*rows)
    root = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        lib = pathlib.Path(tmp)/"selector.so"
        subprocess.run(["cc", "-std=c11", "-O2", "-shared", "-fPIC", str(root/"src/best.c"), str(root/"src/filters.c"),
                        "-o", str(lib)], check=True)
        selector = C.CDLL(str(lib))
        selector.best_cleanup_map.argtypes = [C.POINTER(Record), C.c_size_t,
                                              C.POINTER(C.c_size_t), C.POINTER(C.c_bool)]
        selector.best_cleanup_map.restype = None
        selector.best_select.argtypes = [C.POINTER(Record), C.c_size_t,
                                         C.POINTER(C.c_bool), C.POINTER(C.c_bool)]
        selector.best_select.restype = C.c_size_t
        selector.filter_tags.argtypes = [C.c_char_p, C.c_char_p]
        selector.filter_tags.restype = C.c_uint64
        tags = [selector.filter_tags(r.name, b"Games" if r.category == 0 else b"Beta Games") for r in records]
        winner, review, keep = (C.c_size_t*n)(), (C.c_bool*n)(), (C.c_bool*n)()
        selector.best_cleanup_map(records, n, winner, review)
        hidden = selector.best_select(records, n, None, keep)
        absent = C.c_size_t(-1).value
        assert hidden == sum(w != absent for w in winner)
        before = {(r.category, title(r)) for r in records}
        after = {(r.category, title(r)) for i,r in enumerate(records) if keep[i]}
        assert before == after, "Title coverage changed"
        pairs = []
        for i,w in enumerate(winner):
            assert bool(keep[i]) == (w == absent)
            if w == absent:
                assert not review[i]
                continue
            assert w < n and winner[w] == absent and keep[w]
            assert title(records[i]) == title(records[w]) and records[i].category == records[w].category
            if review[i]:
                a,b = records[i],records[w]
                assert disk_tokens(a)[0] < disk_tokens(b)[0]
                disk_mask = sum(1 << j for j in range(32,36))
                assert tags[i] & ~disk_mask == tags[w] & ~disk_mask, "Protected filter tags changed"
                pairs.append((a.name.decode(), b.name.decode()))
        print(f"Catalogue: {n} records; {len(before)} category/title keys both before and after; {hidden} alternatives hidden")
        for a,b in sorted(pairs):
            print(f"Disk review: {a} -> {b}")
        print(f"Disk review pairs: {len(pairs)}; all preferred records retained; zero category/title keys lost")
        # Match the GUI's PAL include / NTSC exclude behavior.
        pal = (C.c_bool*n)(*(bool(t & (1 << 12)) and not bool(t & (1 << 13)) for t in tags))
        pal_hidden = selector.best_select(records, n, pal, keep)
        pal_before = {(r.category, title(r)) for i,r in enumerate(records) if pal[i]}
        pal_after = {(r.category, title(r)) for i,r in enumerate(records) if keep[i]}
        assert pal_before == pal_after
        print(f"PAL-filtered: {sum(pal)} records; {pal_hidden} alternatives hidden; {len(pal_before)} category/title keys retained")
        selector.best_select_profile.argtypes = [C.POINTER(Record), C.c_size_t,
                                              C.POINTER(C.c_bool), C.POINTER(C.c_bool),
                                              C.POINTER(BestOptions), C.POINTER(C.c_bool)]
        selector.best_select_profile.restype = C.c_size_t
        for name,options in [("expanded",BestOptions(0,2048,131072)),("classic",BestOptions(2,512,1024))]:
            hidden = selector.best_select_profile(records,n,pal,keep,C.byref(options),None)
            result = {(r.category,title(r)) for i,r in enumerate(records) if keep[i]}
            assert result == pal_before
            print(f"PAL {name}: {hidden} alternatives hidden; all {len(result)} category/title keys retained")
            if name=="expanded":
                names={r.name.decode() for i,r in enumerate(records) if keep[i]}
                for wanted in ["Lemmings2_v1.8_1MB_0351.lha","MortalKombat2_v1.4_1MB_1105.lha","SlamTilt_v3.6_AGA_1151.lha","WormsDirectorsCut_v1.3_AGA_12MB_0605.lha"]:
                    if wanted in {r.name.decode() for r in records}:
                        assert wanted in names,wanted
                        print("Recommended:",wanted)
if __name__ == "__main__":
    main()
