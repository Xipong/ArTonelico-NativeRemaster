"""Production Items kernel/coordinator + pinned actual AOT; no full game build."""
from pathlib import Path
import os,shlex,tempfile,subprocess,unittest
import test_native_items_pointer as original
ROOT=Path(__file__).resolve().parents[1]
class ConfirmationKernel(unittest.TestCase):
 def test_confirmation_setter(self):
    case=original.Items('test_original_list_consumers');case.source_only=True
    bodies=case.test_original_list_consumers()
    raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
    a=(raw/'unit_0007.cpp').read_text()
    bodies+=original.wrap('category_move_native',original.part(a,0x11efbc,0x11f238))
    prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text()
    prefix=prefix[prefix.index('using namespace ps2;'):prefix.index('int main(')]
    common='ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
    bodies=bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");',common+'row_rendered,ram());')
    bodies=bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");',common+'list_rendered,ram());')
    bodies=bodies.replace('L_00142338:\n','L_00142338:\n'+common+'list_begin,ram());\n',1)
    bodies=bodies.replace('L_002C4CA8:\n','L_002C4CA8:\nps2::at1_desktop_pointer::session().items_observe(c,0x2c4ca8,ram());\n',1)
    bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
    f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
    with tempfile.TemporaryDirectory() as d:
      path=Path(d);source=path/'items-desktop.cpp';binary=path/'items-desktop'
      source.write_text('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+(ROOT/'tests/items_source_endpoints.hpp').read_text()+bodies+f[1])
      inc=['-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host')]
      flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
      modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
      command=[*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-pthread',*flags,*inc,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(source),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(binary)]
      result=subprocess.run(command,capture_output=True,text=True,timeout=240);self.assertEqual(result.returncode,0,result.stdout+result.stderr)
      result=subprocess.run([str(binary),os.environ['AT1_ELF']],capture_output=True,text=True,timeout=60);self.assertEqual(result.returncode,0,result.stdout+result.stderr);print(result.stdout)
if __name__=='__main__':unittest.main()

