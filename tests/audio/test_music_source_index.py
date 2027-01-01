from pathlib import Path
import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[2];sys.path.insert(0,str(ROOT/'tools'))
import music_pack_source_index as index
class MusicSourceIndex(unittest.TestCase):
 def test_installed_index_does_not_consume_a_raw_executable(self):
  with tempfile.TemporaryDirectory() as folder:
   root=Path(folder)
   with (root/'boot.elf').open('wb') as boot:boot.truncate(9974324)
   with patch.object(index,'music_hall_catalog') as catalog:
    with self.assertRaises((ValueError,OSError)):
     index.installed_source_index(root)
    catalog.assert_not_called()
 def test_installed_cue_order_bound_to_archive_table_before_reading_headers(self):
  with tempfile.TemporaryDirectory() as folder:
   root=Path(folder);stream=index.stream_audio
   archive=root/stream.COMPONENT_PATH;archive.mkdir(parents=True)
   compat=b'not an authenticated archive table'
   (archive/stream.COMPAT_FILE).write_bytes(compat)
   program=b'invented program'
   for name,data in index.program_image.split(program).items():
    path=root/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(data)
   with patch('at1_iso_root.ELF_SHA256',hashlib.sha256(program).hexdigest()), \
        patch.object(index,'music_hall_catalog',return_value=[]) as hall:
    with self.assertRaisesRegex(ValueError,'complement SHA-256'):
     index.installed_source_index(root)
    hall.assert_called_once_with(program)
    members=[(2048,80,'test-a.adx'),(4096,80,'test-b.adx')]
    catalog=stream.track_catalog(members)
    # The complement parser owns authentic retail validation. This synthetic
    # table isolates the installed index's use of its admitted roster.
    with patch.object(stream,'from_complement',return_value=members):
     for forged in (stream.track_catalog(members[::-1]),stream.track_catalog([members[0],members[0]]),b''):
      (archive/stream.TRACK_CATALOG).write_bytes(forged)
      with self.assertRaisesRegex(ValueError,'catalog differs'):
       index.installed_source_index(root)
     (archive/stream.TRACK_CATALOG).write_bytes(catalog)
     for _,length,name in members:(archive/name).write_bytes(bytes(length))
     with patch.object(index,'cue_metadata',side_effect=lambda n,name,length,read:dict(member=n,cue=name)):
      answer=index.installed_source_index(root)
     self.assertTrue(answer['archive_table_verified'])
     self.assertEqual(answer['tracks'],[dict(member=0,cue='test-a.adx'),dict(member=1,cue='test-b.adx')])
 def test_installed_and_disc_index_parity(self):
  if not all(os.environ.get(key) for key in ('AT1_SOURCE_ISO','AT1_INSTALLED_GAME_DATA')):
   self.skipTest('private disc and installed game-data required')
  disc=index.source_index(os.environ['AT1_SOURCE_ISO'])
  installed=index.installed_source_index(os.environ['AT1_INSTALLED_GAME_DATA'])
  self.assertTrue(installed['archive_table_verified'])
  self.assertEqual(installed['tracks'],disc['tracks'])
  self.assertEqual(installed['music_hall_catalog'],disc['music_hall_catalog'])
  cue=installed['tracks'][85]['cue']
  outcome=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),
                          '--game-data',os.environ['AT1_INSTALLED_GAME_DATA'],
                          '--cue',cue,'--file','track.flac'],
                         capture_output=True,text=True,timeout=30)
  self.assertEqual(outcome.returncode,0,outcome.stderr)
  self.assertTrue(outcome.stdout.startswith('AT1_LOSSLESS_MUSIC_V3\n'))
  self.assertIn('0 85 "track.flac" 114848 2418848 - -',outcome.stdout)
 def test_actual_disc_and_native_template(self):
  if not os.environ.get('AT1_SOURCE_ISO'):self.skipTest('private disc required')
  src=index.source_index(os.environ['AT1_SOURCE_ISO']);self.assertEqual(len(src['tracks']),121);self.assertEqual(sum(bool(t['loop']) for t in src['tracks']),104);self.assertEqual(sum(t['initial_history_nonzero'] for t in src['tracks']),13);self.assertEqual(sum(bool(t['loop']) and t['loop_geometry_supported'] for t in src['tracks']),104)
  self.assertEqual(len(src['music_hall_catalog']),99);self.assertEqual(index.hall_member(src,1),5)
  self.assertEqual(len({r['member'] for r in src['music_hall_catalog']}),99)
  with tempfile.TemporaryDirectory() as folder:
   result=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc',os.environ['AT1_SOURCE_ISO'],'--hall-entry','1','--file','HD/first.wav'],capture_output=True,text=True,timeout=30)
   self.assertEqual(result.returncode,0,result.stderr);self.assertIn('0 5 \"HD/first.wav\"',result.stdout)
   selected=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc',os.environ['AT1_SOURCE_ISO'],'--hall-entry','1','--file','HD/first.wav','--source-begin','47'],capture_output=True,text=True,timeout=30)
   self.assertEqual(selected.returncode,0,selected.stderr);self.assertTrue(selected.stdout.startswith('AT1_LOSSLESS_MUSIC_V3\n'))
   self.assertTrue(selected.stdout.rstrip().endswith(f"47 {47+src['tracks'][5]['frames']}"))
   invalid=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc','does-not-exist','--source-begin','47'],capture_output=True,text=True,timeout=10)
   self.assertEqual(invalid.returncode,2);self.assertIn('requires --member/--hall-entry',invalid.stderr)
   folder=Path(folder);cpp=folder/'check.cpp';cpp.write_text('#include "ps2/native_lossless_game.hpp"\n#include <iostream>\nint main(int argc,char**argv){if(argc!=2)return 9;return ps2::iop::native_music::inspect_game_lossless_pack(argv[1],std::cout);}\n')
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'check'
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),'-I'+str(runtime),'-I'+str(ROOT/'upstream/runtime/core/runtime/src/iop'),str(cpp),str(runtime/'native_lossless_game.cpp'),str(ROOT/'upstream/runtime/core/runtime/src/iop/native_lossless_music.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-o',str(exe)],check=True,timeout=90)
   for member in (17,32,85,120):
    r=src['tracks'][member];frames=r['frames'];prefix=47;physical=frames+prefix+5;name='Музыка "HD".wav';wav=folder/name
    with wav.open('wb') as f:
     f.write(struct.pack('<4sI4s4sIHHIIHH4sI',b'RIFF',36+physical*4,b'WAVE',b'fmt ',16,1,2,48000,192000,4,16,b'data',physical*4));f.truncate(44+physical*4)
    manifest=folder/'manifest.txt';manifest.write_text(index.template(src,member,name,prefix),encoding='utf-8')
    result=subprocess.run([str(exe),str(manifest)],capture_output=True,text=True,timeout=30);self.assertIn(result.returncode,(0,3),result.stderr)
    report=json.loads(result.stdout);self.assertTrue(report['valid']);self.assertTrue(index.check_report(src,report)['metadata_matches']);self.assertFalse(index.check_report(src,report)['reported_pcm_fully_verified'])
if __name__=='__main__':unittest.main()
