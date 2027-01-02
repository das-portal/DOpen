#!/usr/bin/env python3
"""Exercise the exact embedded compound TAR extractor without requiring GTK."""
import ast
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile

source = (Path(__file__).resolve().parents[1] / 'src/tar_safe.h').read_text()
start = source.index('static const char dopen_tar_script[] =')
end = source.index('            ;', start)
script = ''.join(ast.literal_eval(line.strip()) for line in source[start:end].splitlines()[1:])
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    dest = root / 'out'
    dest.mkdir()
    def invoke(archive):
        return subprocess.run(['python3', '-c', script, str(archive), str(dest), 'extract'], capture_output=True)
    archive = root / 'a.tar.gz'
    with tarfile.open(archive, 'w:gz') as tar:
        entry = tarfile.TarInfo('drawer/a.txt')
        entry.size = 5
        tar.addfile(entry, io.BytesIO(b'hello'))
    assert invoke(archive).returncode == 0
    assert (dest / 'drawer/a.txt').read_bytes() == b'hello'
    assert invoke(archive).returncode != 0  # never overwrite
    for name, kind in [('../escape', tarfile.REGTYPE), ('link', tarfile.SYMTYPE), ('/absolute', tarfile.REGTYPE), ('device', tarfile.CHRTYPE)]:
        with tarfile.open(archive, 'w:gz') as tar:
            entry = tarfile.TarInfo(name)
            entry.type = kind
            entry.linkname = '/tmp'
            tar.addfile(entry)
        assert invoke(archive).returncode != 0, name
print('Compound TAR safety tests passed')
