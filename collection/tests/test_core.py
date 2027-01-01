import pathlib, subprocess, tempfile, unittest, zipfile, zlib
BINARY = pathlib.Path(__file__).resolve().parents[1] / 'whdget'
def entry(name, content, reverse=False):
    crc = f'{zlib.crc32(content):08x}'
    attrs = f'crc="{crc}" size="{len(content)}" name="{name}"' if reverse else f'name="{name}" size="{len(content)}" crc="{crc}"'
    return f'<machine name="A"><rom {attrs}/></machine>'
def xml(*items): return '<datafile>' + ''.join(items) + '</datafile>'
class CoreTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)
        self.data = self.root / 'test.dat'
        self.collection = self.root / 'collection'; self.collection.mkdir()
        self.data.write_text(xml(entry('Alpha.lha', b'aaa', True), entry('Beta_AGA.lha', b'bbb'), entry('2disk.lha', b'ccc')))
    def tearDown(self): self.tmp.cleanup()
    def run_cli(self, *args, success=True):
        p = subprocess.run([str(BINARY),*map(str,args)], capture_output=True,text=True)
        self.assertEqual(p.returncode, 0 if success else 1, p.stderr)
        self.assertNotIn("Sanitizer",p.stderr)
        self.assertNotIn("runtime error:",p.stderr)
        return p.stdout
    def test_catalogue_order_and_attribute_order(self):
        r= self.run_cli('catalogue', self.data)
        self.assertEqual([l.split('\t')[1] for l in r.splitlines()], ['2disk.lha','Alpha.lha','Beta_AGA.lha'])
        self.assertIn('Alpha.lha\t3\t',r)
    def test_zip(self):
        z=self.root/'cat.zip'
        with zipfile.ZipFile(z,'w') as f: f.writestr('Games.dat',self.data.read_bytes())
        self.assertEqual(self.run_cli('catalogue',z),self.run_cli('catalogue',self.data))
    def test_bad_xml_not_partial(self):
        self.data.write_text(xml(entry('Alpha.lha',b'a'), '<machine><rom name="Bad.lha" size="1"/></machine>'))
        self.assertEqual(self.run_cli('catalogue', self.data,success=False),'')
    def test_conflicting_duplicate(self):
        self.data.write_text(xml(entry('Alpha.lha',b'a'),entry('Alpha.lha',b'b')))
        self.assertEqual(self.run_cli('catalogue',self.data,success=False),'')
    def test_unsafe_names(self):
        for name in ('../bad.lha','dir/bad.lha','C:bad.lha','bad\\name.lha'):
            self.data.write_text(xml(entry(name,b'a')))
            self.assertEqual(self.run_cli('catalogue',self.data,success=False),'')
    def test_inventory(self):
        sub=self.collection/'sub'; sub.mkdir(); (sub/'Alpha.lha').write_bytes(b'aaa')
        (self.collection/'Beta_AGA.lha').write_bytes(b'xyz')
        result=self.run_cli('scan',self.data,self.collection)
        self.assertIn('Alpha.lha\t3\t',result)
        states={line.split('\t')[1]:line.split('\t')[-1] for line in result.splitlines()}
        self.assertEqual(states,{'Alpha.lha':'valid','Beta_AGA.lha':'wrong-crc','2disk.lha':'missing'})
        (self.collection/'2disk.lha').write_bytes(b'long')
        self.assertIn('wrong-size',self.run_cli('scan',self.data,self.collection))
    def test_duplicate_and_symlink(self):
        (self.collection/'Alpha.lha').write_bytes(b'aaa')
        sub=self.collection/'sub'; sub.mkdir(); (sub/'Alpha.lha').write_bytes(b'aaa')
        (self.collection/'2disk.lha').symlink_to(self.collection/'Alpha.lha')
        r=self.run_cli('scan',self.data,self.collection)
        self.assertIn('duplicate',r)
        self.assertIn('missing',r)
    def test_plan(self):
        (self.collection/'Alpha.lha').write_bytes(b'aaa')
        r=self.run_cli('plan',self.data,self.collection,'alphabetical')
        self.assertIn('Games/0-9/2disk.lha',r); self.assertIn('Games/B/Beta_AGA.lha',r);self.assertNotIn('Alpha.lha',r)
        self.assertEqual(sorted(p.name for p in self.collection.iterdir()),['Alpha.lha'])
    def test_invalid_zip_path(self):
        z=self.root/'bad.zip'
        with zipfile.ZipFile(z,'w') as f: f.writestr('../Games.dat',self.data.read_bytes())
        self.assertEqual(self.run_cli('catalogue',z,success=False),'')
    def test_byte_limit_and_crc_syntax(self):
        for size,crc in [('18446744073709551616','00000000'),('-1','00000000'),('1','not-a-crc')]:
            self.data.write_text(xml(f'<machine><rom name="x.lha" size="{size}" crc="{crc}"/></machine>'))
            self.assertEqual(self.run_cli('catalogue',self.data,success=False),'')
    def test_mixed_valid_invalid_zip(self):
        z=self.root/'bad.zip'
        with zipfile.ZipFile(z,'w') as f:
            f.writestr('good.dat',self.data.read_bytes())
            f.writestr('bad.dat','<datafile>')
        self.assertEqual(self.run_cli('catalogue',z,success=False),'')
    def test_category(self):
        self.assertTrue(self.run_cli('catalogue',self.data,'Beta Demos').startswith('Beta Demos\t'))
    def test_empty_catalogue_and_collection_unchanged(self):
        self.data.write_text('<datafile></datafile>')
        self.assertEqual(self.run_cli('scan',self.data,self.collection,success=False),'')
        self.assertEqual(list(self.collection.iterdir()),[])
if __name__=='__main__': unittest.main()
