#!/usr/bin/env python3
"""Private WHDGet drive exporter. No raw filesystem implementation here."""
from contextlib import contextmanager
import argparse
import hashlib
import os
from pathlib import Path
import re
import select
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
DEV = HERE.parent / "vendor/libpfs3"
BACKEND = DEV if DEV.is_dir() else HERE
COPY = HERE.parent / "whdget-drive-copy" if DEV.is_dir() else HERE / "whdget-drive-copy"
sys.path.insert(0, str(BACKEND / "gui"))
import hdf  # exact qualified creator

cancelled = False
active_copy = None

def stop(_sig, _frame):
    global cancelled
    cancelled = True
    if active_copy is not None and active_copy.poll() is None:
        active_copy.terminate()

def check_cancel():
    if cancelled:
        raise InterruptedError("Cancelled — completed verified archives are preserved.")

def command(*args):
    return hdf.run(*args)

def read_manifest(path):
    # Four NUL-separated fields avoid ambiguity in normal Linux filenames.
    data = Path(path).read_bytes().split(b"\0")
    if data[-1] != b"" or (len(data)-1) % 4:
        raise ValueError("Invalid export manifest.")
    result, seen = [], set()
    for n in range(0, len(data)-1, 4):
        source, relative, size, crc = map(os.fsdecode, data[n:n+4])
        parts = relative.split("/")
        if not Path(source).is_absolute() or any(
                not part or part in (".", "..") or len(os.fsencode(part)) > 108
                or not part.isascii() or any(ord(c) < 32 or ord(c) == 127 or c == ":" for c in part)
                for part in parts):
            raise ValueError(f"Unsupported Amiga output name: {relative!r}")
        key = relative.lower()
        if key in seen:
            raise ValueError(f"Case-insensitive destination collision: {relative!r}")
        seen.add(key)
        if not re.fullmatch(r"[0-9]+",size) or not re.fullmatch(r"[0-9a-fA-F]{8}",crc):
            raise ValueError("Invalid archive size or CRC.")
        length = int(size)
        if length >= 2**31:
            raise ValueError("Archive exceeds classic PFS compatibility limit.")
        result.append((source, relative, length, crc))
    for key in seen:
        parts=key.split("/")
        if any("/".join(parts[:n]) in seen for n in range(1,len(parts))):
            raise ValueError("File and folder destination collision.")
    if not result:
        raise ValueError("No verified archives selected.")
    return result

def image_safe(image, existing):
    # Pinned LibPFS3 deliberately retains a zero-length journal after
    # successful commits. Never unlink it or accept an unsafe/nonempty one.
    try:
        journal = Path(str(image)+".pfs3-undo").lstat()
    except FileNotFoundError:
        pass
    else:
        if not existing or not stat.S_ISREG(journal.st_mode) or journal.st_nlink != 1 or journal.st_size != 0:
            raise ValueError("Pending or unsafe recovery journal. Preserve it and recover using matching LibPFS3 first.")
    if existing:
        st = image.lstat()
        if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1:
            raise ValueError("Existing HDF must be a regular, non-linked image.")
    elif os.path.lexists(image):
        raise FileExistsError("Image already exists. Choose a new filename.")

