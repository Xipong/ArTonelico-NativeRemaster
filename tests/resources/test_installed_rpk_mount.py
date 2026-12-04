"""Exercise the retail layout/loose asset integration without modifying a retail tree."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(os.getenv('AT1_INSTALLED_TEST_DATA') and os.getenv('AT1_RPK_SOURCE'), 'requires installed game and original RPK witness')
class MountTests(unittest.TestCase):
    def test_split_assets_are_the_only_rpk_backing(self):
        retail = Path(os.environ['AT1_INSTALLED_TEST_DATA'])
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            source = Path(os.environ['AT1_RPK_SOURCE'])
            # Test the canonical installed game against independent archive bytes.
            index = retail / 'disc.at1layout'
            exe = temp/'mount'; subprocess.run(['g++', '-std=c++20', '-O2', '-I', PROJECT/'native', PROJECT/'tests/resources/installed_rpk_mount.cpp', PROJECT/'native/at1_game_data_layout.cpp', '-o', exe], check=True)
            cmd = [exe, index, source]
            subprocess.run(cmd, check=True)
