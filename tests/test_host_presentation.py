"""Portable tests of the actual host boundary; no game, SDL, GPU or Wine."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HostPresentation(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='host-presentation-', dir=os.environ.get('AGENT_RUN_DIR'))
        cls.out = Path(cls.temp.name)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        if not compiler:
            raise RuntimeError('a C++20 compiler is required')
        cls.binary = cls.out / 'presentation-cpu'
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                  '-I' + str(ROOT / 'native'),
                                  '-I' + str(ROOT / 'upstream/runtime/host'),
                                  str(ROOT / 'tests/host_presentation_cpu.cpp'),
                                  '-o', str(cls.binary)], check=True, timeout=120)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_real_boundary_and_persistent_settings(self):
        result = subprocess.run([str(self.binary), str(self.out)], text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS', result.stdout)

    def test_ui_consumers_share_one_preset_owner(self):
        owner = ROOT / 'native/at1_player_settings.hpp'
        self.assertEqual(owner.read_bytes(), (ROOT / 'upstream/runtime/host/at1_player_settings.hpp').read_bytes())
        frontend = (ROOT / 'native/at1_launcher_frontend.cpp').read_text()
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('at1_player_settings::presentation_rates', frontend)
        self.assertIn('combo(settings, presentation_labels, fps_id', frontend)
        self.assertIn('host_settings::cycle(g_settings.draft.fps,step,at1_player_settings::presentation_rates)', host)


if __name__ == '__main__':
    unittest.main()
