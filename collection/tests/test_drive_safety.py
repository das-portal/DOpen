#!/usr/bin/env python3
"""Drive publication identity and controlled lifecycle fault tests.
Only synthetic files and private disposable mounts are used.
"""
import hashlib
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch
import zlib

sys.path.insert(0,"/usr/lib/dopen/collection" if os.environ.get("WHDGET_DOPEN_DRIVE") else "/usr/lib/whdget" if os.environ.get("WHDGET_INSTALLED_DRIVE") else str(Path(__file__).resolve().parents[1]/"tools"))
import drive

def rejected(fn):
    try:
        fn()
    except Exception as exc:
        return str(exc)
    raise AssertionError("Expected refusal")

def manifest(path,rows):
    data=[]
    for src,rel in rows:
        payload=src.read_bytes()
        data.extend([str(src),rel,str(len(payload)),f"{zlib.crc32(payload):08x}"])
    path.write_bytes(b"\0".join(map(os.fsencode,data))+b"\0")

def args_for(img, m, existing=True, mib=64):
    return SimpleNamespace(image=str(img),manifest=str(m),existing=existing,mib=mib,hardware=False,volume="WHDLoad")

def clean_journal(image):
    journal=Path(str(image)+".pfs3-undo")
    assert not journal.exists() or journal.stat().st_size==0

