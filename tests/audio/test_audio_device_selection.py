from pathlib import Path
import json,os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(ROOT / 'tests'))
class AudioDeviceSelection(unittest.TestCase):
 def test_native_adapter_and_inventory(self):
  from sdl_host_build import build, RUNTIME
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'device'
   build(exe, Path(__file__).with_name('audio_device_selection_cpu.cpp'), RUNTIME/'core/host/stretch.cpp', sanitize=True)
   result=subprocess.run([str(exe)],text=True,capture_output=True,timeout=15)
   self.assertEqual(result.returncode,0,result.stderr)
   report=json.loads(result.stdout)
   self.assertTrue(report['enumeration_available'])
   self.assertEqual(report['devices'],[{'name':'Наушники "USB"\\音楽','unique':True}])
   self.assertEqual(report['default_request'],'')
   print(result.stderr.splitlines()[-1])
if __name__=='__main__':unittest.main()
