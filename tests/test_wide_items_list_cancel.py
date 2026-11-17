"""Production Items kernel/coordinator + pinned actual AOT; no full game build."""
from pathlib import Path
import os,shlex,tempfile,subprocess,unittest
import test_native_items_pointer as original
ROOT=Path(__file__).resolve().parents[1]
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
    import instrument_widescreen_units as wide
    src=Path(os.environ.get('AT1_WIDE_GENERATED',os.environ['AT1_SYSTEM_MENU_GENERATED']))
    files={n:(src/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    rendered,_=wide.composition_transform(files,True)
    def part(s,a,b):return s[s.index(f'L_{a:08X}:'):s.index(f'L_{b:08X}:')]
    for name,text,a,b in [('caps',rendered['unit_0005.cpp'].decode(),0x1147e8,0x114a28),('fill',rendered['unit_0005.cpp'].decode(),0x114ccc,0x114f44),('strip',files['unit_0008.cpp'].decode(),0x123bd8,0x123f40)]:
      bodies+=f'void {name}(Cpu &c,unsigned depth){{\n'+part(text,a,b)+'}\n'
    endpoints=(ROOT/'tests/items_source_endpoints.hpp').read_text()
    endpoints=endpoints.replace('void unit_0005(Cpu &c,unsigned e,unsigned d) {','void unit_0005(Cpu &c,unsigned e,unsigned d) {\n if(e==24){caps(c,d);return;}if(e==39){fill(c,d);return;}')
    endpoints=endpoints.replace('if(e==270) {c.pc=c.r[31].w[0];return;}','if(e==270) {if(packet_mode)strip(c,d);else c.pc=c.r[31].w[0];return;}')
    f=(ROOT/'tests/wide_items_desktop_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
    addition=r'''
 for(int mode:{3,4})for(int scroll:{0,4}){birth_items(mode,scroll);packet_mode=true;check(wide.begin_frame(tick+1),"wide cancel frame");present_items();auto prior=dispatch_count;transport.click(tick,20000,20000,true);run_mapping();check(dispatch_count==prior,"wide cancel setter");check(run_input()==2,"wide original cancellation");check(run_input()!=2&&!ld32(0xadea30),"wide cancellation replay/global pad");wide.finish_frame(tick);}
 for(int fault=0;fault<4;++fault){birth_items();packet_mode=fault!=0;check(wide.begin_frame(tick+1),"wide cancel negative");present_items(fault!=1,fault!=2);if(fault==3)transport.publish_environment({true,true,false,true,4});transport.click(tick,20000,20000,true);run_mapping();check(run_input()!=2,"unproven wide cancellation");wide.finish_frame(tick);transport.publish_environment({true,true,false,true,3});}
'''
    needle=' std::cout<<"Items desktop kernel/coordinator PASS'
    assert needle in f[1];f[1]=f[1].replace(needle,addition+needle)
    with tempfile.TemporaryDirectory() as d:
      path=Path(d);source=path/'items-desktop.cpp';binary=path/'items-desktop'
      source.write_text('#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+endpoints+bodies+f[1])
      inc=['-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host')]
      flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
      modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
      command=[*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-pthread',*flags,*inc,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(source),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(binary)]
      result=subprocess.run(command,capture_output=True,text=True,timeout=240);self.assertEqual(result.returncode,0,result.stdout+result.stderr)
      result=subprocess.run([str(binary),os.environ['AT1_ELF']],capture_output=True,text=True,timeout=60);self.assertEqual(result.returncode,0,result.stdout+result.stderr);print(result.stdout)
if __name__=='__main__':unittest.main()




