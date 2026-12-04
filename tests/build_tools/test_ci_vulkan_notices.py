"""Notice extraction tests; no network and no crate execution."""
import importlib.util
import io
import hashlib
import os
import tempfile
from pathlib import Path
import tarfile
import unittest
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('ci_vulkan_notices',ROOT/'tools/ci_vulkan_notices.py')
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
    def test_exact_git_source_exports_verified_metadata_and_licenses(self):
        commit = 'a' * 40
        files = {
            'demo/Cargo.toml': b'[package]\nname="demo"\nversion="1.0.0"\nlicense="MIT"\nauthors=["Example"]\n',
            'LICENSE-MIT': b'Example terms\n',
        }
        pins = {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}
        package = {'name': 'demo', 'version': '1.0.0',
                   'source': f'git+https://github.com/example/demo?rev={commit}#{commit}'}
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / 'ci_vulkan_legal_pins.json').write_text(ci.json.dumps({f'example/demo@{commit}': pins}))
            def fetch(url, **kwargs):
                prefix = f'https://raw.githubusercontent.com/example/demo/{commit}/'
                self.assertTrue(url.startswith(prefix))
                return io.BytesIO(files[url.removeprefix(prefix)])
            with patch.object(ci, '__file__', str(root / 'notice.py')), \
                    patch.dict(os.environ, {'CARGO_HOME': str(root / 'cargo')}), \
                    patch.object(ci.urllib.request, 'urlopen', side_effect=fetch):
                result = ci.collect_package(package)
                self.assertEqual(result['authors'], ['Example'])
                self.assertEqual(result['files_sha256'], pins)
                self.assertEqual(result['texts'], [(f'https://github.com/example/demo/blob/{commit}/LICENSE-MIT', 'Example terms\n')])
                with self.assertRaisesRegex(ValueError, 'identity mismatch'):
                    ci.collect_package({**package, 'version': '2.0.0'})
                with self.assertRaisesRegex(ValueError, 'unsupported notice source'):
                    ci.collect_package({**package, 'source': package['source'].replace('?rev='+commit, '?rev=main')})
                files['LICENSE-MIT'] = b'changed terms'
                with self.assertRaisesRegex(ValueError, 'checksum'):
                    ci.collect_package(package)
    def test_git_source_reuses_only_hash_verified_cargo_files(self):
        data = b'Cached license\n'
        sha = hashlib.sha256(data).hexdigest()
        url = 'https://raw.githubusercontent.com/example/demo/' + 'a' * 40 + '/LICENSE'
        with tempfile.TemporaryDirectory() as d:
            cached = Path(d) / 'git/checkouts/demo-123/abcdefg/LICENSE'
            cached.parent.mkdir(parents=True)
            cached.write_bytes(data)
            with patch.dict(os.environ, {'CARGO_HOME': d}), patch.object(ci.urllib.request, 'urlopen') as network:
                self.assertEqual(ci.get(url, sha), data)
                network.assert_not_called()
            cached.write_bytes(b'changed')
            with patch.dict(os.environ, {'CARGO_HOME': d}), \
                    patch.object(ci.urllib.request, 'urlopen', return_value=io.BytesIO(data)) as network:
                self.assertEqual(ci.get(url, sha), data)
                network.assert_called_once()
    def test_missing_legal_text_refused(self):
        with patch.object(ci,'get',return_value=archive({'demo-1.0.0/Cargo.toml':'[package]\nname="demo"\n'})):
            with self.assertRaises(ValueError):ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
    def test_checksum_mismatch_refused(self):
        with patch.object(ci.urllib.request,'urlopen',return_value=io.BytesIO(b'wrong')):
            with self.assertRaises(ValueError):ci.get('https://example.invalid','0'*64)
    def test_missing_crate_notice_recovers_verified_text_without_credentials(self):
        commit = 'a' * 40
        legal = b'Fixture license and author attribution\n'
        crate = archive({
            'demo-1.0.0/Cargo.toml': '[package]\nname="demo"\nrepository="https://github.com/example/demo"\n',
            'demo-1.0.0/.cargo_vcs_info.json': ci.json.dumps({'git': {'sha1': commit}}),
        })
        expected = {
            'https://static.crates.io/crates/demo/demo-1.0.0.crate': crate,
            f'https://raw.githubusercontent.com/example/demo/{commit}/LICENSE': legal,
        }
        requested = []
        def fetch(url, **kwargs):
            self.assertIn(url, expected)
            requested.append(url)
            return io.BytesIO(expected[url])
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / 'ci_vulkan_legal_pins.json').write_text(ci.json.dumps({
                f'example/demo@{commit}': {'LICENSE': hashlib.sha256(legal).hexdigest()},
            }))
            with patch.object(ci, '__file__', str(root / 'notice.py')), \
                    patch.dict(os.environ, {}, clear=True), \
                    patch.object(ci.urllib.request, 'urlopen', side_effect=fetch):
                result = ci.collect_package({'name': 'demo', 'version': '1.0.0',
                    'source': 'registry+https://github.com/rust-lang/crates.io-index',
                    'checksum': hashlib.sha256(crate).hexdigest()})
        self.assertEqual(result['texts'], [
            (f'https://github.com/example/demo/blob/{commit}/LICENSE', legal.decode())])
        self.assertEqual(set(requested), set(expected))
    def test_unreviewed_recovery_refused(self):
        data=archive({'demo-1.0.0/Cargo.toml':'[package]\nname="demo"\nrepository="https://github.com/example/demo"\n', 'demo-1.0.0/.cargo_vcs_info.json':'{"git":{"sha1":"'+'a'*40+'"}}'})
        with patch.object(ci,'get',return_value=data):
            with self.assertRaisesRegex(ValueError,'unreviewed upstream'):
                ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
    def test_archive_traversal_refused(self):
        with patch.object(ci,'get',return_value=archive({'../LICENSE':'bad'})):
            with self.assertRaises(ValueError):ci.collect_package({'name':'demo','version':'1.0.0','source':'registry+https://github.com/rust-lang/crates.io-index','checksum':'f'*64})
if __name__=='__main__':unittest.main()
