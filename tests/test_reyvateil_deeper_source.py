"""Pinned Reyvateil deeper update/cancel predicates and cache mapping."""
from pathlib import Path
import hashlib, os, re, shutil, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
from retail_test_inputs import private_path
GENERATED=private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
UNIT=GENERATED/'unit_0075.cpp' if GENERATED else None
ELF=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
SHA='864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6'
ELF_SHA='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
def extract(source):
    if hashlib.sha256(source.encode()).hexdigest()!=SHA:raise ValueError('Reyvateil source drift')
    result=''
    for name,lo,hi in [('stage2_update',0x2d51dc,0x2d5280),('stage4_initialize',0x2d55bc,0x2d5668),('stage4_update',0x2d5668,0x2d56bc),('stage5_update',0x2d58a8,0x2d5984)]:
        start,end=f'L_{lo:08X}:',f'L_{hi:08X}:'
        assert source.count(start)==source.count(end)==1
        body=source.split(start,1)[1].split(end,1)[0]
        labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
        traps=''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in sorted(missing))
        result+=f'void {name}(Cpu&c,std::uint32_t entry,std::uint32_t depth){{{body}\nreturn;\n{traps}}}\n'
    return result
class ReyvateilDeeperSource(unittest.TestCase):
    def test_source_drift(self):
        if UNIT is None or not UNIT.is_file():self.skipTest('private exact AOT unavailable')
        with self.assertRaisesRegex(ValueError,'source drift'):extract(UNIT.read_text()+'\n')
    def test_actual_deeper_handlers(self):
        if UNIT is None or not UNIT.is_file():self.skipTest('private exact AOT unavailable')
        cxx=os.environ.get('CXX') or shutil.which('c++')
        if not cxx:self.skipTest('existing C++20 compiler unavailable')
        scaffold=(ROOT/'tests/reyvateil_deeper_source.cpp').read_text();self.assertEqual(scaffold.count('/* ORIGINAL_FUNCTIONS */'),1)
        with tempfile.TemporaryDirectory() as d:
            d=Path(d);source=d/'reyvateil.cpp';table=d/'table';binary=d/'reyvateil'
            source.write_text(scaffold.replace('/* ORIGINAL_FUNCTIONS */',extract(UNIT.read_text())))
            p=subprocess.run([cxx,'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/runtime/include'),str(source),'-o',str(binary)],capture_output=True,text=True,timeout=90)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            env=os.environ.copy();env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=0' # LSan cannot run under the managed debugger.
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30,env=env)
            self.assertEqual(p.returncode,0,p.stdout+p.stderr);self.assertIn('Reyvateil deeper source PASS',p.stdout)
if __name__=='__main__':unittest.main()
