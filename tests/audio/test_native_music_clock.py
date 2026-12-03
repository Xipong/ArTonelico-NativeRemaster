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
        window=(P/'upstream/runtime/host/window.cpp').read_text()
        start=window.index('ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {')
        body=window[start:window.index('\nbool open_window(',start)]
        with tempfile.TemporaryDirectory() as d:
            d=Path(d);(d/'music_clock_window.inc').write_text(body)
            exe=d/'pipe'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-pthread','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(d),
                '-I'+str(P/'native'),'-I'+str(P/'upstream/runtime/runtime/include'),
                '-I'+str(P/'upstream/runtime/host'),str(P/'tests/audio/native_music_clock_pipe.cpp'),
                str(P/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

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

    def test_production_binding(self):
        main=(P/'upstream/runtime/host/main.cpp').read_text()
        # Compile the unchanged opt-in block; either the explicit trace request or
        # original-cue capture must register the host's actual clock callback.
        start = main.index('} music_trace;') + len('} music_trace;')
        stop = main.index('\n        }\n', start) + len('\n        }\n')
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / 'music_clock_host.inc').write_text(main[start:stop])
            exe = folder / 'host-clock'
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_WINDOW',
                            '-Wall', '-Wextra', '-Werror', '-I' + str(folder), '-I' + str(P/'native'),
                            '-I' + str(P/'upstream/runtime/runtime/include'),
                            str(P/'tests/audio/test_native_music_clock_host.cpp'), '-o', str(exe)], check=True)
            for cue, flag, enabled in [('0','0','0'), ('1','0','1'), ('0','1','1'), ('1','1','1')]:
                subprocess.run([str(exe), str(folder), cue, enabled], check=True,
                               env={**os.environ, 'AT1_NATIVE_MUSIC_TRACE': flag})

if __name__=='__main__':unittest.main()
