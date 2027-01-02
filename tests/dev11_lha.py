#!/usr/bin/env python3
"""LHA/archive and blank-document acceptance, local files only."""
import hashlib
import importlib.machinery
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile
import tarfile

helper=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else Path("tools/dopen-lha-helper").resolve()
loader=importlib.machinery.SourceFileLoader("lha_helper",str(helper))
spec=importlib.util.spec_from_loader(loader.name,loader)
lha=importlib.util.module_from_spec(spec)
sys.modules[loader.name]=lha
loader.exec_module(lha)

def run(*args,success=True):
    p=subprocess.run([str(helper),*map(str,args)],capture_output=True,text=True)
    assert (p.returncode==0)==success,(args,p.stdout,p.stderr)
    return p.stdout

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def write_raw(path, entries):
    with path.open("wb") as f:
        for name,data in entries:
            raw=name.encode()
            body=b"-lh0-"+lha.P32(len(data))+lha.P32(len(data))+lha.P32(0x50221882)+b"\x20\0"+bytes([len(raw)])+raw+lha.P16(lha.crc16(data))
            f.write(bytes([len(body),sum(body)&255])+body);f.write(data)
        f.write(b"\0")

with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    source=root/"source";source.mkdir()
    folder=source/"My Drawer";folder.mkdir()
    (folder/"Empty").mkdir()
    (folder/"Nested").mkdir()
    (folder/"Nested"/"MixedCase").write_bytes(b"binary\0\xff"*50000)
    (folder/"Zero").touch()
    (folder/"Nested"/"MixedCase.uaem").write_text("-s-arw-d 2020-01-02 03:04:05.00 Saved comment\n")
    (source/"My Drawer.uaem").write_text("----rwed 2020-01-02 03:04:05.00 Drawer note\n")
    (source/"My Drawer.info").write_bytes(b"icon fixture")
    (source/"add.txt").write_text("second entry")
    for mode in (["store","compress"] if shutil.which("jlha") and shutil.which("lhasa") else ["store"]):
        archive=root/(mode+".lha")
        run("create",archive,mode,folder)
        before=digest(archive)
        listing=run("list",archive)
        assert "Nested/MixedCase" in listing and "Saved comment" in listing and "My Drawer.info" in listing
        assert ".uaem" not in listing
        entries=lha.parse(archive)
        assert any(e.directory and e.name.endswith("Empty") for e in entries)
        if mode=="compress": assert any(e.method not in (b"-lh0-",b"-lhd-") for e in entries)
        run("test",archive)
        dest=root/(mode+"-out");dest.mkdir()
        run("extract",archive,dest)
        assert (dest/"My Drawer/Nested/MixedCase").read_bytes()==(folder/"Nested/MixedCase").read_bytes()
        assert (dest/"My Drawer.info").read_bytes()==b"icon fixture"
        assert (dest/"My Drawer/Empty").is_dir()
        assert (dest/"My Drawer/Zero").stat().st_size==0
        assert (dest/"My Drawer/Nested/MixedCase.uaem").read_text()=="-s-arw-d 2020-01-02 03:04:05.00 Saved comment\n"
        assert (dest/"My Drawer.uaem").read_text().endswith("Drawer note\n")
        assert int((dest/"My Drawer/Nested/MixedCase").stat().st_mtime)==1577934245
        assert int((dest/"My Drawer").stat().st_mtime)==1577934245
        run("extract",archive,dest,success=False)
        run("create",archive,mode,folder,success=False)
        assert digest(archive)==before
        run("add",archive,mode,folder,success=False);assert digest(archive)==before
        original_bytes=archive.read_bytes()
        run("add",archive,mode,source/"add.txt")
        assert archive.read_bytes().startswith(original_bytes[:-1])
        run("test",archive)
        dest2=root/(mode+"-added");dest2.mkdir()
        run("extract",archive,dest2);assert (dest2/"add.txt").read_text()=="second entry"
        run("add",archive,mode,archive,success=False)
        print("PASS",mode,"create/list/test/extract/add, data, directory, native metadata, .info and original bytes")
    # Integrity, path and collision rejection, including directory/file aliases.
    for names in [("../evil",),("/escape",),("DH0:escape",),("same","SAME"),("Dir","Dir/file"),("Dir/a","dir/b")]:
        path=root/"bad.lha";write_raw(path,[(n,b"x") for n in names])
        dest=root/"bad-out";dest.mkdir(exist_ok=True)
        run("extract",path,dest,success=False)
        assert not list(dest.iterdir()) and not (root/"evil").exists()
    path=root/"bad.lha";write_raw(path,[("valid",b"payload")])
    contents=bytearray(path.read_bytes());contents[-2]^=1;path.write_bytes(contents)
    run("test",path,success=False);run("extract",path,root/"bad-out",success=False)
    assert not list((root/"bad-out").iterdir())
    path.write_bytes(contents[:-4]);run("test",path,success=False)
    print("PASS traversal/absolute/device/case collisions, file-drawer collision, corrupt CRC, truncated payload; no partial extraction")
    # Valid empty archives / documents and exclusive creation
    for name,kind in [("Blank.docx","docx"),("Blank.odt","odt"),("Empty.lha","archive"),("Empty.zip","archive"),("Empty.tar.gz","archive")]:
        target=root/name;run("new",target,kind);before=digest(target)
        run("new",target,kind,success=False);assert digest(target)==before
        if name.endswith(".lha"):
            run("test",target)
            run("add",target,"store",source/"add.txt");run("test",target)
        elif name.endswith(".tar.gz"):
            with tarfile.open(target) as t:assert not t.getnames()
        else:
            with zipfile.ZipFile(target) as z:
                assert z.testzip() is None
                if name.endswith(".docx"):assert "word/document.xml" in z.namelist()
                elif name.endswith(".odt"):assert z.read("mimetype")==b"application/vnd.oasis.opendocument.text"
                else:assert not z.namelist()
    print("PASS valid DOCX, ODT, empty LHA, ZIP and TAR.GZ; no overwrite")

if len(sys.argv)>2:
    corpus=Path(sys.argv[2])
    for rel in ("lha_amiga_122/level0.lzh","lha_amiga_122/level1.lzh","lha_amiga_122/level2.lzh","lha_amiga_122/lh0.lzh","lha_amiga_122/lh1.lzh","lha_amiga_122/lh4.lzh","lha_amiga_122/lh5.lzh","lha_amiga_122/lh0_dirs_bug.lzh","lha_amiga_212/level0.lzh","lha_amiga_212/level1.lzh","lha_amiga_212/level2.lzh","lha_amiga_212/lh6.lzh"):
        path=corpus/rel
        run("test",path)
        with tempfile.TemporaryDirectory() as tmp:
            run("extract",path,tmp)
            assert list(Path(tmp).rglob("*"))
            if rel.endswith("lh0_dirs_bug.lzh"):
                assert (Path(tmp)/"MainDir/02_EmptyDir").is_dir()
        print("PASS genuine Amiga LhA",rel)
