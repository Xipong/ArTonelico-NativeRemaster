"""Independent settings view model and the actual source-bound decorator."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]

class NativePcSettingsModel(unittest.TestCase):
    def test_model_and_actual_adapter(self):
        with tempfile.TemporaryDirectory() as directory:
            for name in ('native_pc_settings_model_cpu','native_pc_settings_adapter_cpu'):
                binary=Path(directory)/name
                command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1',
                    '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),
                    str(ROOT/'tests'/f'{name}.cpp'),'-o',str(binary)]
                subprocess.run(command,check=True,timeout=90)
                env=dict(os.environ);env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0'
                subprocess.run([str(binary)],check=True,timeout=15,env=env)


if __name__=='__main__':unittest.main()
