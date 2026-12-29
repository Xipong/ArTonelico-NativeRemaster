"""Build a complete offline notice directory from a pinned crate in a Cargo cache."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class Notices(unittest.TestCase):
    def test_publish_offline_notices_and_refuse_incomplete_lock(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary) / 'relocated source'
            script = project / 'tools/ci_vulkan_notices.py'
            script.parent.mkdir(parents=True)
            shutil.copyfile(ROOT / 'tools/ci_vulkan_notices.py', script)
            headers = Path('upstream/runtime/core/licenses/renderer')
            shutil.copytree(ROOT / headers, project / headers)
            cache = project / 'cargo'
            crate = cache / 'registry/cache/local/ash-1.0.0.crate'
            crate.parent.mkdir(parents=True)
            texts = {'LICENSE-MIT': 'Fixture MIT license', 'LICENSE-APACHE': 'Fixture Apache license',
                     'Cargo.toml': '[package]\nname="ash"\nlicense="MIT OR Apache-2.0"\nauthors=["Test author"]\n'}
            with tarfile.open(crate, 'w:gz') as tar:
                for name, text in texts.items():
                    data = text.encode()
                    info = tarfile.TarInfo('ash-1.0.0/' + name)
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
            checksum = hashlib.sha256(crate.read_bytes()).hexdigest()
            lock = project / 'upstream/runtime/core/engine/vulkan/Cargo.lock'
            lock.parent.mkdir(parents=True)
            lock.write_text('[[package]]\nname="at1-vulkan"\nversion="1.0.0"\n'
                            '[[package]]\nname="ash"\nversion="1.0.0"\n'
                            'source="registry+https://github.com/rust-lang/crates.io-index"\n'
                            f'checksum="{checksum}"\n')

            def publish(out):
                return subprocess.run([sys.executable, script, out], cwd=project,
                                      env=dict(os.environ, CARGO_HOME=str(cache)),
                                      capture_output=True, text=True)

            out = project / 'output'
            result = publish(out)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((out / 'LICENSE.MIT.txt').read_text(), texts['LICENSE-MIT'])
            self.assertEqual((out / 'LICENSE.APACHE.txt').read_text(), texts['LICENSE-APACHE'])
            notice = (out / 'NOTICE.txt').read_text(encoding='utf-8')
            self.assertIn('Test author', notice)
            for name in ('LICENSE.MIT', 'LICENSE.BSD-3-Clause'):
                self.assertEqual(notice.count((ROOT / headers / name).read_text(encoding='utf-8')), 1)
            receipt = json.loads((out / 'source-inventory.txt').read_text())
            self.assertEqual(receipt['packages'][0]['sha256'], checksum)
            self.assertEqual(receipt['cargo_lock_sha256'], hashlib.sha256(lock.read_bytes()).hexdigest())

            license_path = project / headers / 'LICENSE.BSD-3-Clause'
            for label, content in [('missing', None), ('empty', '  ')]:
                if content is None:
                    license_path.unlink()
                else:
                    license_path.write_text(content)
                refused = project / label
                self.assertNotEqual(publish(refused).returncode, 0)
                self.assertFalse(refused.exists())
            shutil.copyfile(ROOT / headers / license_path.name, license_path)

            lock.write_text(lock.read_text().replace('at1-vulkan', 'unbound-project'))
            refused = project / 'refused'
            self.assertNotEqual(publish(refused).returncode, 0)
            self.assertFalse(refused.exists())


if __name__ == '__main__':
    unittest.main()
