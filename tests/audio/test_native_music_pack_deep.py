import os
from pathlib import Path
import unittest, subprocess, tempfile, json, wave, struct, shutil
ROOT=Path(__file__).resolve().parents[2]
class DeepPackCheck(unittest.TestCase):
 def test_full_selected_pcm_without_game_state(self):
  with tempfile.TemporaryDirectory() as tmp:
   folder=Path(tmp);runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'check'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
    '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),'-I'+str(runtime),str(ROOT/'tests/audio/native_music_pack_check_cpu.cpp'),
    str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   pcm=b''.join(struct.pack('<hh',i*7919%65536-32768,i*10427%65536-32768) for i in range(20033))
   with wave.open(str(folder/'source.wav'),'wb') as f:
    f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(pcm)
   manifest=folder/'pack.txt'
   def check(row,deep,code,header='V3'):
    manifest.write_text('AT1_LOSSLESS_MUSIC_'+header+'\n'+row+'\n',encoding='utf8')
    result=subprocess.run([str(exe),str(manifest)]+(['deep'] if deep else []),text=True,capture_output=True,timeout=20)
    self.assertEqual(result.returncode,code,result.stderr);report=json.loads(result.stdout)
    self.assertFalse(report['game_binding_verified']);self.assertFalse(report['playback_qualified'])
    self.assertEqual(report.get('active_readers_after_probe',0),0)
    self.assertEqual(report['deep_pcm_requested'],deep)
    return report
   r=check('0 17 "source.wav" - - - -',True,0)
   self.assertTrue(r['pcm_fully_verified']);self.assertEqual(r['tracks'][0]['verified_prefix_frames'],20033)
   self.assertFalse(check('0 17 "source.wav" - - - -',False,0)['pcm_fully_verified'])
   r=check('0 17 "source.wav" 32 128 100 1000',True,0,'V3')
   self.assertTrue(r['pcm_fully_verified']);self.assertEqual(r['tracks'][0]['verified_prefix_frames'],900)
   self.assertFalse(check('0 17 "missing.wav" - - - -',True,2)['pcm_fully_verified'])
   if not shutil.which('ffmpeg'):self.skipTest('FFmpeg synthetic FLAC encoder unavailable')
   subprocess.run(['ffmpeg','-nostdin','-v','error','-i',str(folder/'source.wav'),'-c:a','flac','-frame_size','1024',str(folder/'source.flac')],check=True,timeout=30)
   r=check('0 17 "source.flac" - - - -',True,0)
   self.assertTrue(r['pcm_fully_verified']);self.assertEqual(r['tracks'][0]['verified_prefix_frames'],20033)
   data=(folder/'source.flac').read_bytes()
   for name,damaged in [('short.flac',data[:-30]),('crc.flac',data[:-20]+bytes([data[-20]^0x55])+data[-19:])]:
    (folder/name).write_bytes(damaged)
    # Header-only probe accepts the file; deep scan rejects late corruption.
    self.assertTrue(check(f'0 17 "{name}" - - - -',False,0)['valid'])
    r=check(f'0 17 "{name}" - - - -',True,4)
    self.assertTrue(r['valid']);self.assertFalse(r['pcm_fully_verified'])
    self.assertLess(r['tracks'][0]['verified_prefix_frames'],20033)
    # A short loop cannot hide damaged source tail from preflight.
    r=check(f'0 17 "{name}" 32 128 - -',True,4)
    self.assertFalse(r['pcm_fully_verified'])
    # A deliberately selected safe source window excludes unrelated tail.
    r=check(f'0 17 "{name}" - - 100 500',True,0,'V3')
    self.assertTrue(r['pcm_fully_verified']);self.assertEqual(r['tracks'][0]['verified_prefix_frames'],400)
 def test_cli_opt_in(self):
  text=(ROOT/'upstream/runtime/host/main.cpp').read_text()
  self.assertLess(text.index('== "--check-music-pack-deep"'),text.index('const std::string program = argv[1];'))
if __name__=='__main__':unittest.main()
