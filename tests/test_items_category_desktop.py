"""Category actual packet chain plus production coordinator and native selector."""
from pathlib import Path
from items_kernel_sources import ITEMS_KERNEL_INCLUDES, WIDE_LIST_KERNEL_SOURCES, controlled_geometry, wide_list_producers, selector_fixture
import os,shlex,tempfile,subprocess,sys
import test_items_categories as source
ROOT=Path(__file__).resolve().parents[1]
def main():
 prefix,endpoints,bodies=source.source_parts()
 prefix=prefix[prefix.index('using namespace ps2;'):]
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 import test_native_items_pointer as old
 bodies+=old.wrap('category_move_native',old.part((raw/'unit_0007.cpp').read_text(),0x11efbc,0x11f238))
 bodies=bodies.replace('check(tabs.row(ram(),c.r[29].w[0],record),"actual category packet chain");','ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());')
 bodies=bodies.replace('check(tabs.finish(ram(),c.r[29].w[0],c.r[19].w[0],captured),"category finished actual draw");','ps2::at1_desktop_pointer::session().items_observe(c,0x2c479c,ram());')
 bodies=bodies.replace('L_002C44CC:\n','L_002C44CC:\nps2::at1_desktop_pointer::session().items_observe(c,0x2c44cc,ram());\n',1)
 capture='{const auto record=c.r[21].w[0];for(unsigned i=0;i<8;++i)if(record==0x421260+48*(i<4?3+5*i:22+3*(i-4))) ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());}'
 assert capture in bodies
 bodies=bodies.replace(capture,'ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());')
 bodies=bodies.replace('L_00142338:\n','L_00142338:\nps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::list_begin,ram());\n',1)
 bodies=bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");','ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::list_rendered,ram());')
 bodies=bodies.replace('L_002C4CA8:\n','L_002C4CA8:\nps2::at1_desktop_pointer::session().items_observe(c,0x2c4ca8,ram());\n',1)
 bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')

 cancel='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert bodies.count(cancel)==1
 bodies=bodies.replace(cancel,cancel.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 import items_empty_source_support
 bodies,endpoints=items_empty_source_support.attach(bodies,endpoints,raw)
 # Exercise category captures alongside the real widescreen list producer.
 sys.path.insert(0,str(ROOT/"tools"))
 bodies += wide_list_producers(Path(os.environ.get('AT1_WIDE_GENERATED') or raw), Path(os.environ['AT1_ELF']))
 prefix='bool packet_mode=false;unsigned omit_record=0; void caps(ps2::Cpu&,unsigned); void fill(ps2::Cpu&,unsigned); void strip(ps2::Cpu&,unsigned);\n'+prefix
 endpoints=endpoints.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {if(e==24){if(packet_mode)caps(c,d);else c.pc=c.r[31].w[0];return;}if(e==39){if(packet_mode)fill(c,d);else c.pc=c.r[31].w[0];return;}')
 endpoints=endpoints.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode&&c.r[21].w[0]!=omit_record)strip(c,d);else c.pc=c.r[31].w[0];return;}')
 endpoints=endpoints.replace('void unit_0004(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected alternate renderer");}', 'void unit_0004(Cpu &c,unsigned,unsigned){if(!packet_mode)throw std::runtime_error("unselected alternate renderer");c.pc=c.r[31].w[0];}')
 endpoints+='namespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected EE breakpoint");}}\nvoid unit_0003(Cpu &c,unsigned e,unsigned){if(e==251)throw std::runtime_error("admitted row local scissor");c.pc=c.r[31].w[0];}\nvoid unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}\n'
 fixture=selector_fixture('category')
 support=fixture[1].split('int main(')[0]
 support=support.replace('void render_items(){','void render_items(){if(packet_mode){st32(0x100,0x1c01000);st32(0x130,1);std::memset(g_ram+0x1c01000,0,1024);}')
 end=Path(__file__).with_name('items_category_desktop.cpp').read_text()
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'category-desktop.cpp';exe=d/'tabs'
  p.write_text(controlled_geometry('#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+fixture[0]+prefix+endpoints+bodies+support+end, wide_geometry='true'))

  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread',*ITEMS_KERNEL_INCLUDES,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*WIDE_LIST_KERNEL_SOURCES,'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)

def test_items_category_desktop(raw_aot, wide_stage):
    main()


if __name__=='__main__':main()


