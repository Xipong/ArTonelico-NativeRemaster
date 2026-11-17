"""Private file reader extraction preserves catalog ownership and source closure."""
from pathlib import Path
import ast,hashlib,re,shutil,subprocess,tempfile,unittest
from lossless_catalog_source import expanded_catalog
ROOT=Path(__file__).resolve().parents[1]
SOURCE='runtime/src/iop/native_lossless_reader.inc'
class ReaderModule(unittest.TestCase):
 def test_exact_reconstruction_and_isolated_symbols(self):
  runtime=ROOT/'upstream/runtime/runtime/src/iop'
  cpp=(runtime/'native_lossless_music.cpp').read_text();fragment=(runtime/'native_lossless_reader.inc').read_text()
  marker='#include "native_lossless_reader.inc"\n';self.assertEqual(cpp.count(marker),1)
  expanded=expanded_catalog(ROOT)
  self.assertEqual(hashlib.sha256(expanded.encode()).hexdigest(),'8a25bdb409753ddf9809bb309e9963ef95e4be91fcce658e6ef6eeb74ba312f0')
  self.assertEqual(hashlib.sha256(fragment.encode()).hexdigest(),'85207eaa4426bfb2adca2feccc8c93a8a9967385d41d8aebbca8c3552fe6cfbd')
  self.assertNotIn('LosslessMusicCatalog::',fragment)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);(folder/'vendor').mkdir()
   for name in ('native_music_source.hpp','native_lossless_music.hpp','native_lossless_music.cpp','native_lossless_reader.inc','native_lossless_manifest.inc','vendor/dr_flac.h'):
    shutil.copyfile(runtime/name,folder/name)
   (folder/'expanded.cpp').write_text(expanded)
   symbols=[]
   for name in ('native_lossless_music','expanded'):
    obj=folder/(name+'.o')
    subprocess.run(['g++','-std=c++20','-O0','-c',str(folder/(name+'.cpp')),'-o',str(obj)],check=True)
    output=subprocess.check_output(['nm','-g','-C','--defined-only',str(obj)],text=True)
    symbols.append(sorted(line.split(maxsplit=1)[1] for line in output.splitlines() if 'ps2::iop::native_music::' in line))
   self.assertTrue(symbols[0]);self.assertEqual(*symbols)
   # An exported source tree must contain the private dependency, not rely on cwd.
   (folder/'native_lossless_reader.inc').unlink()
   missing=subprocess.run(['g++','-std=c++20','-fsyntax-only',str(folder/'native_lossless_music.cpp')],capture_output=True,text=True)
   self.assertNotEqual(missing.returncode,0)
   self.assertIn('native_lossless_reader.inc',missing.stderr)

 def test_actual_dependency_inventory_and_binding_loops(self):
  trees={n:ast.parse((ROOT/'tools'/n).read_text()) for n in ('build_windows.py','package_port.py')}
  inventories=[]
  for tree in trees.values():
   assignment=next(n for n in tree.body if isinstance(n,ast.Assign) and isinstance(n.targets[0],ast.Name) and n.targets[0].id=='ADX_SOURCES')
   inventories.append(ast.literal_eval(assignment.value))
  self.assertEqual(*inventories);self.assertEqual(inventories[0].count(SOURCE),1)
  build=next(n for n in trees['build_windows.py'].body if isinstance(n,ast.FunctionDef) and n.name=='validate_slice_receipts')
  binding=next(n for n in build.body if isinstance(n,ast.For) and isinstance(n.iter,ast.Name) and n.iter.id=='ADX_SOURCES')
  with tempfile.TemporaryDirectory() as folder:
   root=Path(folder);path=root/SOURCE;path.parent.mkdir(parents=True);path.write_bytes(b'fixture-reader')
   def file_binding(p):
    data=Path(p).read_bytes();return {'size':len(data),'sha256':hashlib.sha256(data).hexdigest()}
   scope={'ADX_SOURCES':(SOURCE,),'runtime':root,'result':{},'file_binding':file_binding}
   code=compile(ast.Module(body=[binding],type_ignores=[]),'actual-decoder-binding','exec')
   exec(code,scope);first=scope['result']['decoder_sources'][SOURCE]
   path.write_bytes(b'drifted-reader');exec(code,scope)
   self.assertNotEqual(first,scope['result']['decoder_sources'][SOURCE])
   path.unlink()
   with self.assertRaises(FileNotFoundError):exec(code,scope)
  verify=next(n for n in trees['package_port.py'].body if isinstance(n,ast.FunctionDef) and n.name=='verify_archive')
  check=next(n for n in ast.walk(verify) if isinstance(n,ast.If) and any(isinstance(c,ast.Constant) and c.value=='native ADX decoder source inventory missing' for c in ast.walk(n)) and isinstance(n.test,ast.Call))
  def fail(message):raise ValueError(message)
  scope={'ADX_SOURCES':(SOURCE,),'bound':{SOURCE:'1'*64},'SHA':re.compile('[0-9a-f]{64}'),'fail':fail}
  code=compile(ast.Module(body=[check],type_ignores=[]),'actual-package-inventory','exec')
  exec(code,scope)
  for bound in ({},{SOURCE:'bad'}):
   scope['bound']=bound
   with self.assertRaisesRegex(ValueError,'decoder source inventory missing'):exec(code,scope)
if __name__=='__main__':unittest.main()