with tempfile.TemporaryDirectory(prefix="whdget-051-safety-") as tmp:
    base=Path(tmp);source=base/"Extra.lha";source.write_bytes(b"fixture"*512)
    m=base/"manifest";manifest(m,[(source,"Games/X/Extra.lha")])
    root=base/"ordinary";root.mkdir()
    fd=os.open(root,os.O_RDONLY|os.O_DIRECTORY)
    st=os.fstat(fd);mid=re.search(r"mnt_id:\s*(\d+)",Path(f"/proc/self/fdinfo/{fd}").read_text())[1]
    os.close(fd)
    argv=[str(drive.COPY),"copy-mounted",str(root),"Games/X/Extra.lha",str(source),str(source.stat().st_size),f"{zlib.crc32(source.read_bytes()):08x}",mid,str(st.st_dev),str(st.st_ino)]
    result=subprocess.run(argv,capture_output=True,text=True)
    assert result.returncode and "mount identity" in result.stderr and not list(root.iterdir())
    argv[1]="copy";result=subprocess.run(argv[:7],capture_output=True,text=True)
    assert result.returncode==0 and (root/"Games/X/Extra.lha").read_bytes()==source.read_bytes()
    print("PASS: mounted-copy rejects real ordinary directory identity, normal folder copy still works",flush=True)
    image=base/"identity.hdf";drive.hdf.create(image,[("Identity",64,False)])
    original=base/"original.hdf";other=base/"other.hdf";drive.hdf.create(other,[("Other",64,False)])
    before=drive.sha256(image);other_before=drive.sha256(other)
    with drive.ImageIdentity(image) as identity:
        image.rename(original);other.rename(image)
        assert "identity changed" in rejected(identity.check)
        image.rename(other);original.rename(image)
        identity.check()
    assert drive.sha256(image)==before and drive.sha256(other)==other_before
    print("PASS: identity pin rejects replacement inode; both images unchanged",flush=True)
    retained=base/"unexpected";retained.mkdir();(retained/"sentinel").write_bytes(b"keep")
    assert rejected(lambda:drive.remove_mount_directory(retained,retained.lstat()))
    assert (retained/"sentinel").read_bytes()==b"keep"
    if "--offline" in sys.argv or not Path("/dev/fuse").exists():
        if "--require-fuse" in sys.argv:raise SystemExit("FAIL: actual FUSE required")
        print("SKIP: mounted fault tests unavailable/offline requested",flush=True)
        sys.exit(0)
    real_mount=drive.mount;real_copy=drive.run_copy
    for case in ("mount-loss","helper-exit","busy-unmount"):
        img=base/f"{case}.hdf";drive.hdf.create(img,[("Fault",64,False)])
        digest=drive.sha256(img);src_digest=drive.sha256(source)
        mountpoint=base/f"{case}-mount";mountpoint.mkdir()
        state={"proc":None,"fd":None,"injected":False}
        def capture(*a,**kw):
            proc=real_mount(*a,**kw)
            if a[2]:state["proc"]=proc
            return proc
        def inject(mode,root,src,rel,size,crc,cancellable=True):
            if mode=="copy" and not state["injected"]:
                state["injected"]=True
                proc=state["proc"]
                if case=="mount-loss":
                    subprocess.run(["fusermount3","-u",str(root)],check=True,timeout=30)
                    assert not drive.mounted(root)
                elif case=="helper-exit":
                    proc.terminate();proc.wait(timeout=30)
                    assert not drive.mounted(root)
                else:
                    state["fd"]=os.open(root,os.O_RDONLY|os.O_DIRECTORY)
                    raise RuntimeError("Injected original copy failure")
            return real_copy(mode,root,src,rel,size,crc,cancellable)
        try:
            with patch.object(drive.tempfile,"mkdtemp",return_value=str(mountpoint)),patch.object(drive,"mount",side_effect=capture),patch.object(drive,"run_copy",side_effect=inject):
                error=rejected(lambda:drive.export(args_for(img,m)))
            assert state["injected"],error
            if case=="busy-unmount":
                assert "Injected original copy failure" in error and "Unmount failed" in error and str(mountpoint) in error,error
                assert drive.mounted(mountpoint)
            else:
                assert "mount identity" in error or "mount was lost" in error,error
                assert not drive.mounted(mountpoint)
                assert not mountpoint.exists() or not list(mountpoint.iterdir()),error
        finally:
            if state["fd"] is not None:os.close(state["fd"])
            if drive.mounted(mountpoint):
                drive.unmount(mountpoint,state["proc"])
            if mountpoint.exists():mountpoint.rmdir()
        assert drive.sha256(img)==digest and drive.sha256(source)==src_digest
        drive.verify_image(img);clean_journal(img)
        print(f"PASS: {case}; preserved primary error, no host writes or image mutation; no mount remaining",flush=True)
    # Replace selected pathname at the read-only -> writable transition.
    swap=base/"swap.hdf";replacement=base/"replacement.hdf";saved=base/"saved.hdf"
    drive.hdf.create(swap,[("Selected",64,False)]);drive.hdf.create(replacement,[("Replacement",64,False)])
    before1,before2=drive.sha256(swap),drive.sha256(replacement)
    injected=False
    def swap_mount(image,path,writable,*a,**kw):
        global injected
        if writable and not injected:
            injected=True;swap.rename(saved);replacement.rename(swap)
        return real_mount(image,path,writable,*a,**kw)
    try:
        with patch.object(drive,"mount",side_effect=swap_mount):
            error=rejected(lambda:drive.export(args_for(swap,m)))
        assert injected and "identity changed" in error,error
        assert drive.sha256(saved)==before1 and drive.sha256(swap)==before2
    finally:
        if injected:swap.rename(replacement);saved.rename(swap)
    drive.verify_image(swap);drive.verify_image(replacement)
    print("PASS: selected image swapped between phases refused; both images byte-identical",flush=True)
    if "--stress" in sys.argv:
        rng=random.Random(501);host=base/"stress-host";host.mkdir();rows=[]
        cats=["Games","Demos","Beta Games","Beta Demos","Magazines"]
        for i in range(512):
            src=host/f"Fixture{i:04d}.lha";src.write_bytes(rng.randbytes(128*1024+(i%41)))
            rows.append((src,f"{cats[i%5]}/{chr(65+i%26)}/{src.name}"))
        manifest(m,rows);stress=base/"stress.hdf"
        drive.export(args_for(stress,m,False,256))
        where=base/"stress-read";where.mkdir()
        with drive.ImageIdentity(stress) as identity:
            with drive.mount_session(stress,where,False,identity=identity) as proc:
                assert {str(x.relative_to(where)) for x in where.rglob("*") if x.is_file()}=={rel for _,rel in rows}
                for src,rel in rows:assert drive.sha256(src)==drive.sha256(where/rel),rel
        where.rmdir();drive.verify_image(stress);clean_journal(stress)
        print(f"PASS: 512 archives / {sum(s.stat().st_size for s,_ in rows)} bytes, independently enumerated and SHA256 checked",flush=True)
