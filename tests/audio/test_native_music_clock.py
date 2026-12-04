"""Portable passive clock/command contract tests; no retail assets or device."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

P = Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(P / 'tests'))

class MusicClock(unittest.TestCase):
    def test_existing_bounded_capture_with_clock(self):
        spec=importlib.util.spec_from_file_location('capture',P/'tests/native_music_trace_acceptance.py')
        capture=importlib.util.module_from_spec(spec);spec.loader.exec_module(capture)
        with tempfile.TemporaryDirectory() as d:
            for sanitizer in (False,True):
                exe=Path(d)/('trace-'+str(sanitizer))
                flags=['-fsanitize=undefined','-fno-sanitize-recover=all'] if sanitizer else []
                subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror',*flags,
                    '-I'+str(P/'native'),'-I'+str(P/'upstream/runtime/runtime/include'),
                    str(P/'tests/native_music_trace.cpp'),str(P/'native/at1_native_music.cpp'),'-o',str(exe)],check=True)
                for mode in capture.MODES:
                    with self.subTest(sanitizer=sanitizer,mode=mode):
                        result=subprocess.run([str(exe),mode],capture_output=True,check=True,timeout=30)
                        capture.consume(mode,result.stdout)

    def test_actual_pipe_and_window_adapter(self):
        from sdl_host_build import build, RUNTIME
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder)/'clock'
            build(exe, Path(__file__).with_name('native_music_clock_pipe.cpp'), RUNTIME/'host/stretch.cpp', sanitize=True)
            subprocess.run([exe], check=True, timeout=30)

    def test_local_summary(self):
        spec=importlib.util.spec_from_file_location('summary',P/'tools/summarize_music_trace.py')
        module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        events = [
            {'ordinal': 7, 'pc': 0x1482D0, 'clock': {'timeline_valid': True, 'pipe_valid': False}},
            {'ordinal': 10, 'pc': 0x3A7E0C, 'argument_handle': {'raw_hex': '1234'},
             'clock': {'timeline_valid': True, 'pipe_valid': True, 'ee_ticks': 2048}},
        ]
        trace = {'format': 'at1-cri-passive-v2', 'events': events, 'observed': 11,
                 'retained': 2, 'loss': {'poll_coalesced': 9}, 'elf_sha256': module.ELF_SHA256}
        result = module.summarize(trace)
        self.assertEqual(result['hook_counts']['game_play'], 1)
        self.assertEqual(result['hook_counts']['time'], 1)
        self.assertEqual(result['hook_counts']['volume'], 0)
        self.assertEqual(result['pipe_snapshots'], 1)
        self.assertEqual(result['last_clock']['ee_ticks'], 2048)
        self.assertNotIn('raw_hex', json.dumps(result))
        with self.assertRaises(ValueError):
            module.summarize({**trace, 'events': events[::-1]})
        with self.assertRaises(ValueError):
            module.summarize({**trace, 'format': 'at1-adxt-passive-v1'})

if __name__=='__main__':unittest.main()
