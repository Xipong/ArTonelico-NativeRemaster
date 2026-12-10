"""Original Shop quantity draw/ACK and original numeric input. No transactions."""
import os, sys, hashlib
from pathlib import Path
from items_kernel_sources import run_items_kernel, shop_coordinator_source
from native_compilation_fixture import compilation
import test_shop_pointer as base
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))

def main():
 elf,cpp=base.build_cpp();raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 product=compilation('recipe_pointer',raw=raw,elf=elf)
 src={u:product.files[f'unit_{u}.cpp'].decode() for u in ('0005','0006','0007','0077','0082')}
 pins=old.PINS|{'0077':'d70673137ea00cf15e4cd9c39f582ccc75d0916e9723a26d8c92912cae5d8288',
                '0082':'0204c88621c6a6d7f6f464e7a82b821192a8304673200cc226dcaeab99af8b13'}
 for u in src:
  assert hashlib.sha256(product.original[f'unit_{u}.cpp']).hexdigest()==pins[u],u
 specs=[('0077','buy_qty',0x2dc5e8,0x2dc650),('0077','sell_qty',0x2dcf9c,0x2dd004),('0082','quantity_draw',0x30944c,0x309598),('0082','quantity_input',0x3093d4,0x30944c),('0082','quantity_hide',0x3095e4,0x30961c),('0007','numeric',0x11f7e4,0x11fa80),('0007','increase',0x11fa80,0x11fb28),('0007','decrease',0x11fb28,0x11fbf0),('0007','reset_descriptors',0x11d770,0x11d94c),('0006','template_draw',0x119060,0x119088),('0005','template_loop',0x1163b0,0x116420)]
 declarations=''.join(f'void {n}(Cpu&,unsigned,unsigned);\n' for u,n,a,b in specs)
 cpp=shop_coordinator_source(cpp,declarations)
 cpp=cpp.replace('void unit_0005(Cpu&c,unsigned e,unsigned){check(e==144,"geometry state restore");c.pc=c.r[31].w[0];}', '''void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==136)return template_loop(c,0,d);if(e==148){if(ld16(c.r[5].w[0]+12)==11)return geometry_native(c,0,d);c.pc=c.r[31].w[0];return;}check(e==144,"state boundary");c.pc=c.r[31].w[0];}''')
 cpp=cpp.replace('check(e==73||e==76,"geometry return");','if(e==77)return template_draw(c,0,d);check(e==73||e==76,"geometry return");')
 cpp=cpp.replace(' if(e==157)return',' if(e==176)return numeric(c,0,d);if(e==183)return increase(c,0,d);if(e==184)return decrease(c,0,d);if(e==41)return reset_descriptors(c,0,d);\n if(e==157)return')
 cpp+='\nvoid unit_0082(Cpu&c,unsigned e,unsigned d){if(e==209)return quantity_input(c,0,d);if(e==220)return quantity_hide(c,0,d);throw std::runtime_error("unexpected quantity edge");}\n'
 cpp+='void unit_000F(Cpu&c,unsigned e,unsigned){check(e==139||e==158,"settled animation boundary");c.pc=c.r[31].w[0];}\nvoid unit_0004(Cpu&c,unsigned e,unsigned){check(e==255,"alpha boundary");c.pc=c.r[31].w[0];}\nnamespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected quantity division");}}\n'
 cpp+=''.join(old.wrap(n,old.part(src[u],a,b)) for u,n,a,b in specs)
 support=(ROOT/'tests/shop_quantity_desktop.cpp').read_text()
 cpp='#include "desktop_pointer.hpp"\n#include "input/desktop/coordinator.hpp"\n#include AT1_KERNEL_CPP\n#include <thread>\n#define main bridge_unit_main\n'+cpp+'\n#undef main\n'+support
 run_items_kernel(cpp, elf)


def test_shop_quantity_desktop(raw_aot):
    main()


if __name__=='__main__':main()