class ImageIdentity:
    """Keep the selected inode alive across the cooperating backend's mount phases.

    LibPFS3 owns the actual image lock. We do not take a conflicting lock or
    change its journal protocol; the user must close all emulator access.
    """
    def __init__(self, image):
        self.image = image
        self.parent_fd = self.fd = None

    def __enter__(self):
        try:
            image_safe(self.image, True)
            self.parent_fd = os.open(self.image.parent, os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
            self.fd = os.open(self.image.name, os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK, dir_fd=self.parent_fd)
            self.key = self.identity(os.fstat(self.fd))
            self.parent_key = self.identity(os.fstat(self.parent_fd))[:2]
            self.check()
            return self
        except BaseException:
            self.__exit__(None,None,None)
            raise

    @staticmethod
    def identity(st):
        return st.st_dev, st.st_ino, st.st_size

    def check(self, mounted=False):
        if not mounted: image_safe(self.image, True)
        # The active cooperating writer may temporarily have a recovery journal.
        st = self.image.lstat()
        if (self.identity(self.image.parent.stat())[:2] != self.parent_key or
                self.identity(st) != self.key or self.identity(os.fstat(self.fd)) != self.key or
                os.fstat(self.fd).st_nlink != 1):
            raise RuntimeError("Selected HDF identity changed; no further writes. Preserve both images and journals.")

    def check_helper(self, proc):
        self.check()
        # A valid mount must be backed by the originally selected inode,
        # even if its pathname was exchanged while the helper opened it.
        for entry in Path(f"/proc/{proc.pid}/fd").iterdir():
            try:
                st = entry.stat()
                if stat.S_ISREG(st.st_mode) and self.identity(st) == self.key:
                    return
            except FileNotFoundError:
                continue
        raise RuntimeError("PFS helper does not hold the selected HDF identity.")

    def __exit__(self, *_):
        for fd in (self.fd,self.parent_fd):
            if fd is not None:
                os.close(fd)
        self.fd = self.parent_fd = None

def partition_options(image):
    image_safe(image, True)
    result = []
    listing = command(BACKEND / "pfs3tool", "partitions", image)
    if listing.startswith("No RDB found."):
        entries = [("raw", "Raw")]
    else:
        entries = []
        for line in listing.splitlines()[1:]:
            match = re.match(r"^\s*([1-9][0-9]*)\s+(.+?)\s+PFS\\[123]\s+\d+\s+\d+\s+\d+\s+0x[0-9a-fA-F]+$", line)
            if match:
                entries.append(match.groups())
    for idx, device in entries:
        opts = ["--raw"] if idx == "raw" else ["--partition", idx]
        info = command(BACKEND / "pfs3tool", "info", image, *opts)
        values = dict(x.split(":",1) for x in info.splitlines() if ":" in x)
        name = values["Volume name"].strip()
        size = int(values["Partition size"].split()[0])
        options = values["Options"]
        profile = ("Indexed PFS3" + (" + large files" if "LARGEFILE" in options else "")
                   if "INDEXING" in options else "Large-file PFS2" if "LARGEFILE" in options else "Classic PFS1")
        label = f'{device}: {name} — {profile} — {int(size)/1024**2:.0f} MiB'
        result.append((idx, label.replace("\t"," ").replace("\n"," "), profile))
    if not result:
        raise ValueError("No supported PFS partitions.")
    return result

def verify_image(image, identity=None, partition=None):
    image_safe(image, True)
    if identity:
        identity.check()
    choices = partition_options(image)
    if partition is None:
        # Retain the safe legacy CLI default; other volumes require explicit intent.
        if len(choices) != 1 or choices[0][0] != "1" or choices[0][2] != "Classic PFS1":
            raise ValueError("Select an explicit PFS partition (or raw volume).")
        partition = "1"
    partition = str(partition)
    if not any(idx == partition for idx, _, _ in choices):
        raise ValueError("Selected PFS partition was not found.")
    hdf.verify(image, partition)
    if identity:
        identity.check()
    return partition

# A mount ID is obtained from the actual opened directory, not inferred from
# the pathname. The native adapter checks the same identity after opening it
# and keeps its directory descriptor pinned for the complete publication.
mount_guards = {}

def mount_entries(path):
    wanted = os.fsencode(path)
    with open("/proc/self/mountinfo","rb") as f:
        return [line.split() for line in f if re.sub(rb"\\([0-7]{3})",lambda m:bytes([int(m[1],8)]),line.split()[4])==wanted]

def mounted(path):
    return bool(mount_entries(path))

def mount_identity(path):
    fd=os.open(path,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)
    try:
        st=os.fstat(fd)
        match=re.search(r"^mnt_id:\s*(\d+)$",Path(f"/proc/self/fdinfo/{fd}").read_text(),re.M)
        if not match:
            raise RuntimeError("Cannot determine opened mount identity.")
        mount_id=int(match[1])
        for entry in mount_entries(path):
            sep=entry.index(b"-")
            if int(entry[0])==mount_id and entry[sep+1].startswith(b"fuse") and entry[sep+2]==b"FUSEpfs3":
                return mount_id,st.st_dev,st.st_ino
        raise RuntimeError("Private PFS mount was lost or changed.")
    finally:
        os.close(fd)

def assert_mount(path, proc):
    key=mount_guards.get(Path(path))
    if key is None or proc.poll() is not None or mount_identity(path)!=key:
        raise RuntimeError("Private mount was lost or changed; no further files copied.")

def combined(first, later, where):
    return RuntimeError(f"{first}; additionally {where}: {later}")

def mount(image, path, writable, cancellable=True, identity=None, partition="1"):
    image_safe(image, True)
    if identity:
        identity.check()
    argv = [BACKEND / "fusepfs3"]
    if partition != "raw":
        argv += ["--partition", str(partition)]
    argv += ["--read-write", "--no-backup"] if writable else ["--read-only"]
    argv += [str(image), str(path)]
    proc = subprocess.Popen(argv, stdout=sys.stderr, stderr=sys.stderr)
    try:
        for _ in range(300):
            if proc.poll() is not None:
                raise RuntimeError("PFS helper exited before mount.")
            if mounted(path):
                mount_guards[Path(path)]=mount_identity(path)
                if identity:
                    identity.check_helper(proc)
                return proc
            if cancellable:
                check_cancel()
            time.sleep(0.1)
        raise RuntimeError("PFS mount timed out.")
    except BaseException as first:
        try:
            if mounted(path):
                unmount(path, proc)
            else:
                if proc.poll() is None:
                    proc.terminate()
                proc.wait(timeout=30)
        except BaseException as later:
            raise combined(first,later,f"mount cleanup at {path}") from first
        raise

def unmount(path, proc):
    # Never lazy-unmount, remove a live mountpoint, or unmount a foreign mount.
    if mounted(path):
        if mount_guards.get(Path(path)) is None or mount_identity(path)!=mount_guards[Path(path)]:
            raise RuntimeError(f"Mount identity changed; cannot safely unmount. Retained: {path}. Do NOT attach image.")
        result = subprocess.run(["fusermount3", "-u", str(path)], capture_output=True,timeout=30)
        if result.returncode or mounted(path):
            raise RuntimeError(f"Unmount failed. Do NOT attach the image to an emulator. Mount: {path}. "
                               + result.stderr.decode(errors="replace"))
    if proc.wait(timeout=30):
        raise RuntimeError(f"PFS helper did not close cleanly at {path}.")
    mount_guards.pop(Path(path),None)

@contextmanager
def mount_session(image,path,writable,cancellable=True,identity=None,partition="1"):
    proc=mount(image,path,writable,cancellable,identity,partition)
    try:
        yield proc
    except BaseException as first:
        try:
            unmount(path,proc)
        except BaseException as later:
            raise combined(first,later,f"unmount at {path}") from first
        raise
    else:
        unmount(path,proc)

def run_copy(mode, root, source, relative, size, crc, cancellable=True):
    global active_copy
    args=[COPY,mode,str(root),relative,source,str(size),crc]
    if mode=="copy":
        key=mount_guards.get(Path(root))
        if key is None:
            raise RuntimeError("Drive copy has no recorded mount identity.")
        # The C adapter validates its OPENED root and uses only fd-relative paths.
        args[1]="copy-mounted"
        args.extend(map(str,key))
    proc = subprocess.Popen(args,stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if cancellable:
        active_copy = proc
        if cancelled:
            proc.terminate()
    try:
        out, err = proc.communicate()
    finally:
        active_copy = None
    if proc.returncode:
        if cancellable:
            check_cancel()
        raise RuntimeError(f"{relative}: {err.strip() or 'archive verification failed'}")
    return out.strip()

def sha256(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").digest()

def export(args):
    # Fail before creating anything if the kernel cannot provide a real mount.
    if not os.path.exists("/dev/fuse") or not shutil.which("fusermount3"):
        raise RuntimeError("FUSE is unavailable; no image was changed.")
    image = Path(args.image).absolute()
    if image.suffix.lower() == ".bak":
        raise ValueError("Choose a working HDF, not a backup file.")
    if not image.parent.is_dir() or image.parent.resolve() != image.parent:
        raise ValueError("Select a real, absolute output directory.")
    rows = read_manifest(args.manifest)
    existing = args.existing
    image_safe(image, existing)
    if existing:
        with ImageIdentity(image) as identity:
            prepare_export(args,image,rows,identity)
    else:
        prepare_export(args,image,rows,None)

def prepare_export(args,image,rows,identity):
    # Recheck each source with WHDGet's core before making any image changes.
    for source, rel, size, crc in rows:
        check_cancel()
        run_copy("verify", image.parent, source, rel, size, crc)
    required = sum(row[2] for row in rows)
    # Conservative reserve for metadata, transaction journals and sparse allocation.
    reserve = max(16*1024**2, required//10)
    if identity is None:
        if shutil.disk_usage(image.parent).free < required + reserve:
            raise ValueError("Insufficient host free space for the selected archive export and safety reserve.")
        check_cancel()
        if not 8 <= args.mib <= (4095 if args.hardware else 65535):
            raise ValueError("Image capacity is outside the qualified profile limits.")
        if args.mib*1024**2 < required+reserve:
            raise ValueError("Selected image capacity is too small.")
        # Explicitly require the known bundled classic native handler.
        if not (BACKEND / "gui/handlers/pfs3aio").is_file():
            raise ValueError("Pinned native handler is missing.")
        hdf.create(image, [(args.volume,args.mib,False)], hardware=args.hardware)
    if identity is None:
        with ImageIdentity(image) as created:
            export_mounted(image,rows,created,"1")
    else:
        identity.check()
        export_mounted(image,rows,identity,getattr(args,"partition",None))

def export_mounted(image,rows,identity,partition=None):
    partition=verify_image(image,identity,partition)
    check_cancel()
    path = Path(tempfile.mkdtemp(prefix="whdget-pfs-"))
    underlying=path.lstat()
    completed=[]
    failure=None
    try:
        missing=[]
        with mount_session(image,path,False,identity=identity,partition=partition) as proc:
            for source,rel,size,crc in rows:
                check_cancel()
                assert_mount(path,proc)
                if os.path.lexists(path/rel):
                    run_copy("verify",path,str(path/rel),rel,size,crc)
                    if sha256(source)!=sha256(path/rel):
                        raise ValueError(f"Existing archive differs from source: {rel}; nothing replaced.")
                    completed.append((source,rel,size,crc))
                    print(f"PROGRESS {len(completed)} already valid",flush=True)
                else:
                    missing.append((source,rel,size,crc))
                assert_mount(path,proc)
            required=sum(row[2] for row in missing)
            reserve=max(16*1024**2,required//10)
            fs=os.statvfs(path)
            if fs.f_bavail*fs.f_frsize<required:
                raise ValueError("Insufficient logical volume free space.")
        identity.check()
        if shutil.disk_usage(image.parent).free<required+reserve:
            raise ValueError("Insufficient host free space for additions and safety reserve.")
        check_cancel()
        if missing:
            try:
                with mount_session(image,path,True,identity=identity,partition=partition) as proc:
                    for source,rel,size,crc in missing:
                        check_cancel()
                        if shutil.disk_usage(image.parent).free<size+reserve:
                            raise ValueError("Host space reserve reached; completed archives preserved.")
                        identity.check()
                        assert_mount(path,proc)
                        state=run_copy("copy",path,source,rel,size,crc)
                        assert_mount(path,proc)
                        completed.append((source,rel,size,crc))
                        print(f"PROGRESS {len(completed)} {state}",flush=True)
            except Exception as e:
                failure=e
        # Do not attempt any new mount after an unsuccessful unmount.
        if mounted(path) or path in mount_guards:
            raise failure or RuntimeError(f"Mount still active at {path}; do NOT attach the image.")
        try:
            verify_image(image,identity,partition)
            # Verify completed additions after a separate read-only mount,
            # including after cooperative cancellation.
            with mount_session(image,path,False,cancellable=False,identity=identity,partition=partition) as proc:
                for source,rel,size,crc in completed:
                    assert_mount(path,proc)
                    run_copy("verify",path,str(path/rel),rel,size,crc,cancellable=False)
                    if sha256(source)!=sha256(path/rel):
                        raise ValueError(f"Independent byte hash mismatch after remount: {rel}")
                    assert_mount(path,proc)
            verify_image(image,identity,partition)
        except Exception as e:
            if failure:
                raise combined(failure,e,"post-failure verification") from failure
            raise
        if failure:
            raise failure
        check_cancel()
    except BaseException as first:
        try:
            remove_mount_directory(path,underlying)
        except BaseException as later:
            raise combined(first,later,f"cleanup retained {path}") from first
        raise
    else:
        remove_mount_directory(path,underlying)
        print(f"READY {len(completed)} archives verified after remount",flush=True)

def remove_mount_directory(path,underlying):
    if mounted(path) or path in mount_guards:
        raise RuntimeError("Live mount or unconfirmed helper shutdown retained; do NOT attach the image.")
    st=path.lstat()
    if (st.st_dev,st.st_ino)!=(underlying.st_dev,underlying.st_ino) or not stat.S_ISDIR(st.st_mode):
        raise RuntimeError("Mount directory identity changed; retained.")
    # Never recursively remove unexpected host content or a live mount.
    path.rmdir()
    mount_guards.pop(path,None)


def collection_session(args):
    """Keep the actual private FUSE mount alive until the GUI closes stdin.
    Unlike export this accepts an empty image; the C publisher verifies every
    individual transfer against the DAT inside the pinned mount descriptor."""
    if not os.path.exists("/dev/fuse") or not shutil.which("fusermount3"):
        raise RuntimeError("FUSE is unavailable; no image was changed.")
    image = Path(args.image).absolute()
    if image.suffix.lower() == ".bak":
        raise ValueError("Choose a working HDF, not a backup file.")
    if not image.parent.is_dir() or image.parent.resolve() != image.parent:
        raise ValueError("Select a real, absolute image directory.")
    if args.create:
        image_safe(image, False)
        if not 8 <= args.mib <= 65535:
            raise ValueError("Image capacity is outside the supported limits.")
        if shutil.disk_usage(image.parent).free < 16*1024**2:
            raise ValueError("Insufficient host space to create the HDF.")
        check_cancel()
        hdf.create(image, [(args.volume,args.mib,False)], hardware=False)
    else:
        image_safe(image, True)
    with ImageIdentity(image) as identity:
        partition=verify_image(image,identity,"1" if args.create else args.partition)
        path=Path(tempfile.mkdtemp(prefix="whdget-pfs-",dir="/tmp"))
        underlying=path.lstat()
        try:
            with mount_session(image,path,True,identity=identity,partition=partition) as proc:
                identity.check()
                assert_mount(path,proc)
                print("MOUNTED",path,*mount_guards[path],sep="\t",flush=True)
                while not cancelled:
                    assert_mount(path,proc)
                    identity.check(mounted=True)
                    if select.select([sys.stdin],[],[],0.25)[0]:
                        if not os.read(sys.stdin.fileno(),1):
                            break
                # An orderly EOF is the only normal close request. SIGTERM
                # also closes safely (e.g. cancellation during opening).
            verify_image(image,identity,partition)
        except BaseException as first:
            try: remove_mount_directory(path,underlying)
            except BaseException as later: raise combined(first,later,f"cleanup retained {path}") from first
            raise
        else:
            remove_mount_directory(path,underlying)
            print("CLOSED",flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("image")
    parser.add_argument("manifest",nargs="?")
    parser.add_argument("--session",action="store_true")
    parser.add_argument("--list-partitions",action="store_true")
    parser.add_argument("--partition",help="Explicit RDB index or raw volume")
    parser.add_argument("--create",action="store_true")
    parser.add_argument("--volume",default="WHDLoad")
    parser.add_argument("--mib",type=int,default=1024)
    parser.add_argument("--existing",action="store_true",help="Caller confirms backup and no other mounts/emulators.")
    parser.add_argument("--hardware",action="store_true")
    args = parser.parse_args()
    signal.signal(signal.SIGINT,stop)
    signal.signal(signal.SIGTERM,stop)
    try:
        if args.list_partitions:
            for idx,label,_ in partition_options(Path(args.image).absolute()):
                print(idx,label,sep="\t")
        elif args.session:
            if args.create==args.existing: raise ValueError("Choose create or existing HDF.")
            collection_session(args)
        else:
            if not args.manifest or args.create: raise ValueError("Export requires a manifest.")
            export(args)
    except Exception as e:
        print(f"ERROR {e}",file=sys.stdout if args.session else sys.stderr,flush=True)
        return 1
    return 0

if __name__ == "__main__":
    sys.exit(main())
