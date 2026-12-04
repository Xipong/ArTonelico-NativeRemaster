"""Original Shop Buy/Sell root draw/ACK and input; no initializers."""
from pathlib import Path
import os,shlex,tempfile,subprocess,hashlib
import test_items_confirmation as source
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 prefix,endpoints,bodies=source.source_parts();prefix=prefix[prefix.index('using namespace ps2;'):]
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);s=(raw/'unit_006F.cpp').read_text();shop=(raw/'unit_0077.cpp').read_text()
 assert hashlib.sha256(shop.encode()).hexdigest()=='d70673137ea00cf15e4cd9c39f582ccc75d0916e9723a26d8c92912cae5d8288'
 bodies+=old.wrap('category_move_native',old.part((raw/'unit_0007.cpp').read_text(),0x11efbc,0x11f238))
 bodies+=old.wrap('confirm_input',old.part(s,0x2bec40,0x2bec78).replace('L_002BEC40:\n','L_002BEC40:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec40,ram());\n'))
 bodies+=old.wrap('shop_buy_confirm',old.part(shop,0x2dc770,0x2dc810))+old.wrap('shop_sell_confirm',old.part(shop,0x2dd124,0x2dd1c4))
 root=(raw/'unit_0076.cpp').read_text()
 assert hashlib.sha256(root.encode()).hexdigest()=='e6fcd509a0452f2a97b1c2d73704d08e1588a2e245c1b7fbf98180b276c4eea4'
 root_body=root[root.index('L_002DBFD0:'):].rsplit('\n}',2)[0]
 for e,label in ((1,'L_002DC000'),(2,'L_002DC008'),(3,'L_002DC048')):
  root_body=root_body.replace(f'[[clang::musttail]] return unit_0077(c, {e}u, depth);',f'goto {label};')
 root_body+='\n'+old.part(shop,0x2dc000,0x2dc058)
 bodies+=old.wrap('shop_root_input',root_body)

 bodies=bodies.replace('check(confirm.row(ram(),c.r[29].w[0],c.r[21].w[0]),"actual confirm packet chain");','ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());')
 bodies=bodies.replace('check(confirm.finish(ram(),c.r[29].w[0],c.r[16].w[0],shown),"confirm finish");','ps2::at1_desktop_pointer::session().items_observe(c,0x2bee10,ram());')
 bodies=bodies.replace('L_002BEC78:\n','L_002BEC78:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec78,ram());\n')
 bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
 cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert bodies.count(cancel_read)==1
 bodies=bodies.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 endpoints='void input_native(Cpu&,unsigned,unsigned);\n'+endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==135){input_native(c,0,d);return;}')
 endpoints+='\nvoid confirm_input(Cpu&,unsigned,unsigned);void unit_006F(Cpu&c,unsigned e,unsigned d){check(e==274,"confirmation input only, not a transaction initializer");confirm_input(c,0,d);}\n'
 f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')[0]
 shared=(ROOT/'tests/shop_desktop_fixture.cpp').read_text().split('// SHARED SHOP PRESENTATION BEGIN\n')[1].split('// SHARED SHOP PRESENTATION END')[0]
 support=(ROOT/'tests/shop_root_desktop.cpp').read_text().replace('void cpu(){',shared+'\nvoid cpu(){',1)
 with tempfile.TemporaryDirectory() as td:
  td=Path(td);p=td/'confirmation.cpp';p.write_text('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f+prefix+endpoints+bodies+support);exe=td/'confirm'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)


def test_shop_root_desktop(raw_aot):
    main()


if __name__=='__main__':main()
