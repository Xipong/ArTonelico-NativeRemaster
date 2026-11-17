"""Production Items kernel/coordinator + pinned actual AOT; no full game build."""
from pathlib import Path
import os,shlex,tempfile,subprocess,unittest
import test_native_recipe_pointer as original
ROOT=Path(__file__).resolve().parents[1]
class WideRecipeDesktop(unittest.TestCase):
 def test_native_kernel_and_coordinator(self):
    import instrument_recipe_pointer_units as recipe
    original.GENERATED=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
    case=original.RecipeTests('test_exact_native_chain');case.source_only=True
    case.elf=Path(os.environ['AT1_ELF']);case.instrumenter=recipe
    prefix,bodies=case.test_exact_native_chain()
    prefix=prefix[prefix.index('using namespace ps2;'):prefix.index('int main(')]
    common='ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
    bodies=bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");',common+'row_rendered,ram());')
    bodies=bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");',common+'list_rendered,ram());')
    bodies=bodies.replace('L_00142338:\n','L_00142338:\n'+common+'list_begin,ram());\n',1)
    bodies=bodies.replace('L_003132E8:\n','L_003132E8:\n'+common+'before_mapping,ram());\n',1)
    a,b=bodies.index('void input_native(Cpu &c,'),bodies.index('void accept_native(Cpu &c,')
    selector=original.part((original.GENERATED/'unit_0007.cpp').read_text(),0x11e830,0x11efbc)
    old='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));'
    anchor=recipe.PREFIX+recipe.READ+recipe.SUFFIX
    assert selector.count(anchor)==1
    selector=selector.replace(anchor,recipe.PREFIX+'    set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));\n'+recipe.SUFFIX)
    bodies=bodies[:a]+original.wrap('input_native',selector)+bodies[b:]
    import instrument_widescreen_units as wide
    src=Path(os.environ.get('AT1_WIDE_GENERATED',os.environ['AT1_SYSTEM_MENU_GENERATED']))
    files={n:(src/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    rendered,_=wide.composition_transform(files,True)
    def part(s,a,b):return s[s.index(f'L_{a:08X}:'):s.index(f'L_{b:08X}:')]
    for name,text,a,b in [('caps',rendered['unit_0005.cpp'].decode(),0x1147e8,0x114a28),('fill',rendered['unit_0005.cpp'].decode(),0x114ccc,0x114f44),('strip',files['unit_0008.cpp'].decode(),0x123bd8,0x123f40)]:
      bodies+=f'void {name}(Cpu &c,unsigned depth){{\n'+part(text,a,b)+'}\n'
    bodies=bodies.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
    bodies=bodies.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
    for pc,seam in ((0x317488,'allocation_ready'),(0x312ec8,'recipe_enter'),(0x313558,'recipe_return'),(0x317490,'allocation_retire')):
      bodies+=f'void seam_{pc:x}(Cpu &c){{'+common+seam+',ram());}\n'
    f=(ROOT/'tests/wide_recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')
    with tempfile.TemporaryDirectory() as d:
      path=Path(d);source=path/'items-desktop.cpp';binary=path/'items-desktop'
      source.write_text('#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+bodies+f[1])
      inc=['-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host')]
      flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
      modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
      command=[*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-pthread',*flags,*inc,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(source),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(binary)]
      result=subprocess.run(command,capture_output=True,text=True,timeout=240);self.assertEqual(result.returncode,0,result.stdout+result.stderr)
      result=subprocess.run([str(binary),os.environ['AT1_ELF']],capture_output=True,text=True,timeout=60);self.assertEqual(result.returncode,0,result.stdout+result.stderr);print(result.stdout)
if __name__=='__main__':unittest.main()




