"""Manifest admission stays transactional while separated from PCM ownership."""
from pathlib import Path
import ast,shutil,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class ManifestModule(unittest.TestCase):
 def test_standalone_dependency_closure(self):
  name='runtime/src/iop/native_lossless_manifest.inc'
  for tool in ('build_windows.py','package_port.py'):
   tree=ast.parse((ROOT/'tools'/tool).read_text())
   declaration=next(n for n in tree.body if isinstance(n,ast.Assign) and isinstance(n.targets[0],ast.Name) and n.targets[0].id=='ADX_SOURCES')
   self.assertEqual(ast.literal_eval(declaration.value).count(name),1)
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
