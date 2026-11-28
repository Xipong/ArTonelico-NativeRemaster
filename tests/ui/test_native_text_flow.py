"""The independent planner and its real RAM-to-token dialogue consumer."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class NativeTextFlow(unittest.TestCase):
    def test_flow_and_dialogue_consumer(self):
        with tempfile.TemporaryDirectory() as directory:
            for name in ('native_text_flow_cpu', 'native_text_flow_consumer'):
                binary = Path(directory) / name
                args = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
                        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                        '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                        str(ROOT/'tests'/f'{name}.cpp')]
                if name.endswith('consumer'):
                    args.append(str(ROOT/'native/at1_story_controls.cpp'))
                args += ['-o', str(binary)]
                subprocess.run(args, check=True, timeout=90)
                env = dict(os.environ)
                env['ASAN_OPTIONS'] = env.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
                subprocess.run([str(binary)], check=True, timeout=15, env=env)

    def test_runtime_source_ownership(self):
        name = 'at1_text_flow.hpp'
        self.assertTrue((ROOT/'native'/name).is_file())
        self.assertFalse((ROOT/'upstream/runtime/runtime/include'/name).exists())
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/' + name,
                      (ROOT/'upstream/runtime/CMakeLists.txt').read_text())
        self.assertFalse((ROOT/'upstream/runtime/runtime/src/at1_text_overlay.cpp').exists())
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/at1_text_overlay.cpp',
                      (ROOT/'upstream/runtime/CMakeLists.txt').read_text())

if __name__ == '__main__':
    unittest.main()
