"""Notice extraction tests; no network and no crate execution."""
import importlib.util
import io
from pathlib import Path
import tarfile
import unittest
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('ci_wgpu_notices',ROOT/'tools/ci_wgpu_notices.py')
ci=importlib.util.module_from_spec(spec);spec.loader.exec_module(ci)
def archive(files):
    out=io.BytesIO()
    with tarfile.open(fileobj=out,mode='w:gz') as t:
        for name,text in files.items():
            data=text.encode();m=tarfile.TarInfo(name);m.size=len(data);t.addfile(m,io.BytesIO(data))
    return out.getvalue()
class Notices(unittest.TestCase):
    def test_declared_legal_text_and_attribution(self):
        data=archive({'demo-1.0.0/Cargo.toml':'[package]\nname="demo"\nlicense="MIT"\nauthors=["Example"]\n', 'demo-1.0.0/LICENSE':'Example license terms','demo-1.0.0/build.rs':'never execute'})
        with patch.object(ci,'get',return_value=data):r=ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
        self.assertEqual(r['authors'],['Example']);self.assertEqual(r['texts'],[('demo-1.0.0/LICENSE','Example license terms')])
    def test_unknown_source_refused(self):
        with self.assertRaises(ValueError):ci.collect_package({'name':'demo','version':'1.0.0','source':'git+untrusted'})
    def test_missing_legal_text_refused(self):
        with patch.object(ci,'get',return_value=archive({'demo-1.0.0/Cargo.toml':'[package]\nname="demo"\n'})):
            with self.assertRaises(ValueError):ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
    def test_checksum_mismatch_refused(self):
        with patch.object(ci.urllib.request,'urlopen',return_value=io.BytesIO(b'wrong')):
            with self.assertRaises(ValueError):ci.get('https://example.invalid','0'*64)
    def test_recovery_has_no_github_api_or_token_dependency(self):
        source=(ROOT/'tools/ci_wgpu_notices.py').read_text()
        self.assertNotIn('api.github.com',source)
        self.assertNotIn('GITHUB_TOKEN',source)
        pins=ci.json.loads((ROOT/'tools/ci_wgpu_legal_pins.json').read_text())
        self.assertEqual(len(pins),12)
        for key,files in pins.items():
            self.assertRegex(key,r'^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+@[0-9a-f]{40}$')
            for path,sha in files.items():
                self.assertNotIn('..',ci.PurePosixPath(path).parts)
                self.assertRegex(sha,r'^[0-9a-f]{64}$')
    def test_unreviewed_recovery_refused(self):
        data=archive({'demo-1.0.0/Cargo.toml':'[package]\nname="demo"\nrepository="https://github.com/example/demo"\n', 'demo-1.0.0/.cargo_vcs_info.json':'{"git":{"sha1":"'+'a'*40+'"}}'})
        with patch.object(ci,'get',return_value=data):
            with self.assertRaisesRegex(ValueError,'unreviewed upstream'):
                ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
    def test_archive_traversal_refused(self):
        with patch.object(ci,'get',return_value=archive({'../LICENSE':'bad'})):
            with self.assertRaises(ValueError):ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
if __name__=='__main__':unittest.main()
