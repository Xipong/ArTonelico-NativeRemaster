"""Offscreen Vulkan execution of the production native-present capture lifecycle."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[3]


class PresentCapture(unittest.TestCase):
    def test_capture_request_lifecycle(self):
        with tempfile.TemporaryDirectory(prefix='present-capture-',dir=os.environ.get('AGENT_RUN_DIR')) as directory:
            output=Path(directory)
            binary=output/'present-capture'
            runtime=ROOT/'upstream/runtime/runtime'
            sdk = Path(os.environ.get('AT1_LINUX_VULKAN_ROOT', ROOT/'build/vulkan-sdk'))
            lib = sdk/'lib/libat1_vulkan.so'
            if not lib.is_file():
                self.skipTest('requires the native Vulkan fixture SDK')
            command=[*shlex.split(os.environ.get('CXX','c++')),'-std=c++20','-Wall','-Wextra','-Werror',
                     '-I'+str(runtime/'src'),'-I'+str(runtime/'include'),'-I'+str(runtime.parent/'engine/include'),
                     '-I'+str(ROOT/'upstream/runtime/engine/vulkan/include'),
                     str(ROOT/'tests/rendering/presentation/present_capture_offscreen.cpp'),str(runtime/'src/os.cpp'),str(lib),f'-Wl,-rpath,{lib.parent}', '-o',str(binary)]
            compile_result=subprocess.run(command,capture_output=True,text=True,timeout=90)
            self.assertEqual(compile_result.returncode,0,compile_result.stdout+compile_result.stderr)
            run=subprocess.run([str(binary),str(output)],capture_output=True,text=True,timeout=20)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)
            self.assertIn('PASS requested capture lifecycle',run.stdout)


if __name__=='__main__':
    unittest.main()
