#!/usr/bin/env python3
"""Independent mounted acceptance of installed 0.5.0 helpers; synthetic archives only."""
import hashlib, os, pathlib, random, shutil, signal, subprocess, sys, tempfile, time, zlib
from contextlib import contextmanager
from types import SimpleNamespace
from unittest.mock import patch
sys.path.insert(0,"/usr/lib/dopen/collection" if os.environ.get("WHDGET_DOPEN_DRIVE") else "/usr/lib/whdget" if os.environ.get("WHDGET_INSTALLED_DRIVE") else str(pathlib.Path(__file__).resolve().parents[1]/"tools"))
import drive

P=pathlib.Path
H=drive.HERE
failures=[]
def note(s): print(s,flush=True)
def digest(p): return hashlib.file_digest(p.open("rb"),"sha256").hexdigest()
def manifest(path, rows):
    values=[]
    for src,rel in rows:
        data=src.read_bytes()
        values.extend((str(src),rel,str(len(data)),f"{zlib.crc32(data):08x}"))
    path.write_bytes(b"\0".join(os.fsencode(v) for v in values)+b"\0")
def invoke(path,m,*opts,ok=True):
    r=subprocess.run([sys.executable,str(H/"drive.py"),str(path),str(m),*opts],
                     capture_output=True,text=True,timeout=240)
    ready=any(l.startswith("READY ") for l in r.stdout.splitlines())
    if ok:
        assert r.returncode==0 and ready,(r.returncode,r.stdout[-1500:],r.stderr[-1500:])
    else:
        assert r.returncode!=0 and not ready,(r.returncode,r.stdout[-1500:],r.stderr[-1500:])
    return r
