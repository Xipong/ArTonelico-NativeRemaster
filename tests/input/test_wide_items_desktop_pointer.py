"""Production Items kernel/coordinator + pinned actual AOT; no full game build."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from items_kernel_sources import ITEMS_KERNEL_INCLUDES, WIDE_LIST_KERNEL_SOURCES, controlled_geometry, wide_list_producers
import os,shlex,sys,tempfile,subprocess,unittest
import pytest
import test_native_items_pointer as original
ROOT=Path(__file__).resolve().parents[2]
@pytest.mark.usefixtures("wide_stage")
class WideItemsDesktop(unittest.TestCase):
 def test_native_kernel_and_coordinator(self):
    case=original.Items('test_original_list_consumers');case.source_only=True
    bodies=case.test_original_list_consumers()
    prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text()
    prefix=prefix[prefix.index('using namespace ps2;'):prefix.index('int main(')]
    common='ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
    bodies=bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");',common+'row_rendered,ram());')
    bodies=bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");',common+'list_rendered,ram());')
    bodies=bodies.replace('L_00142338:\n','L_00142338:\n'+common+'list_begin,ram());\n',1)
    bodies=bodies.replace('L_002C4CA8:\n','L_002C4CA8:\nps2::at1_desktop_pointer::session().items_observe(c,0x2c4ca8,ram());\n',1)
    bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
    cancel='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
    assert bodies.count(cancel)==1
    bodies=bodies.replace(cancel,cancel.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
    sys.path.insert(0,str(ROOT/'tools'))
    generated = os.environ.get('AT1_WIDE_GENERATED') or os.environ['AT1_SYSTEM_MENU_GENERATED']
    bodies += wide_list_producers(Path(generated), Path(os.environ['AT1_ELF']))
    endpoints=(ROOT/'tests/items_source_endpoints.hpp').read_text()
    endpoints=endpoints.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
    endpoints=endpoints.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
    f=(ROOT/'tests/items_desktop_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
    with tempfile.TemporaryDirectory() as d:
      path=Path(d);source=path/'items-desktop.cpp';binary=path/'items-desktop'
      source.write_text(controlled_geometry('#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+endpoints+bodies+f[1], wide_geometry='true'))
      inc=[*ITEMS_KERNEL_INCLUDES]
      flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []

      command=[*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-DAT1_TEST_WIDE_PACKETS','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-pthread',*flags,*inc,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(source),*WIDE_LIST_KERNEL_SOURCES,'-Wl,--gc-sections','-o',str(binary)]
      result=subprocess.run(command,capture_output=True,text=True,timeout=240);self.assertEqual(result.returncode,0,result.stdout+result.stderr)
      result=subprocess.run([str(binary),os.environ['AT1_ELF']],capture_output=True,text=True,timeout=60);self.assertEqual(result.returncode,0,result.stdout+result.stderr);print(result.stdout)
if __name__=='__main__':unittest.main()




