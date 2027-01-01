#!/usr/bin/env python3
"""Explicit selection, all profiles, raw, and untouched neighboring partition."""
import hashlib
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, "/usr/lib/dopen/collection" if "--installed" in sys.argv else str(Path(__file__).resolve().parents[1]/"collection/tools"))
import drive

def region(path, offset, size):
    with path.open("rb") as f:
        f.seek(offset)
        return hashlib.sha256(f.read(size)).hexdigest()

def invoke(*args, ok=True):
    r=subprocess.run([sys.executable,str(drive.HERE/"drive.py"),*map(str,args)],capture_output=True,text=True,timeout=120)
    assert (r.returncode==0)==ok, (r.stdout,r.stderr)
    return r

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    archive=root/"Synthetic.lha"
    archive.write_bytes(b"synthetic qualification bytes"*4000)
    payload=archive.read_bytes()
    manifest=root/"manifest"
    manifest.write_bytes(b"\0".join([os.fsencode(archive),b"Games/Synthetic.lha",str(len(payload)).encode(),f"{zlib.crc32(payload):08x}".encode()])+b"\0")
    for profile in (*drive.hdf.PROFILES,"raw"):
        img=root/(profile+".hdf")
        raw=profile=="raw"
        drive.hdf.create(img,[("Games",64,False)] if raw else [("System",32,True),("Games",64,False)],
                         raw=raw,profile=drive.hdf.CLASSIC if raw else profile)
        part="raw" if raw else "2"
        opts=["--raw"] if raw else ["--partition",part]
        assert part in [row[0] for row in drive.partition_options(img)]
        assert drive.verify_image(img,partition=part)==part
        original=region(img,0,33*1024**2)
        if not raw:
            invoke(img,manifest,"--existing",ok=False)
            assert region(img,0,33*1024**2)==original
        if "--offline" not in sys.argv:
            invoke(img,manifest,"--existing","--partition",part)
            invoke(img,manifest,"--existing","--partition",part)
            r=subprocess.run([drive.hdf.BIN/"pfs3rw","cat",img,"/Games/Synthetic.lha",*opts],capture_output=True,check=True)
            assert r.stdout==payload
            # Open and close live session, not just offline export.
            p=subprocess.Popen([sys.executable,str(drive.HERE/"drive.py"),str(img),"--session","--existing","--partition",part],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
            assert p.stdout.readline().startswith("MOUNTED\t")
            p.stdin.close()
            assert "CLOSED" in p.stdout.read() and p.wait(timeout=30)==0
            if not raw:
                assert region(img,0,33*1024**2)==original,"RDB or System partition was modified"
            drive.verify_image(img,partition=part)
        print("PASS",profile,part,"offline inspection" if "--offline" in sys.argv else "explicit export, remount, session close and neighboring partition unchanged",flush=True)
