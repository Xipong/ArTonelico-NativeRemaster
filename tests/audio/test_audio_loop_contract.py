"""Execute the real loop mapper; invalid transitions must reject PCM admission."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class LoopContract(unittest.TestCase):
    def test_actual_mapper_and_rejected_discontinuities(self):
        runtime = ROOT / 'upstream/runtime/runtime'
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            for source in (ROOT / 'native').glob('at1_audio_*.inc'):
                shutil.copy2(source, folder / source.name)
            shutil.copy2(ROOT / 'native/at1_native_music.cpp', folder / 'at1_native_music.cpp')
            loop = folder / 'at1_audio_loop.inc'
            original = loop.read_text()
            exe = folder / 'mapper'
            command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
                       '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                       '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native'),
                       '-I' + str(runtime / 'include'),
                       str(ROOT / 'tests/audio/native_music_loop_mapper_cpu.cpp'),
                       str(folder / 'at1_native_music.cpp'), '-o', str(exe)]
            def run(contents):
                loop.write_text(contents)
                subprocess.run(command, check=True, timeout=90)
                return subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
            actual = run(original)
            self.assertEqual(actual.returncode, 0, actual.stdout + actual.stderr)
            for name, target, replacement in (
                ('discontinuity', 'if(e.reason!=0&&e.reason!=5)return fail();',
                 '/* mutation: admit discontinuous PCM */'),
                ('intro seek', 't[5]!=(intro ? 0u : start_byte)+std::uint64_t(segment/32)*36',
                 '(!intro && t[5]!=start_byte+std::uint64_t(segment/32)*36)'),
            ):
                with self.subTest(mutant=name):
                    self.assertEqual(original.count(target), 1, 'mutation must reach its intended input')
                    mutant = run(original.replace(target, replacement, 1))
                    self.assertNotEqual(mutant.returncode, 0,
                                        'wrong mapping must change the executable result')


if __name__ == '__main__':
    unittest.main()
