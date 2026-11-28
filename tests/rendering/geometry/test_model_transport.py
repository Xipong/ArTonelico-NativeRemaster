"""Focused dormant ownership protocol/production DMA tests; not game builds."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'
DEPS = Path(os.environ.get('AT1_MODEL_RUNTIME_DEPS', str(RUNTIME)))

class ModelTransport(unittest.TestCase):
    def build_run(self, name, extra=()):
        with tempfile.TemporaryDirectory(prefix='at1-model-transport-') as tmp:
            binary = Path(tmp)/name
            command = [os.environ.get('CXX','g++'), '-std=c++20', '-mavx2', '-O1',
                       '-g0','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                       '-no-pie','-ffunction-sections','-fdata-sections',
                       '-Wl,--gc-sections','-pthread']
            for inc in [ROOT/'native',RUNTIME/'include',RUNTIME/'src',DEPS/'include',DEPS/'src']:
                command += ['-I'+str(inc)]
            command += [str(ROOT/'tests'/f'{name}.cpp'), str(RUNTIME/'src/gs/queue.cpp')]
            command += [str(RUNTIME/'src'/p) for p in extra]
            subprocess.run(command+['-o',str(binary)],check=True,timeout=120)
            subprocess.run([str(binary)],check=True,timeout=30,
                           env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})

    def test_snapshot_and_payload(self):
        self.build_run('model_snapshot')

    def test_protocol_and_threaded_ring(self):
        self.build_run('model_transport')

    def test_actual_dmac_pause_resume_cancel(self):
        self.build_run('model_transport_dmac',('dmac.cpp',))

if __name__ == '__main__':
    unittest.main()
