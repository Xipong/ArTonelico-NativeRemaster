"""Portable passive clock/command contract tests; no retail assets or device."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

P = Path(__file__).resolve().parents[1]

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
                '-I'+str(P/'upstream/runtime/host'),str(P/'tests/native_music_clock_pipe.cpp'),
                str(P/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=30)

    def test_local_summary(self):
        spec=importlib.util.spec_from_file_location('summary',P/'tools/summarize_music_trace.py')
        module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        result=module.summarize({'format':'at1-adxt-passive-v1','events':[],
            'observed':0,'retained':0,'loss':{},'elf_sha256':module.ELF_SHA256})
        self.assertEqual(len(result['missing_hooks']),10)
        self.assertEqual(result['pipe_snapshots'],0)
        self.assertNotIn('raw_hex',str(result))
        with self.assertRaises(ValueError): module.summarize({'format':'other'})

    def test_production_binding_and_mirrors(self):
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
                            str(P/'tests/test_native_music_clock_host.cpp'), '-o', str(exe)], check=True)
            for cue, flag, enabled in [('0','0','0'), ('1','0','1'), ('0','1','1'), ('1','1','1')]:
                subprocess.run([str(exe), str(folder), cue, enabled], check=True,
                               env={**os.environ, 'AT1_NATIVE_MUSIC_TRACE': flag})
        stretch=(P/'upstream/runtime/host/stretch.cpp').read_text()
        attempt=stretch[stretch.index('bool SoundPipe::try_stats'):stretch.index('PipeStats SoundPipe::stats')]
        self.assertIn('std::try_to_lock',attempt)
        self.assertIn('if (!lock.owns_lock()) return false;',attempt)
        for suffix,folder in [('hpp','include'),('cpp','src')]:
            self.assertEqual((P/f'native/at1_native_music.{suffix}').read_bytes(),
                (P/f'upstream/runtime/runtime/{folder}/at1_native_music.{suffix}').read_bytes())

if __name__=='__main__':unittest.main()
