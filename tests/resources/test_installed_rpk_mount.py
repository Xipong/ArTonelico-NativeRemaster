"""Exercise the retail layout/loose asset integration without modifying a retail tree."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(os.getenv('AT1_INSTALLED_TEST_DATA'), 'requires retail component tree')
class MountTests(unittest.TestCase):
    def test_split_assets_are_the_only_rpk_backing(self):
        retail = Path(os.environ['AT1_INSTALLED_TEST_DATA'])
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            root = temp / 'install'; root.mkdir()
            index = root / 'disc.at1layout'
            shutil.copyfile(retail / index.name, index)
            source = retail / 'assets/RPK.BIN'
            # Unrelated extents are size-only sparse fixtures. The actual index,
            # split table and every byte read from the RPK extent are retail.
            for line in index.read_text().splitlines()[2:]:
                _, size, _, name = line.split('\t')
                p = root / name; p.parent.mkdir(parents=True, exist_ok=True)
                if name != 'assets/RPK.BIN':
                    with p.open('xb') as f: f.truncate(int(size))
            subprocess.run([sys.executable, '-B', PROJECT/'tools/install_rpk_assets.py', '--elf', retail/'boot.elf', '--source', source, '--output', root/'assets/rpk'], check=True, stdout=subprocess.DEVNULL)
            exe = temp/'mount'; subprocess.run(['g++', '-std=c++20', '-O2', '-I', PROJECT/'native', PROJECT/'tests/resources/installed_rpk_mount.cpp', PROJECT/'native/at1_game_data_layout.cpp', '-o', exe], check=True)
            cmd = [exe, index, source]
            subprocess.run(cmd, check=True)
            (root/'assets/RPK.BIN').touch()
            refused = subprocess.run(cmd, capture_output=True, text=True)
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn('ambiguous RPK', refused.stderr)
