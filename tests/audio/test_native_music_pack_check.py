import os
from pathlib import Path
import unittest,subprocess,tempfile,json,wave,struct
ROOT=Path(__file__).resolve().parents[2]
class PackCheck(unittest.TestCase):
 def test_runtime_checker_ubsan(self):
  with tempfile.TemporaryDirectory() as tmp:
   folder=Path(tmp);runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'check'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
    '-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),'-I'+str(runtime),str(ROOT/'tests/audio/native_music_pack_check_cpu.cpp'),
    str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)],check=True)
   filename='Музыка 音楽.wav'
   with wave.open(str(folder/filename),'wb') as f:
    f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(struct.pack('<hh',1234,-1234)*64)
   manifest=folder/'pack.txt'
   def check(rows,code,version=3):
    manifest.write_text(f'AT1_LOSSLESS_MUSIC_V{version}\n'+rows+'\n',encoding='utf8')
    result=subprocess.run([str(exe),str(manifest)],text=True,capture_output=True)
    self.assertEqual(result.returncode,code,result.stderr);report=json.loads(result.stdout)
    for field in ['game_binding_verified','pcm_fully_verified','playback_qualified']:self.assertFalse(report[field])
    return report
   good=f'0 17 "{filename}" - - - -'
   report=check(good,0);self.assertTrue(report['valid']);self.assertEqual(report['candidate_tracks'],1)
   self.assertEqual(report['active_readers_after_probe'],0);self.assertEqual(report['tracks'][0]['frames'],64)
   self.assertEqual(report['tracks'][0]['source_bits'],16);self.assertEqual(report['tracks'][0]['mixer_bits'],16);self.assertFalse(report['tracks'][0]['precision_conversion'])
   with wave.open(str(folder/'source24.wav'),'wb') as f:
    f.setnchannels(2);f.setsampwidth(3);f.setframerate(48000);f.writeframes(bytes.fromhex('7f000081ffff')*64)
   report=check('0 17 "source24.wav" - - - -',0)
   self.assertEqual(report['tracks'][0]['source_bits'],24);self.assertEqual(report['tracks'][0]['mixer_bits'],16);self.assertTrue(report['tracks'][0]['precision_conversion'])
   report=check(f'0 17 "{filename}" 0 64 - -',3);self.assertEqual(report['tracks'][0]['reason'],'unsupported_loop_geometry')
   for version in (1,2):
    self.assertIn('expected AT1_LOSSLESS_MUSIC_V3',check(good,2,version=version)['error'])
   report=check(f'0 17 "{filename}" 32 64 - -',0,version=3)
   self.assertTrue(report['source_bound_loops_enabled'])
   self.assertTrue(report['tracks'][0]['candidate'])
   report=check(f'0 17 "{filename}" 1 64 - -',3,version=3)
   self.assertTrue(report['source_bound_loops_enabled'])
   self.assertEqual(report['tracks'][0]['reason'],'unsupported_loop_geometry')
   self.assertIn('source-begin source-end',check(f'0 17 \"{filename}\" - -',2)['error'])
   report=check(f'1 17 "{filename}" - - - -',3);self.assertEqual(report['tracks'][0]['reason'],'not_music_archive')
   report=check(good+'\n'+good,2);self.assertIn('line 3: duplicate',report['error'])
   report=check('0 17 "missing.wav" - - - -',2);self.assertIn('line 2: source file is missing',report['error'])
   report=check('0 17 "../escape.wav" - - - -',2);self.assertIn('traversal',report['error'])
   report=check('0 17',2);self.assertIn('line 2:',report['error'])
   with wave.open(str(folder/'tail.wav'),'wb') as f:
    f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(struct.pack('<hh',1234,-1234)*33)
   report=check('0 18 "tail.wav" - - - -',0)
   self.assertEqual(report['tracks'][0]['frames'],33);self.assertTrue(report['tracks'][0]['candidate'])
 def test_cli_before_disc_and_window(self):
  text=(ROOT/'upstream/runtime/host/main.cpp').read_text();position=text.index('== "--check-music-pack"')
  self.assertLess(position,text.index('const std::string program = argv[1];'))
  self.assertIn('#include "ps2/native_lossless_game.hpp"',text)
  self.assertNotIn('#include "iop/native_lossless_game.hpp"',text)
if __name__=='__main__':unittest.main()
