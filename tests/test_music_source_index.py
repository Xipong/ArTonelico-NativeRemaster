from pathlib import Path
import copy,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
import music_pack_source_index as index
class MusicSourceIndex(unittest.TestCase):
 def fixture(self):
  h=bytearray(164);h[:8]=bytes([128,0,0,160,3,18,4,2]);h[8:12]=(48000).to_bytes(4,'big');h[12:16]=(128).to_bytes(4,'big');h[16:20]=bytes([1,244,4,0]);h[-6:]=b'(c)CRI';return h
 def test_short_marker_and_loop_bounds(self):
  h=self.fixture()[:40];h[3]=36;h[-6:]=b'(c)CRI';self.assertIsNone(index.track_metadata(0,h,184)['loop'])
  h=self.fixture();h[35]=1
  for at,v in [(40,32),(44,200),(48,96),(52,272)]:h[at:at+4]=v.to_bytes(4,'big')
  r=index.track_metadata(85,h,308);self.assertEqual(r['loop'],{'begin':32,'end':96});self.assertTrue(r['loop_geometry_supported'])
  h[12:16]=(129).to_bytes(4,'big');self.assertTrue(index.track_metadata(85,h,344)['loop_geometry_supported'])
  h[48:52]=(97).to_bytes(4,'big');h[52:56]=(308).to_bytes(4,'big');self.assertTrue(index.track_metadata(85,h,344)['loop_geometry_supported'])
  h[52:56]=(272).to_bytes(4,'big')
  with self.assertRaises(ValueError):index.track_metadata(85,h,344)
 def test_template_unicode_and_paths(self):
  s={'tracks':[index.track_metadata(0,self.fixture(),308)]}
  t=index.template(s,0,'Музыка/Track "A".wav');self.assertTrue(t.startswith('AT1_LOSSLESS_MUSIC_V1\n'));self.assertIn('\\"A\\"',t)
  for name in ('../x.wav','/x.wav','C:/x.wav','x\\y.wav','a\nb.wav','x.mp3'):
   with self.assertRaises(ValueError):index.template(s,0,name)
 def test_template_explicit_source_window(self):
  src={'tracks':[index.track_metadata(0,self.fixture(),308)]}
  text=index.template(src,0,'HD.wav',47)
  self.assertTrue(text.startswith('AT1_LOSSLESS_MUSIC_V2\n'));self.assertIn('0 0 "HD.wav" - - 47 175',text)
  self.assertIn(' 0 128',index.template(src,0,'HD.wav',0))
  self.assertIn(f" {(1<<64)-129} {(1<<64)-1}",index.template(src,0,'HD.wav',(1<<64)-129))
  for value in (-1,True,1.5,'47',(1<<64)-128):
   with self.assertRaises(ValueError):index.template(src,0,'HD.wav',value)
  src['tracks'][0]['loop']={'begin':32,'end':96}
  self.assertIn('0 0 "HD.wav" 32 96 47 175',index.template(src,0,'HD.wav',47))
 def test_report_matches_and_mismatch(self):
  row=index.track_metadata(0,self.fixture(),308);src={'tracks':[row]};report={'format':'at1-music-pack-check-v1','valid':True,'tracks':[row]}
  self.assertTrue(index.check_report(src,report)['metadata_matches'])
  self.assertFalse(index.check_report(src,report)['live_playback_qualified'])
  looped=dict(row,loop={'begin':32,'end':96},cue='cue.adx')
  legacy=dict(report,tracks=[looped])
  v3=dict(legacy,source_bound_loops_enabled=True)
  self.assertTrue(index.check_report({'tracks':[looped]},legacy)['tracks'][0]['requires_loop_opt_in'])
  result=index.check_report({'tracks':[looped]},v3)
  self.assertTrue(result['source_bound_loops_enabled'])
  self.assertFalse(result['tracks'][0]['requires_loop_opt_in'])
  self.assertEqual(result['tracks'][0]['cue'],'cue.adx')
  bad=copy.deepcopy(report);bad['tracks'][0]['frames']+=1;self.assertEqual(index.check_report(src,bad)['tracks'][0]['errors'],['frames_mismatch'])
  bad=copy.deepcopy(report);bad['tracks'][0]['member']=999;self.assertFalse(index.check_report(src,bad)['metadata_matches'])
  for bad in ({},dict(report,valid=False),dict(report,tracks=[row,row]),dict(report,tracks=[dict(row,member=True)])):
   with self.assertRaises(ValueError):index.check_report(src,bad)
 def test_hall_catalog_selection(self):
  src={'music_hall_catalog':[{'catalog_entry':1,'archive':0,'member':5},{'catalog_entry':2,'archive':0,'member':17}]}
  self.assertEqual(index.hall_member(src,1),5);self.assertEqual(index.hall_member(src,2),17)
  for entry in (0,100,-1,True,'1',3):
   with self.assertRaises(ValueError):index.hall_member(src,entry)
  with self.assertRaises(ValueError):index.music_hall_catalog(bytes(100))
 def test_bulk_named_pack_and_loop_policy(self):
  finite=index.track_metadata(0,self.fixture(),308)|{'cue':'cue_a.adx'}
  looped=copy.deepcopy(finite)|{'member':7,'cue':'Cue_B.adx','loop':{'begin':32,'end':96}}
  source={'tracks':[looped,finite]}
  self.assertEqual(index.cue_member(source,'CUE_b.ADX'),7)
  self.assertIn('0 7 "album.flac" 32 96 47 175',
                index.template(source,7,'album.flac',47,enable_loops=True))
  with tempfile.TemporaryDirectory() as temporary:
   folder=Path(temporary)
   for filename in ('Cue_B.FLAC','cue_a.wav','README.txt'):
    (folder/filename).touch()
   expected=['0 0 "cue_a.wav" - - - -','0 7 "Cue_B.FLAC" 32 96 - -']
   text=index.named_pack(source,folder,enable_loops=True)
   self.assertTrue(text.startswith('AT1_LOSSLESS_MUSIC_V3\n'))
   self.assertEqual([row for row in text.splitlines() if row.startswith('0 ')],expected)
   self.assertTrue(index.named_pack(source,folder).startswith('AT1_LOSSLESS_MUSIC_V1\n'))
   (folder/'cue_a.flac').touch()
   with self.assertRaisesRegex(ValueError,'multiple files'):
    index.named_pack(source,folder)
   (folder/'cue_a.flac').unlink()
   (folder/'unknown.wav').touch()
   with self.assertRaisesRegex(ValueError,'unknown original cue'):
    index.named_pack(source,folder)
 def test_installed_and_disc_index_parity(self):
  if not all(os.environ.get(key) for key in ('AT1_DISC_PAK','AT1_INSTALLED_GAME_DATA')):
   self.skipTest('private disc and installed game-data required')
  disc=index.source_index(os.environ['AT1_DISC_PAK'])
  installed=index.installed_source_index(os.environ['AT1_INSTALLED_GAME_DATA'])
  self.assertTrue(installed['archive_table_verified'])
  self.assertFalse(installed['accessed_blocks_crc_verified'])
  self.assertEqual(installed['tracks'],disc['tracks'])
  self.assertEqual(installed['music_hall_catalog'],disc['music_hall_catalog'])
  cue=installed['tracks'][85]['cue']
  outcome=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),
                          '--game-data',os.environ['AT1_INSTALLED_GAME_DATA'],
                          '--cue',cue,'--file','track.flac','--enable-loops'],
                         capture_output=True,text=True,timeout=30)
  self.assertEqual(outcome.returncode,0,outcome.stderr)
  self.assertTrue(outcome.stdout.startswith('AT1_LOSSLESS_MUSIC_V3\n'))
  self.assertIn('0 85 "track.flac" 114848 2418848 - -',outcome.stdout)
 def test_actual_disc_and_native_template(self):
  if not os.environ.get('AT1_DISC_PAK'):self.skipTest('private disc required')
  src=index.source_index(os.environ['AT1_DISC_PAK']);self.assertEqual(len(src['tracks']),121);self.assertEqual(sum(bool(t['loop']) for t in src['tracks']),104);self.assertEqual(sum(t['initial_history_nonzero'] for t in src['tracks']),13);self.assertEqual(sum(bool(t['loop']) and t['loop_geometry_supported'] for t in src['tracks']),104)
  self.assertEqual(len(src['music_hall_catalog']),99);self.assertEqual(index.hall_member(src,1),5)
  self.assertEqual(len({r['member'] for r in src['music_hall_catalog']}),99)
  with tempfile.TemporaryDirectory() as folder:
   result=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc',os.environ['AT1_DISC_PAK'],'--hall-entry','1','--file','HD/first.wav'],capture_output=True,text=True,timeout=30)
   self.assertEqual(result.returncode,0,result.stderr);self.assertIn('0 5 \"HD/first.wav\"',result.stdout)
   selected=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc',os.environ['AT1_DISC_PAK'],'--hall-entry','1','--file','HD/first.wav','--source-begin','47'],capture_output=True,text=True,timeout=30)
   self.assertEqual(selected.returncode,0,selected.stderr);self.assertTrue(selected.stdout.startswith('AT1_LOSSLESS_MUSIC_V2\n'))
   self.assertTrue(selected.stdout.rstrip().endswith(f"47 {47+src['tracks'][5]['frames']}"))
   invalid=subprocess.run([sys.executable,str(ROOT/'tools/music_pack_source_index.py'),'--disc','does-not-exist','--source-begin','47'],capture_output=True,text=True,timeout=10)
   self.assertEqual(invalid.returncode,2);self.assertIn('requires --member/--hall-entry',invalid.stderr)
   folder=Path(folder);cpp=folder/'check.cpp';cpp.write_text('#include "native_lossless_game.hpp"\n#include <iostream>\nint main(int argc,char**argv){if(argc!=2)return 9;return ps2::iop::native_music::inspect_game_lossless_pack(argv[1],std::cout);}\n')
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=folder/'check'
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),str(cpp),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-o',str(exe)],check=True,timeout=90)
   for member in (17,32,85,120):
    r=src['tracks'][member];frames=r['frames'];prefix=47;physical=frames+prefix+5;name='Музыка "HD".wav';wav=folder/name
    with wav.open('wb') as f:
     f.write(struct.pack('<4sI4s4sIHHIIHH4sI',b'RIFF',36+physical*4,b'WAVE',b'fmt ',16,1,2,48000,192000,4,16,b'data',physical*4));f.truncate(44+physical*4)
    manifest=folder/'manifest.txt';manifest.write_text(index.template(src,member,name,prefix),encoding='utf-8')
    result=subprocess.run([str(exe),str(manifest)],capture_output=True,text=True,timeout=30);self.assertIn(result.returncode,(0,3),result.stderr)
    report=json.loads(result.stdout);self.assertTrue(report['valid']);self.assertTrue(index.check_report(src,report)['metadata_matches']);self.assertFalse(index.check_report(src,report)['reported_pcm_fully_verified'])
if __name__=='__main__':unittest.main()
