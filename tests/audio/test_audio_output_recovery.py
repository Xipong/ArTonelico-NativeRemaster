from pathlib import Path
import os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(ROOT / 'tests'))
class OutputRecovery(unittest.TestCase):
 def test_lifecycle_and_actual_pipe(self):
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'recovery';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(host),'-I'+str(host.parent/'core/host'),str(ROOT/'tests/audio/audio_output_recovery_cpu.cpp'),str(host.parent / 'core/host/stretch.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=15)
 def test_real_sdl_dummy_callbacks_and_production_adapter(self):
  from sdl_host_build import build, RUNTIME
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'recovery'
   build(exe, Path(__file__).with_name('audio_output_sdl_cpu.cpp'), RUNTIME/'core/host/stretch.cpp', sanitize=True)
   subprocess.run([str(exe)],check=True,timeout=15)
   self.check_owner_trace(exe)
 def check_owner_trace(self,exe):
  def trace(flag,mode='trace'):
   run=subprocess.run([str(exe),mode],check=True,timeout=8,text=True,stderr=subprocess.PIPE,
     env={**os.environ,'PS2_AUDIO_OWNER_TRACE':flag})
   return [dict(token.split('=',1) for token in line.split()[1:]) for line in run.stderr.splitlines()
     if line.startswith('[audio-owner] ')]
  self.assertEqual(trace('0'),[])
  summary,*raw_rows=trace('1')
  self.assertEqual(summary,{'route':'default','requested_frames':'1024','wasapi_internal_rebind':'unobserved',
                            'recorded':str(len(raw_rows)),'dropped':'0'})
  rows=[(row['kind'],{key:int(value) for key,value in row.items() if key!='kind'}) for row in raw_rows]
  for _,row in rows:
   self.assertLessEqual(row['begin_ns'],row['end_ns'])
  def one(kind, **values):
   matches=[row for tag,row in rows if tag==kind and all(row[k]==v for k,v in values.items())]
   self.assertEqual(len(matches),1,(kind,values,matches))
   return matches[0]
  removed=one('sdl_removed',sdl_event_ms=102)
  self.assertGreater(removed['before'],0)
  self.assertEqual(removed['after'],0)
  capture=one('sdl_removed',sdl_event_ms=101)
  self.assertEqual(capture['after'],removed['before'])
  added=one('sdl_added',sdl_event_ms=103)
  recovered=one('recovery_poll',frame=43)
  self.assertGreater(recovered['after'],0)
  self.assertLessEqual(added['end_ns'],recovered['begin_ns'])
  summary,*bounded=trace('1','trace-overflow')
  self.assertEqual(int(summary['recorded']),len(bounded))
  self.assertGreater(int(summary['dropped']),0)
if __name__=='__main__':unittest.main()