@contextmanager
def mounted_readonly(image, mountpoint):
    mountpoint.mkdir()
    proc=subprocess.Popen([str(drive.BACKEND/"fusepfs3"),"--partition","1","--read-only",str(image),str(mountpoint)],
                          stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    try:
        for _ in range(300):
            if os.path.ismount(mountpoint): break
            if proc.poll() is not None: raise RuntimeError("Independent mount exited")
            time.sleep(.05)
        else: raise RuntimeError("Independent mount timed out")
        yield mountpoint
    finally:
        if os.path.ismount(mountpoint):
            subprocess.run(["fusermount3","-u",str(mountpoint)],check=True,timeout=30)
        if proc.poll() is None:
            if not os.path.ismount(mountpoint): proc.wait(timeout=30)
        assert not os.path.ismount(mountpoint)
        mountpoint.rmdir()
def verify_bytes(image,rows,where):
    verified=0
    with mounted_readonly(image,where) as root:
        actual={str(x.relative_to(root)) for x in root.rglob("*") if x.is_file()}
        expected={rel for _,rel in rows}
        assert actual==expected,(actual-expected,expected-actual)
        for src,rel in rows:
            assert digest(src)==digest(root/rel),rel
            verified+=1
        # Readonly doesn't silently allow file writes.
        assert not os.access(root,os.W_OK) or os.statvfs(root).f_flag & os.ST_RDONLY
    drive.verify_image(image)
    j=P(str(image)+".pfs3-undo")
    assert j.is_file() and j.stat().st_size==0
    note(f"PASS independent remount traversal: {verified} exact archive identities and SHA-256, both checkers, clean journal")

assert P("/dev/fuse").exists()
with tempfile.TemporaryDirectory(prefix="dot-whdget-050-") as d:
    base=P(d);host=base/"host";host.mkdir()
    image=base/"collection.hdf";m=base/"manifest";bad=base/"bad";rows=[]
    rng=random.Random(20261230)
    cats=["Games","Demos","Beta Games","Beta Demos","Magazines"]
    for i in range(125):
        category=cats[i%5]
        name=f"Fixture{i:04d}_v1.0.lha"
        if i==124:name="LongName"+"x"*90+".lha"
        src=host/name
        size=0 if i==0 else 16*1024*1024 if i==1 else rng.randint(1,145000)
        src.write_bytes(rng.randbytes(size))
        rows.append((src,f"{category}/{chr(65+i%26)}/{name}"))
    manifest(m,rows)
    total=sum(s.stat().st_size for s,_ in rows)
    r=invoke(image,m,"--mib","256")
    note(f"PASS independent export: {len(rows)} archives, {total} bytes, image logical={image.stat().st_size}, allocated={image.stat().st_blocks*512}")
    assert image.stat().st_blocks*512 < image.stat().st_size//2
    verify_bytes(image,rows,base/"check1")
    before=digest(image)
    r=invoke(image,m,"--existing")
    assert r.stdout.count("already valid")==len(rows)
    assert digest(image)==before
    note("PASS repeat update byte-identical; all existing files skipped")
    # DAT identity stale or source absent: must fail before image write.
    source=host/"stale.lha";source.write_bytes(b"before")
    manifest(bad,[(source,"Games/S/Stale.lha")])
    source.write_bytes(b"after!")
    invoke(image,bad,"--existing",ok=False); assert digest(image)==before
    source.unlink();invoke(image,bad,"--existing",ok=False);assert digest(image)==before
    note("PASS changed and deleted sources refused before mutation")
    conflict=host/"conflict.lha";conflict.write_bytes(b"conflict")
    manifest(bad,[(conflict,rows[2][1])]);invoke(image,bad,"--existing",ok=False);assert digest(image)==before
    note("PASS preflight conflict leaves original image byte-identical")
    # File, symlink, journal links; no destructive behavior, no external paths.
    alias=base/"alias.hdf";alias.symlink_to(image);invoke(alias,m,"--existing",ok=False);alias.unlink()
    os.link(image,alias);invoke(alias,m,"--existing",ok=False);alias.unlink()
    j=P(str(image)+".pfs3-undo");j.unlink()
    sentinel=base/"sentinel";sentinel.write_bytes(b"unrelated fixture")
    j.symlink_to(sentinel);invoke(image,m,"--existing",ok=False);assert j.is_symlink();j.unlink()
    os.link(sentinel,j);invoke(image,m,"--existing",ok=False);assert j.stat().st_nlink==2;j.unlink()
    j.write_bytes(b"pending fixture");invoke(image,m,"--existing",ok=False);assert j.read_bytes()==b"pending fixture";j.unlink()
    j.touch();assert sentinel.read_bytes()==b"unrelated fixture" and digest(image)==before
    note("PASS linked image and symlink/hardlink/pending journal refusal; clean empty journal restored for disposable fixture")
    # Directory/file and case collisions, plus unsupported raw/multi.
    manifest(bad,[(rows[2][0],"Games/Clash.lha"),(rows[3][0],"games/clash.lha")])
    invoke(base/"case.hdf",bad,"--mib","64",ok=False);assert not (base/"case.hdf").exists()
    manifest(bad,[(rows[2][0],"Games/Folder"),(rows[3][0],"Games/Folder/File.lha")])
    invoke(base/"collision.hdf",bad,"--mib","64",ok=False);assert not (base/"collision.hdf").exists()
    raw=base/"raw.hdf";drive.hdf.create(raw,[("Raw",64,False)],raw=True)
    raw_before=digest(raw);invoke(raw,m,"--existing",ok=False);assert digest(raw)==raw_before
    multi=base/"multi.hdf";drive.hdf.create(multi,[("One",32,False),("Two",32,False)])
    multi_before=digest(multi);invoke(multi,m,"--existing",ok=False);assert digest(multi)==multi_before
    note("PASS path collision and unsupported raw/multipartition refused")
    # Capacity and host-space guards, deterministic simulated full host.
    extra=host/"extra.lha";extra.write_bytes(b"x" * 262144)
    manifest(bad,[(extra,"Games/X/Extra.lha")])
    usage=shutil.disk_usage(base)
    args=SimpleNamespace(image=str(base/"host-full.hdf"),manifest=str(bad),existing=False,mib=64,hardware=False,volume="WHDLoad")
    with patch.object(drive.shutil,"disk_usage",return_value=type(usage)(usage.total,usage.used,0)):
        try:drive.export(args)
        except ValueError as e:assert "host free space" in str(e)
        else:raise AssertionError("Host space refusal missing")
    assert not P(args.image).exists()
    note("PASS simulated host space exhaustion refused before image creation")
    # A cooperating existing mount with shared lock should block write.
    held=base/"held"
    with mounted_readonly(image,held):
        r=invoke(image,bad,"--existing",ok=False)
    assert digest(image)==before
    note("PASS competing read-only mount prevents writable export")
    # Mount loss at documented check-to-copy boundary. Only a disposable
    # image/temporary directory is involved; never touch arbitrary mounts.
    fault_image=base/"fault.hdf";drive.hdf.create(fault_image,[("Fault",64,False)])
    fault_mount=base/"fault-mount";fault_mount.mkdir()
    orig_run_copy=drive.run_copy;unmounted=False
    copy_result=None
    def inject(mode,root,source,rel,size,crc,cancellable=True):
        global unmounted,copy_result
        if mode=="copy" and not unmounted and P(root)==fault_mount:
            subprocess.run(["fusermount3","-u",str(root)],check=True,timeout=30)
            assert not os.path.ismount(root);unmounted=True
            try:
                copy_result=orig_run_copy(mode,root,source,rel,size,crc,cancellable)
            except Exception as e:
                copy_result=repr(e);raise
            return copy_result
        return orig_run_copy(mode,root,source,rel,size,crc,cancellable)
    args=SimpleNamespace(image=str(fault_image),manifest=str(bad),existing=True,mib=64,hardware=False,volume="Fault")
    result="returned success"
    with patch.object(drive.tempfile,"mkdtemp",return_value=str(fault_mount)),patch.object(drive,"run_copy",side_effect=inject):
        try:drive.export(args)
        except Exception as e:result=repr(e)
    assert unmounted,"fault not injected"
    assert not os.path.ismount(fault_mount),"fault test unexpectedly left live mount; preserve and stop"
    stray=[str(p.relative_to(fault_mount)) for p in fault_mount.rglob("*") if p.is_file()]
    if stray:
        failures.append("Mount lost immediately before C copy: archive copied into underlying host mount directory; exporter failed later rather than preventing write.")
        note(f"FAIL mount-loss guard: copy={copy_result}, result={result}, stray={stray}")
        for p in fault_mount.rglob("*"):
            if p.is_file(): note(f"Stray fixture SHA256: {digest(p)}")
    else:
        assert result!="returned success";note("PASS mount loss prevents host writes and READY")
    drive.verify_image(fault_image)
    verify_bytes(image,rows,base/"check2")
    note("PASS original independent stress image and source data intact")
note(f"INDEPENDENT RESULT: {len(failures)} finding(s)")
for f in failures:note(f)
sys.exit(1 if failures else 0)

