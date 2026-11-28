"""Source-bound loop PCM through original completion/publication/callbacks."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib,os,shutil,struct,subprocess,tempfile,unittest,wave
import test_native_music_game_aot as finite
import test_native_music_loop_aot as loops
ROOT=Path(__file__).resolve().parents[2]
EXTRA=[
 ('release','00A6',0x3990c8,0x399108,'3147e34e7cddbbc90e49f7abd4dd515399e5b059c663838fe39549e6aa38a06d','00284d15972c09f47f13bd3cd7c30552e51c79138c16e7ef296f52e83e2b2855',[0x3990c8]),
 ('publish','00A8',0x3a1ce0,0x3a1d78,'7007dd35adcb82d2e6c70b5d52df1299407b340945f53b28a4293b2c62198853','c53ce27e4b0a96b853f6aac1115bf71b04df45dc54a2906bf4d9d0a7becafdb8',[0x3a1ce0])]
from adx_original_history import extract_history
class GameLoopHistoryAot(unittest.TestCase):
 def test_original_loop_playback_consumer(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('requires private pinned AT1_GENERATED and AT1_ELF')
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);raw=Path(os.environ['AT1_GENERATED']);elf=Path(os.environ['AT1_ELF'])
   original=finite.RANGES
   try:
    finite.RANGES=original+EXTRA;finite.extract(raw,elf,tmp/'completion.inc')
   finally:finite.RANGES=original
   loops.extract(raw,elf,tmp/'loops.inc')
   text=(tmp/'completion.inc').read_text()
   # Fixture starts after the two accepted channel queues. Earlier channel-loop
   # path is outside this extracted tail and must never be entered.
   text=text.replace('goto L_003A1C78;', 'throw std::runtime_error("unexpected queue publication branch");')
   text=text.replace('L_003A1D44:\n','L_003A1D44:\n proof::observe_loop(c,0x3a1d44);\n')
   inc=tmp/'native_music_game_loop_aot.inc';inc.write_text(text+(tmp/'loops.inc').read_text().replace('using namespace proof;', 'using namespace proof;using proof::ld8;using proof::ld16;using proof::ld32;using proof::ld64;using proof::st8;using proof::st16;using proof::st32;using proof::st64;'))
   extract_history(raw,elf,tmp/'original_history.inc')
   fixture=(ROOT/'tests/audio/native_music_game_loop_aot_cpu.cpp').read_text()
   fixture=fixture.replace('#include "native_music_game_loop_aot.inc"','#include "native_music_game_loop_aot.inc"\n#include "original_history.inc"')
   a=fixture.index(' case 298:');b=fixture.index(' default:',a)
   fixture=fixture[:a]+' case 298:++snapshots;history_original::unit_00A8(c,entry,0);return;\n case 299:++restores;history_original::unit_00A8(c,entry,0);return;\n'+fixture[b:]
   # Every snapshot/restore now traverses the actual eight pinned original slices.
   # Feed signed edge histories and nonzero encryption state, then clobber all seven
   # job fields before each repeat; the original callback must restore them.
   point='   if(segment==0)original_intro::run(c);else original_repeat::run(c);'
   injected=r'''   constexpr std::array<unsigned,7> ho={52,54,56,40,44,42,46};
   constexpr std::array<std::uint16_t,7> hv={0x8001,0xffff,0x1234,0x8000,0x7fff,0xffff,1};
   for(unsigned i=0;i<7;++i)st16(J+ho[i],segment?0x5555:hv[i]);
   if(segment==0)original_intro::run(c);else original_repeat::run(c);
   for(unsigned i=0;i<7;++i)assert(proof::ld16(J+ho[i])==hv[i]);
'''
   assert point in fixture;fixture=fixture.replace(point,injected)
   cpp=tmp/'history_loop.cpp';cpp.write_text(fixture)
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=tmp/'loop' 
   cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Wno-unused-label','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),'-I'+str(ROOT/'tests/audio'),str(cpp),str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90)
   manifest=tmp/'manifest.txt'
   for start,length in [(1024,2048)]:
    total=start+length
    pcm=b''.join(struct.pack('<hh',(i*7919)%65536-32768,32767-(i*7919)%65536) for i in range(total))
    with wave.open(str(tmp/'track.wav'),'wb') as wav:
     wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000);wav.writeframes(struct.pack('<hh',111,222)*37+pcm)
    formats=['wav']
    if shutil.which('ffmpeg'):
     subprocess.run(['ffmpeg','-y','-nostdin','-v','error','-i',str(tmp/'track.wav'),'-c:a','flac',str(tmp/'track.flac')],check=True,timeout=30);formats.append('flac')
    for fmt in formats:
     manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "track.{fmt}" {start} {total} 37 {37+total}\n')
     for mode in [1,2,3]:
      for version in [3,4]:subprocess.run([str(exe),str(manifest),str(start),str(length),str(mode),str(version)],check=True,timeout=30)
   for fault in [1,2,3,4,5,6,8,9,10]:
    subprocess.run([str(exe),str(manifest),str(start),str(length),'1','4',str(fault)],check=True,timeout=30)
   # A valid album loop with different points must not bind to this ADX header.
   manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "track.wav" {start+32} {total} 37 {37+total}\n')
   subprocess.run([str(exe),str(manifest),str(start),str(length),'1','4','7'],check=True,timeout=30)
   manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "track.wav" {start} {total} 37 {37+total}\n')
   clean_callbacks=inc.read_text()
   old='c.r[5].d[0] = c.r[19].d[0] + 0ull;';text=inc.read_text();assert old in text
   inc.write_text(text.replace(old,'c.r[5].d[0] = c.r[19].d[0] + 32ull;',1));subprocess.run(cmd,check=True,timeout=90)
   result=subprocess.run([str(exe),str(manifest),str(start),str(length),'1','4'],capture_output=True,timeout=30)
   self.assertNotEqual(result.returncode,0)
   # A misrouted older-left predictor must be caught, not merely round-trip zeros.
   inc.write_text(clean_callbacks);history=tmp/'original_history.inc';text=history.read_text()
   wrong='st16((c.r[4].w[0] + 44u),'
   self.assertIn(wrong,text);history.write_text(text.replace(wrong,'st16((c.r[4].w[0] + 40u),',1))
   subprocess.run(cmd,check=True,timeout=90)
   result=subprocess.run([str(exe),str(manifest),str(start),str(length),'1','4'],capture_output=True,timeout=30)
   self.assertNotEqual(result.returncode,0)

if __name__=='__main__':unittest.main()
