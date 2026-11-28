"""Manifest admission stays transactional while separated from PCM ownership."""
from pathlib import Path
import runpy,shutil,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[3]
class ManifestModule(unittest.TestCase):
 def test_standalone_dependency_closure(self):
  name='runtime/src/iop/native_lossless_manifest.inc'
  builder, exporter = (runpy.run_path(str(ROOT/'tools'/tool))['ADX_SOURCES']
                       for tool in ('build_windows.py','package_port.py'))
  self.assertEqual(builder, exporter)
  self.assertEqual(builder.count(name),1)
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  with tempfile.TemporaryDirectory() as td:
   td=Path(td);(td/'vendor').mkdir()
   for name in ('native_music_source.hpp','native_lossless_music.cpp','native_lossless_music.hpp','native_lossless_reader.inc','native_lossless_manifest.inc','vendor/dr_flac.h'):
    shutil.copyfile(runtime/name,td/name)
   command=['g++','-std=c++20','-fsyntax-only',str(td/'native_lossless_music.cpp')]
   subprocess.run(command,check=True)
   (td/'native_lossless_manifest.inc').unlink()
   result=subprocess.run(command,capture_output=True,text=True)
   self.assertNotEqual(result.returncode,0);self.assertIn('native_lossless_manifest.inc',result.stderr)
if __name__=='__main__':unittest.main()
