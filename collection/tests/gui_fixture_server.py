"""Loopback-only synthetic archives for actual GUI downloads."""
from pathlib import Path
from http.server import ThreadingHTTPServer, SimpleHTTPRequestHandler
import functools, sys, time, zlib, xml.etree.ElementTree as ET
root=Path(sys.argv[1])
server=root/'server'
server.mkdir()
doc=ET.Element('datafile')
for name, expected, actual in [
    ('Direct_v1.0_1234.lha', b'old archive', b'old archive'),
    ('Direct_v2.0_1234.lha', b'new archive', b'new archive'),
    ('Bad_v1.0.lha', b'good', b'bad!'),
    ('Slow_v1.0.lha', b'x'*(4*1024**2), b'x'*(4*1024**2))]:
    machine=ET.SubElement(doc,'machine',name=name[:-4])
    ET.SubElement(machine,'rom',name=name,size=str(len(expected)),crc=f'{zlib.crc32(expected):08x}')
    (server/name).write_bytes(actual)
ET.ElementTree(doc).write(root/'direct.dat',encoding='utf-8',xml_declaration=True)
class SlowHandler(SimpleHTTPRequestHandler):
    def copyfile(self, source, outputfile):
        if self.path.endswith('Slow_v1.0.lha'):
            try:
                while data:=source.read(32768):
                    outputfile.write(data)
                    time.sleep(.04)
            except (BrokenPipeError, ConnectionResetError):
                pass
        else:
            super().copyfile(source, outputfile)
httpd=ThreadingHTTPServer(('127.0.0.1',0),functools.partial(SlowHandler,directory=str(server)))
(root/'port').write_text(str(httpd.server_port))
httpd.serve_forever()
