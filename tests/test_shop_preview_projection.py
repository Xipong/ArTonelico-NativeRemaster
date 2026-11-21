"""Original preview camera is unchanged by native presentation observations."""
from pathlib import Path
import hashlib,os,re,sys,subprocess,shlex,tempfile
ROOT=Path(__file__).resolve().parents[1]
def main():
 sys.path.insert(0,str(ROOT/'tools'));import instrument_widescreen_units as wide
 p=Path(os.environ['AT1_WIDE_GENERATED']);elf=Path(os.environ['AT1_ELF']);wide.elf_binding(elf)
 raw={n:(p/n).read_bytes() for n in wide.COMPOSITION_UNITS};out,_=wide.composition_transform(raw,True)
 s={}
 def part(n,a,b):return s[n][s[n].index(f'L_{a:08X}:'):s[n].index(f'L_{b:08X}:')]
 specs=[('identity','0090',0x341f68,0x341f90),('multiply','0090',0x341c70,0x341cb8),('projection','0090',0x342450,0x342788),('camera','000B',0x12c8b8,0x12c970)]
 s['0090']=(p/'unit_0090.cpp').read_text();assert hashlib.sha256(s['0090'].encode()).hexdigest()=='e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f';assert s['0090'].count(wide.ANCHOR_3D)==1;s['0090']=s['0090'].replace(wide.ANCHOR_3D,wide.ANCHOR_3D.replace(wide.DIV_1,wide.DIV_1+wide.CALL_3D));s['000B']=(p/'unit_000B.cpp').read_text();assert hashlib.sha256(s['000B'].encode()).hexdigest()=='b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6'
 bodies=''
 for name,n,a,b in specs:bodies+=f'void {name}(Cpu&c,unsigned depth){{\n'+part(n,a,b)+'}\n'
 text=(ROOT/'tests/shop_preview_projection.cpp').read_text().replace('// PRODUCERS',bodies)
 with tempfile.TemporaryDirectory() as d:
  q=Path(d);(q/'test.cpp').write_text(text);flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes',*flags,'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(q/'test.cpp'),str(ROOT/'native/at1_widescreen.cpp'),'-o',str(q/'test')],check=True)
  subprocess.run([str(q/'test'),str(elf)],check=True)


def test_shop_preview_projection(wide_stage):
    main()


if __name__=='__main__':main()
