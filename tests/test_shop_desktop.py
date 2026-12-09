"""Production Shop capture/ACK/checked setter/original browse consumer."""
import os
from pathlib import Path
from items_kernel_sources import run_shop_desktop
import test_shop_pointer as base
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 elf,cpp=base.build_cpp();raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 l=(raw/'unit_0010.cpp').read_text();b=(raw/'unit_0005.cpp').read_text()
 f=(ROOT/'tests/items_kernel_host.hpp').read_text()
 start=cpp.index('namespace ps2 {');end=cpp.index('using namespace ps2;')
 cpp=cpp[:start]+f+cpp[end:]
 cpp=cpp.replace('using namespace ps2;','using namespace ps2;\nnamespace dp=ps2::at1_desktop_pointer;auto&co=dp::session();auto&transport=desktop_input::pointer_bridge();\nvoid draw_native(Cpu&,unsigned,unsigned);void tail_native(Cpu&,unsigned,unsigned);',1)
 cpp=cpp.replace('void unit_0005(Cpu&c,unsigned e,unsigned){check(e==144,"geometry state restore");c.pc=c.r[31].w[0];}', '''void unit_0005(Cpu&c,unsigned e,unsigned d){
 if(e==136)return tail_native(c,0,d);
 if(e==148){if(ld16(c.r[5].w[0]+12)==11)return geometry_native(c,0,d);c.pc=c.r[31].w[0];return;}
 check(e==144||e==139,"text/icon/state boundary");c.pc=c.r[31].w[0];}''')
 cpp=cpp.replace(' if(e==157)return',' if(e==39||e==98){c.pc=c.r[31].w[0];return;}\n if(e==157)return')
 cpp=cpp.replace(' if(e==221)return',' if(e==209||e==211){c.pc=c.r[31].w[0];return;}\n if(e==221)return')
 cpp=cpp.replace('capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});','capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});co.items_target_observe(c,0x11715c,ram());')
 cpp=cpp.replace('bridge.pressed_read(ram(),binding,{0x11e870,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]},ld32(0xadea30))','co.selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))')
 for pc in [0x2dc1f0,0x2dcc9c]:cpp=cpp.replace(f'L_{pc:08X}:\n',f'L_{pc:08X}:\n co.shop_observe(c,0x{pc:x},ram());\n')
 draw=old.part(l,0x142338,0x142730)
 draw=draw.replace('L_00142338:\n','L_00142338:\n co.recipe_observe(c,ps2::at1_recipe_pointer::Seam::list_begin,ram());\n')
 draw=draw.replace('L_00142704:\n','L_00142704:\n co.recipe_observe(c,ps2::at1_recipe_pointer::Seam::list_rendered,ram());\n')
 cpp+=old.wrap('draw_native',draw)+old.wrap('tail_native',old.part(b,0x1163b0,0x116420))
 support=(ROOT/'tests/shop_desktop_fixture.cpp').read_text()
 cpp='#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include <thread>\n#define main bridge_unit_main\n'+cpp+'\n#undef main\n'+support
 cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert cpp.count(cancel_read)==1
 cpp=cpp.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','co.selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 run_shop_desktop(cpp, elf, optimization='-O1')


def test_shop_desktop(raw_aot):
    main()


if __name__=='__main__':main()
