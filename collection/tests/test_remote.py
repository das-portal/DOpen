import functools, http.server, pathlib, subprocess, tempfile, threading, zipfile
binary = pathlib.Path(__file__).resolve().parents[1] / "test-remote"
class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args): pass
with tempfile.TemporaryDirectory() as temp:
    root = pathlib.Path(temp)
    def data(name): return f'<datafile><machine name="A &amp; B"><rom name="{name}" size="3" crc="f007732d"/></machine></datafile>'
    for date,name in [('2025-01-01','Old.lha'),('2026-12-01','New.lha')]:
        with zipfile.ZipFile(root/f'Games {date}.zip','w') as z: z.writestr('Games.dat',data(name))
    (root/'New.lha').write_bytes(b'aaa')
    (root/'A & B').mkdir(); (root/'A & B'/'New.lha').write_bytes(b'aaa')
    (root/'Commodore Amiga - HD Loaders - Games (2027-01-01).dat').write_text(data('Wrong.lha'))
    (root/'Bad.lha').write_bytes(b'bbb')
    (root/'Large.lha').write_bytes(b'aaaa')
    (root/'Short.lha').write_bytes(b'a')
    (root/'mag.dat').write_text(data('Magazine.lha'))
    (root/'updated.dat').write_text(data('Updated.lha'))
    (root/'bad.dat').write_text('<datafile><invalid/>')
    (root/'Demos 2027-01-01.dat').write_text(data('Wrong.lha'))
    srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),functools.partial(Quiet,directory=temp))
    thread=threading.Thread(target=srv.serve_forever,daemon=True);thread.start()
    try: subprocess.run([binary,f'http://127.0.0.1:{srv.server_port}'],check=True,timeout=30)
    finally: srv.shutdown();srv.server_close();thread.join()

    # A separate loopback FTP fixture, never an external server.
    from pyftpdlib.authorizers import DummyAuthorizer
    from pyftpdlib.handlers import FTPHandler
    from pyftpdlib.servers import FTPServer
    from pyftpdlib.ioloop import IOLoop
    authorizer=DummyAuthorizer();authorizer.add_anonymous(temp, perm="elr")
    class Handler(FTPHandler): pass
    Handler.authorizer=authorizer
    ftp=FTPServer(('127.0.0.1',0),Handler,ioloop=IOLoop())
    thread=threading.Thread(target=lambda: ftp.serve_forever(timeout=0.1,handle_exit=False),daemon=True);thread.start()
    try: subprocess.run([binary,f'ftp://127.0.0.1:{ftp.socket.getsockname()[1]}'],check=True,timeout=30)
    finally: ftp.close_all();thread.join(timeout=5)
