"""Original Shop quantity draw/ACK and original numeric input. No transactions."""
import os,sys,hashlib,shlex,subprocess,tempfile
from pathlib import Path
import test_shop_pointer as base
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_pointer_units as pointer

def main():
 elf,cpp=base.build_cpp();raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in ('0005','0006','0007','0077','0082')}
 for u in src:
  expected=(recipe.UNIT_SHA256|recipe.TARGET_UNIT_SHA256).get(f'unit_{u}.cpp',old.PINS.get(u))
  assert hashlib.sha256(src[u].encode()).hexdigest()==expected,u
 read=pointer.desktop_selector_read('selector_pressed','ld32((c.r[15].w[0] - 5584u))')
 replacement=f'    set32(c.r[15], {read});\n'
 before=pointer.DESKTOP_INCLUDE+src['0007'].replace(pointer.READ_PREFIX+pointer.READ+pointer.AND,pointer.READ_PREFIX+replacement+pointer.AND,1)
 src['0007']=recipe.transform_unit('unit_0007.cpp',before,desktop_modal=True)
 src['0082']=recipe.transform_unit('unit_0082.cpp',src['0082'],desktop_modal=True)
 f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')[0]
 start=cpp.index('namespace ps2 {');end=cpp.index('using namespace ps2;');cpp=cpp[:start]+f+cpp[end:]
 specs=[('0077','buy_qty',0x2dc5e8,0x2dc650),('0077','sell_qty',0x2dcf9c,0x2dd004),('0082','quantity_draw',0x30944c,0x309598),('0082','quantity_input',0x3093d4,0x30944c),('0082','quantity_hide',0x3095e4,0x30961c),('0007','numeric',0x11f7e4,0x11fa80),('0007','increase',0x11fa80,0x11fb28),('0007','decrease',0x11fb28,0x11fbf0),('0007','reset_descriptors',0x11d770,0x11d94c),('0006','template_draw',0x119060,0x119088),('0005','template_loop',0x1163b0,0x116420)]
 declarations=''.join(f'void {n}(Cpu&,unsigned,unsigned);\n' for u,n,a,b in specs)
 cpp=cpp.replace('using namespace ps2;','using namespace ps2;\nnamespace dp=ps2::at1_desktop_pointer;auto&co=dp::session();auto&transport=desktop_input::pointer_bridge();\n'+declarations,1)
 cpp=cpp.replace('void unit_0005(Cpu&c,unsigned e,unsigned){check(e==144,"geometry state restore");c.pc=c.r[31].w[0];}', '''void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==136)return template_loop(c,0,d);if(e==148){if(ld16(c.r[5].w[0]+12)==11)return geometry_native(c,0,d);c.pc=c.r[31].w[0];return;}check(e==144,"state boundary");c.pc=c.r[31].w[0];}''')
 cpp=cpp.replace('check(e==73||e==76,"geometry return");','if(e==77)return template_draw(c,0,d);check(e==73||e==76,"geometry return");')
 cpp=cpp.replace(' if(e==157)return',' if(e==176)return numeric(c,0,d);if(e==183)return increase(c,0,d);if(e==184)return decrease(c,0,d);if(e==41)return reset_descriptors(c,0,d);\n if(e==157)return')
 cpp=cpp.replace('capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});','capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});co.items_target_observe(c,0x11715c,ram());')
 cpp+='\nvoid unit_0082(Cpu&c,unsigned e,unsigned d){if(e==209)return quantity_input(c,0,d);if(e==220)return quantity_hide(c,0,d);throw std::runtime_error("unexpected quantity edge");}\n'
 cpp+='void unit_000F(Cpu&c,unsigned e,unsigned){check(e==139||e==158,"settled animation boundary");c.pc=c.r[31].w[0];}\nvoid unit_0004(Cpu&c,unsigned e,unsigned){check(e==255,"alpha boundary");c.pc=c.r[31].w[0];}\nnamespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected quantity division");}}\n'
 cpp+=''.join(old.wrap(n,old.part(src[u],a,b)) for u,n,a,b in specs)
 support=(ROOT/'tests/shop_desktop_fixture.cpp').read_text().split('void show(')[0]
 support+=(ROOT/'tests/shop_quantity_desktop.cpp').read_text()
 cpp='#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include <thread>\n#define main bridge_unit_main\n'+cpp+'\n#undef main\n'+support
 with tempfile.TemporaryDirectory() as td:
  td=Path(td);p=td/'quantity.cpp';p.write_text(cpp);exe=td/'quantity'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen','at1_shop_pointer')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),str(elf)],check=True,timeout=30)


def test_shop_quantity_desktop(raw_aot):
    main()


if __name__=='__main__':main()
