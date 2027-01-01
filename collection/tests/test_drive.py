#!/usr/bin/env python3
"""Disposable synthetic archive export qualification; never uses game downloads."""
import hashlib
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0,"/usr/lib/dopen/collection" if os.environ.get("WHDGET_DOPEN_DRIVE") else "/usr/lib/whdget" if os.environ.get("WHDGET_INSTALLED_DRIVE") else str(Path(__file__).resolve().parents[1]/"tools"))
import drive

def reject(fn):
    try:
        fn()
    except (ValueError, FileExistsError, RuntimeError):
        return
    raise AssertionError("Expected refusal")

def write_manifest(path, rows):
    fields=[]
    for src, rel in rows:
        content=src.read_bytes()
        fields += [str(src),rel,str(len(content)),f"{zlib.crc32(content):08x}"]
    path.write_bytes(b"\0".join(map(os.fsencode,fields))+b"\0")

def invoke(image, manifest, *opts, ok=True):
    result=subprocess.run([sys.executable, str(drive.HERE/"drive.py"),str(image),str(manifest),*opts],
                          capture_output=True,text=True,timeout=240)
    print(result.stdout,result.stderr,sep="",end="")
    assert (result.returncode==0)==ok,(result.returncode,result.stdout,result.stderr)
    return result

with tempfile.TemporaryDirectory(prefix="whdget-qualification-") as tmp:
    base=Path(tmp)
    image=base/"test.hdf"
    drive.hdf.create(image,[("WHDLoad",64,False)])
    assert image.stat().st_size==65*1024**2
    assert image.stat().st_blocks*512 < image.stat().st_size//4
    drive.verify_image(image)
    digest=drive.sha256(image)
    reject(lambda:drive.hdf.create(image,[("Other",64,False)]))
    assert drive.sha256(image)==digest
    journal=Path(str(image)+".pfs3-undo")
    journal.write_bytes(b"synthetic pending journal - must not be touched")
    reject(lambda:drive.verify_image(image))
    assert journal.read_bytes().startswith(b"synthetic")
    journal.write_bytes(b"")
    drive.verify_image(image)
    assert journal.is_file() and journal.stat().st_size==0
    journal.unlink()
    fixture=base/"host"
    fixture.mkdir()
    rows=[]
    for i, category in enumerate(["Games","Demos","Beta Games","Beta Demos","Magazines"]):
        src=fixture/f"Archive{i}.lha"
        src.write_bytes(bytes([i+1])*(128*1024+i*127))
        rows.append((src,f"{category}/A/{src.name}"))
    manifest=base/"manifest"
    write_manifest(manifest,rows)
    assert len(drive.read_manifest(manifest))==5
    bad=base/"bad"
    write_manifest(bad,[rows[0],(rows[1][0],rows[0][1].lower())])
    reject(lambda:drive.read_manifest(bad))
    write_manifest(bad,[(rows[0][0],"../a.lha")])
    reject(lambda:drive.read_manifest(bad))
    write_manifest(bad,[(rows[0][0],"Games/a:b.lha")])
    reject(lambda:drive.read_manifest(bad))
    print("PASS: pinned sparse creator, both structural checkers, no-overwrite, journal refusal, manifest validation")
    if not os.path.exists("/dev/fuse") or "--offline" in sys.argv:
        if "--require-fuse" in sys.argv:
            raise SystemExit("FAIL: real FUSE is required for release qualification")
        if not os.path.exists("/dev/fuse"):
            invoke(base/"uncreated.hdf",manifest,ok=False)
            assert not (base/"uncreated.hdf").exists()
        print("SKIP: actual FUSE mount/copy/unmount/remount unavailable or offline-only requested")
        sys.exit(0)
    target=base/"export.hdf"
    invoke(target,manifest,"--mib","64")
    invoke(target,manifest,"--existing")
    # Conflicting source has a different expected CRC. Existing file must remain unchanged.
    altered=fixture/"Altered.lha";altered.write_bytes(b"other content")
    write_manifest(bad,[(altered,rows[0][1])])
    invoke(target,bad,"--existing",ok=False)
    invoke(target,manifest,"--existing")
    journal=Path(str(target)+".pfs3-undo"); assert journal.is_file() and journal.stat().st_size==0; journal.write_bytes(b"sentinel")
    invoke(target,manifest,"--existing",ok=False)
    assert journal.read_bytes()==b"sentinel";journal.write_bytes(b"")
    # Force a logical capacity refusal on a small existing image.
    full=fixture/"Large.lha";full.write_bytes(b"X"*(70*1024**2))
    write_manifest(bad,[(full,"Games/L/Large.lha")])
    invoke(target,bad,"--existing",ok=False)
    # Cancel after a completed archive, then resume without losing completed bytes.
    many=[]
    for i in range(16):
        src=fixture/f"Cancel{i}.lha";src.write_bytes(bytes([i])*1024*1024)
        many.append((src,f"Games/C/{src.name}"))
    write_manifest(bad,many)
    proc=subprocess.Popen([sys.executable,str(drive.HERE/"drive.py"),str(target),str(bad),"--existing"],
                          stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
    saw=False
    for line in proc.stdout:
        print(line,end="")
        if line.startswith("PROGRESS ") and not saw:
            saw=True;proc.send_signal(signal.SIGTERM)
    assert proc.wait(timeout=90)!=0 and saw
    invoke(target,bad,"--existing")
    invoke(target,manifest,"--existing")
    drive.verify_image(target)
    if "--native" in sys.argv:
        from contextlib import closing
        from amifuse.fuse_fs import HandlerBridge
        handler = base/"native.handler"
        subprocess.run([str(Path(sys.executable).with_name("rdbtool")), "-r", str(target), "fsget", "0", str(handler)], check=True,timeout=30)
        assert handler.read_bytes()==(drive.BACKEND/"gui/handlers/pfs3aio").read_bytes()
        before=drive.sha256(target)
        with closing(HandlerBridge(target,handler,read_only=True)) as bridge:
            for src,rel in rows+many:
                expected=src.read_bytes()
                assert bridge.read_file("/"+rel,len(expected)+1,0)==expected,rel
        assert drive.sha256(target)==before,"native read-only access changed image"
        drive.verify_image(target)
        print("PASS: extracted embedded native 68k handler accessed every exported synthetic archive")
    print("PASS: real FUSE synthetic five-category nested export, remount SHA256/DAT CRC, conflict preservation, capacity refusal, recovery journal refusal, cancellation/resume and both structural checkers")
