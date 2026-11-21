"""Production Shop bridge with original type11 geometry and browse handlers."""
import os,hashlib,shlex,subprocess,tempfile
from pathlib import Path
import test_shop_browsing_source as source
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def build_cpp():
 elf,prefix,decl,fixture,bodies=source.source_parts()
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 b=(raw/'unit_0005.cpp').read_text();a=(raw/'unit_0007.cpp').read_text();r=(raw/'unit_0006.cpp').read_text()
 for text,pin in [(b,old.PINS['0005']),(a,old.PINS['0007']),(r,old.PINS['0006'])]:assert hashlib.sha256(text.encode()).hexdigest()==pin
 geometry=old.part(b,0x116588,0x116608).split('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);')[0]
 geometry+='if(ld16(c.r[21].w[0]+12)!=11)throw std::runtime_error("not type11");goto L_00116D20;\n'+old.part(b,0x116d20,0x116dec)+old.part(b,0x117154,0x117164)
 geometry=geometry.replace('L_0011715C:\n','L_0011715C:\n capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});\n')
 bodies+=old.wrap('geometry_native',geometry)+old.wrap('params_native',old.part(a,0x11fbf0,0x11fc64))+old.wrap('return_native','if(entry==76)goto L_00119030;\n'+old.part(r,0x118fe4,0x119060))
 bodies=bodies.replace('    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));','    set32(c.r[15],bridge.pressed_read(ram(),binding,{0x11e870,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},ld32(0xadea30)));',1)
 fixture=fixture.split('int main(')[0]
 fixture=fixture.replace(' if(e==157)return',' if(e==185)return params_native(c,0,d);\n if(e==188){check(c.r[5].w[0]==c.r[29].w[0]+272,"type11 completed panel call");c.pc=c.r[31].w[0];return;}\n if(e==157)return')
 setup=(ROOT/'tests/shop_pointer_fixture.cpp').read_text()
 pre,post=setup.split('// SOURCE FIXTURE')
 cpp=prefix+'#include "at1_shop_pointer.hpp"\n'+decl+pre+fixture+post+bodies
 return elf,cpp

def main():
 elf,cpp=build_cpp()
 with tempfile.TemporaryDirectory() as td:
  td=Path(td);p=td/'shop.cpp';p.write_text(cpp);exe=td/'shop'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'native/at1_shop_pointer.cpp'),str(p),'-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),str(elf)],check=True,timeout=30)


def test_shop_pointer(raw_aot):
    main()


if __name__=='__main__':main()
