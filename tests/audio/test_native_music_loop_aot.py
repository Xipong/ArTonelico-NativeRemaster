"""Actual pinned loop callback proof; no retail source/assets committed."""
import hashlib,json,os,subprocess,tempfile,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
RANGES=[('intro',0x3aa980,0x3aaa38,'fb02a51671cafeb9c77696c8ca1b868d968182bfb80f2bf97bdc06b9dcaaff13','bf70d3ef31adb0775f74ce724761146d985be14afddcbc24e6d34b818fa21a71'),('repeat',0x3aaa38,0x3aabd0,'0dbc7b8b54d05253de775a32d181dd08d9a0c9a5c3b7a5a337846597a072c8f6','f96b5810b73708f66c4aa4879bd95fc8ec7fc7ef808a45700e9ad911dbf59815')]
def extract(raw,elf,out):
 source=(raw/'unit_00AA.cpp').read_text();data=elf.read_bytes()
 assert hashlib.sha256(data).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 inc=''
 for name,start,end,aot_digest,elf_digest in RANGES:
  body=source[source.index(f'L_{start:08X}:\n'):source.index(f'L_{end:08X}:\n')]
  assert hashlib.sha256(body.encode()).hexdigest()==aot_digest
  assert hashlib.sha256(data[start-0xff000:end-0xff000]).hexdigest()==elf_digest
  # Only compiler-specific tailcall attribute is removed. Instructions, branches,
  # original label text and calls stay intact; external contracts are in C++.
  body=body.replace('[[clang::musttail]] ','')
  # Observe the same exact boundaries as production; original instructions stay intact.
  for pc in (0x3aa980,0x3aaa08,0x3aaa38,0x3aaba0,0x3aabb0):
   label=f'L_{pc:08X}:\n';body=body.replace(label,label+f'    proof::observe_loop(c,0x{pc:x});\n')
  inc+='namespace original_'+name+' { using namespace proof; void run(Cpu&c){const unsigned depth=0;\n'+body+'}}\n'
 out.write_text(inc)
class LoopAot(unittest.TestCase):
 def test_actual_callbacks(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('requires private pinned AT1_GENERATED and AT1_ELF')
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);extract(Path(os.environ['AT1_GENERATED']),Path(os.environ['AT1_ELF']),tmp/'native_music_loop_aot.inc')
   exe=tmp/'loop';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O0','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),str(ROOT/'tests/audio/native_music_loop_aot_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True);result=subprocess.run([str(exe)],text=True,capture_output=True)
   self.assertEqual(result.returncode,0,result.stderr)
   metrics=json.loads(result.stdout);self.assertEqual(metrics['cases'],54)
   print(result.stdout.strip())
   # A wrongly inferred loop start must make this original-source fixture red.
   inc=tmp/'native_music_loop_aot.inc';text=inc.read_text();old='c.r[5].d[0] = c.r[19].d[0] + 0ull;';self.assertIn(old,text)
   inc.write_text(text.replace(old,'c.r[5].d[0] = c.r[19].d[0] + 32ull;',1));subprocess.run(cmd,check=True)
   mutant=subprocess.run([str(exe)],capture_output=True);self.assertNotEqual(mutant.returncode,0)
if __name__=='__main__':unittest.main()
