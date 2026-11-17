"""Manifest admission stays transactional while separated from PCM ownership."""
from pathlib import Path
import ast,hashlib,shutil,subprocess,tempfile,unittest
from lossless_catalog_source import restore_manifest,expanded_catalog
ROOT=Path(__file__).resolve().parents[1]
class ManifestModule(unittest.TestCase):
 def test_exact_moved_helpers_and_method(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  module=(runtime/'native_lossless_manifest.inc').read_text()
  prefix='// Bounded manifest helpers; private to the original catalog TU.\nnamespace {\n'
  separator='}\n// Transactional catalog admission; same owner and revision.\n'
  self.assertTrue(module.startswith(prefix));self.assertEqual(module.count(separator),1)
  helpers,method=module[len(prefix):].split(separator)
  self.assertEqual(hashlib.sha256(helpers.encode()).hexdigest(),'bd498095b860ea0fff8f2aa344e6cea28b44ae79ce00ff9054ba8ccebf85ad42')
  self.assertEqual(hashlib.sha256(method.encode()).hexdigest(),'c4a4a1e5aac18b1685899efb9b1c8bfdaed43f11f07db3f4e646387601b8dae7')
  self.assertEqual(hashlib.sha256(restore_manifest(ROOT).encode()).hexdigest(),'ff3addc0f8c0876fd7d0d29dfb06d794ad0ddc3627aab5ef876bd83166a45ca9')
  self.assertEqual(hashlib.sha256(expanded_catalog(ROOT).encode()).hexdigest(),'8a25bdb409753ddf9809bb309e9963ef95e4be91fcce658e6ef6eeb74ba312f0')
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
