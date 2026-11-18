"""Actual target draw -> presented ACK -> checked mover -> original selector/actor consumer."""
import os,shlex,subprocess,sys,tempfile
from pathlib import Path
import test_items_target as source
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 prefix,bodies,_=source.source_parts();prefix=prefix[prefix.index('using namespace ps2;'):]
 prefix=prefix.replace('constexpr unsigned P=', 'namespace dp=ps2::at1_desktop_pointer;auto&co=dp::session();auto&transport=desktop_input::pointer_bridge();\nconstexpr unsigned P=')
 prefix=prefix.replace('void unit_0070(Cpu&c,unsigned e,unsigned){','void grid_input(Cpu&,unsigned,unsigned);void unit_0070(Cpu&c,unsigned e,unsigned d){if(e==207){grid_input(c,0,d);return;}if(e==165){c.pc=c.r[31].w[0];return;}')
 prefix=prefix.replace('void unit_0007(Cpu&c,unsigned e,unsigned){','void input_native(Cpu&,unsigned,unsigned);void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==135){input_native(c,0,d);return;}')
 prefix+='\nvoid unit_0008(Cpu&c,unsigned e,unsigned){check(e==229,"cursor visibility endpoint");c.pc=c.r[31].w[0];}\nvoid unit_0011(Cpu&c,unsigned e,unsigned){check(e==309,"selector sound endpoint");c.pc=c.r[31].w[0];}\n'
 prefix=prefix.replace(' check(bridge.begin(ram(),12,{0,0,640,448,5},G,0x327d34),"target begin");',' Cpu begin{};begin.r[5].w[0]=G;begin.r[31].w[0]=0x327d34;co.items_target_observe(begin,0x2c22a4,ram());')
 prefix=prefix.replace('st32(SP+16,0x327d34);check(bridge.finish(ram(),SP,G,shown),"target finish");','st32(SP+16,0x327d34);Cpu finish{};finish.r[29].w[0]=SP;finish.r[16].w[0]=G;co.items_target_observe(finish,0x2c22d4,ram());')
 bodies=bodies.replace('check(bridge.row(ram(),c.r[29].w[0],c.r[21].w[0]),"completed target frame capture");','co.items_target_observe(c,0x11715c,ram());')
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);s=(raw/'unit_0007.cpp').read_text();g=(raw/'unit_0070.cpp').read_text()
 selector=old.part(s,0x11e830,0x11efbc).replace('    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));','    set32(c.r[15],co.selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32((c.r[15].w[0] - 5584u))));',1)
 bodies+=old.wrap('input_native',selector)+old.wrap('category_move_native',old.part(s,0x11efbc,0x11f238))
 bodies+=old.wrap('grid_input',old.part(g,0x2c20cc,0x2c22a4).replace('L_002C20CC:\n','L_002C20CC:\nco.items_target_observe(c,0x2c20cc,ram());\n'))
 import re
 import test_items_original_effects as effect
 native_header=''
 transform=None
 if os.environ.get('AT1_NATIVE_ITEM_EFFECTS')=='1':
  sys.path.insert(0,str(ROOT/'tools'))
  import instrument_resource_units as hooks
  transform=lambda name,body:hooks.instrument_item_effects(body,name) if name in hooks.ITEM_EFFECT_HOOKS else body
  native_header='#include "at1_item_effects.hpp"\n'
 _,decl,dispatchers,effect_bodies=effect.source_parts(transform)
 dispatchers=re.sub(r'void unit_0089[^\n]+\n','',dispatchers)
 prefix=prefix.replace('int frames=0',decl+'int frames=0')
 prefix=re.sub(r'void unit_0089[^\n]+', 'void unit_0089(Cpu&c,unsigned e,unsigned d){if(e==317){original_327d80(c,0,d);return;}if(e==320){++effects;last_actor=ld32(T+54928);original_327dfc(c,0,d);return;}check(e==276||e==288,"target label boundary");c.pc=c.r[31].w[0];}',prefix)
 prefix=prefix.replace('if(e==135){input_native(c,0,d);return;}', 'if(e==135){input_native(c,0,d);return;}if(e==41){c.pc=c.r[31].w[0];return;}')
 boundaries=(ROOT/'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')[0]
 boundaries=re.sub(r'void unit_0007[^\n]+\n','',boundaries)
 boundaries=re.sub(r'void unit_0011[^\n]+\n','',boundaries)
 prefix+=boundaries+dispatchers
 prefix=prefix.replace('st16(c+112,100+i)','st16(c+112,i)').replace('P+29436,104','P+29436,119').replace('T+54924,104','T+54924,119')
 bodies+=effect_bodies
 f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')[0]
 support='''
namespace ps2 {void dispatch(Cpu&c,unsigned,unsigned d){check(c.pc==0x11efbc,"only original target mover");category_move_native(c,0,d);}}
void setup_cpu(){using namespace ps2::kernel;stopped=false;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=T-0x1000;t.stack_size=0x20000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();g_cpu={};g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=100000;st32(T-16,0x328620);}
void prepare(){fixture();setup_cpu();Cpu c{};c.r[29].w[0]=P;co.items_observe(c,0x2c54a4,ram());c.r[29].w[0]=T;co.items_target_observe(c,0x3285d8,ram());check(co.owner()==dp::Owner::items_target,"target modal ownership");}
void show(bool ok=true){draw();++tick;co.on_frame_submitted(ram(),tick);check(co.on_frame_presented(tick,ok),"target ACK accepted");co.frame_boundary(ram());}
void click(int card){transport.click(tick,((250+190*(card/4))*65536+639)/640,((30+95*(card%4))*65536+447)/448,false);}
void run_target(){g_cpu.r[4].sd[0]=T;g_cpu.r[29].sd[0]=T-48;g_cpu.r[31].sd[0]=0x13cd18;g_cpu.budget=10000;consumer(g_cpu,0,0);}
constexpr unsigned ACTORS=0xd03c70,PARTY=0xd04390,INVENTORY=0xd26fb0;
void game_state(int hp){st16(PARTY+32,8);for(unsigned i=0;i<8;++i){st16(PARTY+i*2,i);std::memset(g_ram+ACTORS+i*228,0,228);st16(ACTORS+i*228+2,hp);st16(ACTORS+i*228+44,1000);}st8(INVENTORY+119*3,5);st32(0x8fb7f8,0x1d00000);st64(0x1d00000+168,1);}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,false,1});
 for(int card=0;card<8;++card){prepare();game_state(50);show();click(card);run_target();for(int i=0;i<8;++i)check(i==card?ld16(ACTORS+i*228+2)>50:ld16(ACTORS+i*228+2)==50,"mouse wrong healing actor");check(ld8(INVENTORY+119*3)==4,"mouse item decrement");run_target();check(ld8(INVENTORY+119*3)==4,"mouse click replay decremented again");}
 prepare();game_state(1000);show();click(4);run_target();check(ld8(INVENTORY+119*3)==5,"mouse full HP spent item");
 prepare();game_state(990);show();click(7);run_target();check(ld16(ACTORS+7*228+2)==1000&&ld8(INVENTORY+119*3)==4,"mouse actual HP clamp");
 prepare();game_state(50);show();click(4);transport.publish_environment({true,false,false,false,1});run_target();check(ld16(ACTORS+4*228+2)==50&&ld8(INVENTORY+119*3)==5,"stale click changed health/inventory");
 std::cout<<"production mouse ACK -> original selector -> original effect/HP/inventory PASS; isolated RAM\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 if transform is not None:
  support=support.replace('original effect/HP/inventory', 'native effect/HP/inventory')
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'desktop.cpp';p.write_text(native_header+'#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f+prefix+bodies+support);exe=d/'desktop'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)
if __name__=='__main__':main()

