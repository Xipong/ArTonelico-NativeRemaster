"""Manifest admission stays transactional while separated from PCM ownership."""
from pathlib import Path
import ast,hashlib,shutil,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class ManifestModule(unittest.TestCase):
 def test_bounded_helpers_remain_private(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  module=(runtime/'native_lossless_manifest.inc').read_text()
  prefix='// Bounded manifest helpers; private to the original catalog TU.\nnamespace {\n'
  separator='}\n// Transactional catalog admission; same owner and revision.\n'
  self.assertTrue(module.startswith(prefix));self.assertEqual(module.count(separator),1)
  helpers,_=module[len(prefix):].split(separator)
  self.assertEqual(hashlib.sha256(helpers.encode()).hexdigest(),'bd498095b860ea0fff8f2aa344e6cea28b44ae79ce00ff9054ba8ccebf85ad42')
  self.assertNotIn('struct Source',module)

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
