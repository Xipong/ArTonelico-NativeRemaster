from pathlib import Path
import os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class OutputRecovery(unittest.TestCase):
 def test_lifecycle_and_actual_pipe(self):
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'recovery';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),str(ROOT/'tests/audio/audio_output_recovery_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=15)
 def test_real_sdl_dummy_callbacks_and_production_adapter(self):
  include=os.environ.get('AT1_SDL_INCLUDE');library=os.environ.get('AT1_SDL_LIBRARY')
  if not include or not library:self.skipTest('requires installed SDL2 headers/library for real dummy-device test')
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  adapter=source[source.index('struct AudioOutputOps {'):source.index('\nvoid write_audio_dumps() {',source.index('struct AudioOutputOps {'))]
  beep=source[source.index('struct Tone {'):source.index("// The sound chip's batches")]
  harness=(ROOT/'tests/audio/audio_output_sdl_cpu.cpp').read_text().replace('// INSERT_PRODUCTION_ADAPTER',adapter).replace('// INSERT_PRODUCTION_BEEP',beep)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'sdl.cpp';src.write_text(harness);exe=folder/'sdl';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+include,str(src),str(host/'stretch.cpp'),library,'-pthread','-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=15)
   self.check_owner_trace(exe)
 def check_owner_trace(self,exe):
  def trace(flag,mode='trace'):
   run=subprocess.run([str(exe),mode],check=True,timeout=8,text=True,stderr=subprocess.PIPE,
     env={**os.environ,'AT1_AUDIO_OWNER_TRACE':flag})
   return [dict(token.split('=',1) for token in line.split()[1:]) for line in run.stderr.splitlines()
     if line.startswith('[audio-owner] ')]
  self.assertEqual(trace('0'),[])
  summary,*raw_rows=trace('1')
  self.assertEqual(summary,{'route':'default','wasapi_internal_rebind':'unobserved',
                            'recorded':str(len(raw_rows)),'dropped':'0'})
  rows=[(row['kind'],{key:int(value) for key,value in row.items() if key!='kind'}) for row in raw_rows]
  for _,row in rows:
   self.assertLessEqual(row['begin_ns'],row['end_ns'])
  def one(kind, **values):
   matches=[row for tag,row in rows if tag==kind and all(row[k]==v for k,v in values.items())]
   self.assertEqual(len(matches),1,(kind,values,matches))
   return matches[0]
  def encloses(parent,*children):
   for child in children:
    self.assertLessEqual(parent['begin_ns'],child['begin_ns'])
    self.assertGreaterEqual(parent['end_ns'],child['end_ns'])
  device_id=one('startup')['after'];self.assertGreater(device_id,0)
  self.assertEqual((one('sdl_removed',sdl_event_ms=100)['which'],one('sdl_removed',sdl_event_ms=101)['capture']),(0,1))
  for stamp in (100,101):
   self.assertEqual(one('sdl_removed',sdl_event_ms=stamp)['after'],device_id)
  remove=one('sdl_removed',sdl_event_ms=102)
  self.assertEqual((remove['before'],remove['after'],remove['which']),(device_id,0,device_id))
  close=one('sdl_close',frame=42)
  flush=one('fifo_discontinuity',frame=42)
  encloses(remove,close,flush)
  self.assertLessEqual(close['end_ns'],flush['begin_ns'])
  self.assertGreaterEqual(close['end_ns']-close['begin_ns'],10_000_000)
  added=one('sdl_added',sdl_event_ms=103);self.assertEqual(added['after'],0)
  poll=one('recovery_poll');self.assertEqual(poll['frame'],43)
  self.assertLessEqual(added['end_ns'],poll['begin_ns'])
  attempt=one('open_attempt',frame=43);opened=one('sdl_open',frame=43)
  self.assertGreater(poll['after'],0);self.assertEqual(poll['after'],opened['after'])
  encloses(attempt,opened,one('sdl_default_info',frame=43))
  self.assertGreaterEqual(opened['end_ns']-opened['begin_ns'],10_000_000)
  resume=one('sdl_resume',frame=43);flush=one('fifo_discontinuity',frame=43)
  encloses(poll,attempt,flush,resume)
  self.assertLessEqual(attempt['end_ns'],flush['begin_ns'])
  self.assertLessEqual(flush['end_ns'],resume['begin_ns'])
  summary,*bounded=trace('1','trace-overflow')
  self.assertEqual(len(bounded),512);self.assertEqual(int(summary['recorded']),len(bounded))
  self.assertEqual(int(summary['dropped']),len(rows)+600-len(bounded))
 def test_owner_wiring(self):
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  self.assertIn('audio_device_event(e.adevice)',source)
  self.assertIn('recover_audio_device(); // after draining events',source)
  self.assertIn('g_audio.stop(g_audio_ops); // callback finishes',source)
  # Pacing selection now belongs to host_simulation::Clock. Both
  # device waits must still stop when the recovered audio device disappears.
  pace=source.split('void pace(const TimedSourcePost *staged = nullptr) {',1)[1].split('\ndouble process_cpu_seconds()',1)[0]
  self.assertIn('g_simulation_clock.pacing(g_audio.id()!=0, audio_paced(), g_pipe && g_pipe->full())',pace)
  self.assertIn('while (g_audio.id() && g_pipe->queued_ms() > host_simulation::Clock::audio_ceiling_ms &&',pace)
  self.assertIn('while (g_audio.id() && g_pipe->full() &&',pace)
  self.assertEqual(pace.count('host_simulation::Clock::audio_timeout_seconds) SDL_Delay(1)'),2)
  self.assertIn('else if (kind > 0)',source)
  self.assertIn('SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)',source)
  self.assertNotIn('SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO',source)
if __name__=='__main__':unittest.main()
