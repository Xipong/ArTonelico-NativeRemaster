"""Actual target draw -> presented ACK -> checked mover -> original selector/actor consumer."""
import os,shlex,subprocess,tempfile
from pathlib import Path
import test_items_target as source
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 prefix,bodies,_=source.source_parts();prefix=prefix[prefix.index('using namespace ps2;'):]
 prefix=prefix.replace('constexpr unsigned P=', 'namespace dp=ps2::at1_desktop_pointer;auto&co=dp::session();auto&transport=desktop_input::pointer_bridge();\nconstexpr unsigned P=')
 prefix=prefix.replace('void unit_0070(Cpu&c,unsigned e,unsigned){','void grid_input(Cpu&,unsigned,unsigned);void unit_0070(Cpu&c,unsigned e,unsigned d){if(e==207){grid_input(c,0,d);return;}if(e==165){c.pc=c.r[31].w[0];return;}')
 prefix=prefix.replace('void unit_0007(Cpu&c,unsigned e,unsigned){','void input_native(Cpu&,unsigned,unsigned);void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==135){input_native(c,0,d);return;}')
 # Stage-1 has an all-party consumer and must never run the actor focus setter.
 prefix='void all_reset(ps2::Cpu&,unsigned,unsigned);void all_highlight(ps2::Cpu&,unsigned,unsigned);void all_enable(ps2::Cpu&,unsigned,unsigned);\n'+prefix
 prefix=prefix.replace('if(e==207){grid_input(c,0,d);return;}', 'if(e==207){grid_input(c,0,d);return;}if(e==217){all_reset(c,0,d);return;}if(e==222){all_highlight(c,0,d);return;}if(e==225){all_enable(c,0,d);return;}if(e==172||e==178){c.pc=c.r[31].w[0];return;}')
 prefix=prefix.replace('e==276||e==288', 'e==276||e==288||e==289||e==287')
 prefix=prefix.replace('if(e==135){input_native(c,0,d);return;}', 'if(e==135){input_native(c,0,d);return;}if(e==41){c.pc=c.r[31].w[0];return;}')
 prefix+='\nvoid unit_008A(Cpu&c,unsigned e,unsigned){check(e==17,"original all-party effect endpoint");++effects;c.r[2].sd[0]=1;c.pc=c.r[31].w[0];}\n'
 # Exact stage-1 consumer replaces only the stage-0 source slice.
 old_consumer=old.wrap('consumer',old.part((Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_008A.cpp').read_text(),0x328050,0x32818c))
 new_consumer=old.wrap('consumer',old.part((Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_008A.cpp').read_text(),0x3283f4,0x3284e0))
 assert old_consumer in bodies;bodies=bodies.replace(old_consumer,new_consumer)
 prefix+='\nvoid unit_0008(Cpu&c,unsigned e,unsigned){check(e==229,"cursor visibility endpoint");c.pc=c.r[31].w[0];}\nvoid unit_0011(Cpu&c,unsigned e,unsigned){check(e==309,"selector sound endpoint");c.pc=c.r[31].w[0];}\n'
 prefix=prefix.replace(' check(bridge.begin(ram(),12,{0,0,640,448,5},G,0x327d34),"target begin");',' Cpu begin{};begin.r[5].w[0]=G;begin.r[31].w[0]=0x327d34;co.items_target_observe(begin,0x2c22a4,ram());')
 prefix=prefix.replace('st32(SP+16,0x327d34);check(bridge.finish(ram(),SP,G,shown),"target finish");','st32(SP+16,0x327d34);Cpu finish{};finish.r[29].w[0]=SP;finish.r[16].w[0]=G;co.items_target_observe(finish,0x2c22d4,ram());')
 bodies=bodies.replace('check(bridge.row(ram(),c.r[29].w[0],c.r[21].w[0]),"completed target frame capture");','co.items_target_observe(c,0x11715c,ram());')
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);s=(raw/'unit_0007.cpp').read_text();g=(raw/'unit_0070.cpp').read_text()
 selector=old.part(s,0x11e830,0x11efbc).replace('    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));','    set32(c.r[15],co.selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32((c.r[15].w[0] - 5584u))));',1)
 cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert selector.count(cancel_read)==1
 selector=selector.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','co.selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 prefix='void target_hide(ps2::Cpu&,unsigned,unsigned);\n'+prefix
 prefix=prefix.replace('void unit_0070(Cpu&c,unsigned e,unsigned d){','void unit_0070(Cpu&c,unsigned e,unsigned d){if(e==229){target_hide(c,0,d);return;}if(e==178){c.pc=c.r[31].w[0];return;}')
 bodies+=old.wrap('target_hide',old.part(g,0x2c2498,0x2c24d8))
 bodies+=old.wrap('input_native',selector)+old.wrap('category_move_native',old.part(s,0x11efbc,0x11f238))
 bodies+=old.wrap('stage_init',old.part((raw/'unit_008A.cpp').read_text(),0x328370,0x3283f4))
 bodies+=old.wrap('all_reset',old.part(g,0x2c22e8,0x2c23b0))+old.wrap('all_highlight',old.part(g,0x2c23b0,0x2c241c))+old.wrap('all_enable',old.part(g,0x2c2420,0x2c245c))
 bodies+=old.wrap('grid_input',old.part(g,0x2c20cc,0x2c22a4).replace('L_002C20CC:\n','L_002C20CC:\nco.items_target_observe(c,0x2c20cc,ram());\n'))
 f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')[0]
 support=''' 
namespace ps2 {void dispatch(Cpu&,unsigned,unsigned){throw std::runtime_error("all-party click must never call focus mover");}}
void setup_cpu(){using namespace ps2::kernel;stopped=false;g_text_call=g_recipe_call=g_battle_call=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();Thread t;t.id=1;t.status=kRun;t.stack=T-0x1000;t.stack_size=0x20000;g_threads[1]=t;g_current=1;g_ee_thread=std::this_thread::get_id();g_cpu={};g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.cop0[12]=0x70010c01;g_cpu.budget=100000;st32(T-16,0x328620);}
void prepare(){fixture();setup_cpu();st16(T,1);st32(T+36,0x328370);st32(T+436,0x3283f4);Cpu init{};init.budget=100000;init.r[4].w[0]=T;init.r[29].w[0]=T-48;init.r[31].w[0]=0x13cd18;stage_init(init,0,0);check(init.pc==0x13cd18&&(ld8(G+51456)&3)==3&&(ld16(S+1036)&0x3800)==0,"original all-target init flags");Cpu c{};c.r[29].w[0]=P;co.items_observe(c,0x2c54a4,ram());c.r[29].w[0]=T;co.items_target_observe(c,0x3285d8,ram());check(co.owner()==dp::Owner::items_target,"all-target ownership");}
void show(bool ok=true){draw();++tick;co.on_frame_submitted(ram(),tick);check(co.on_frame_presented(tick,ok),"target ACK accepted");co.frame_boundary(ram());}
void click(int card){transport.click(tick,((250+190*(card/4))*65536+639)/640,((30+95*(card%4))*65536+447)/448,false);}
void run_target(){g_cpu.r[4].sd[0]=T;g_cpu.r[29].sd[0]=T-48;g_cpu.r[31].sd[0]=0x13cd18;consumer(g_cpu,0,0);}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,false,1});
 for(int fault=0;fault<5;++fault){prepare();show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,false,2});if(fault==4)st16(S+1036,ld16(S+1036)&~0x400u);
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"stale modal target cancel");transport.publish_environment({true,true,false,false,1});}
 for(int fault=0;fault<4;++fault){prepare();show();transport.click(tick,20000,20000,true);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328414;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,false,2});
  auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"post-staged modal target cancel");transport.publish_environment({true,true,false,false,1});}
 prepare();show();{const auto before=effects;const auto x=ld16(S+1028),y=ld16(S+1030);check(transport.click(tick,20000,20000,true).owned,"target right-click surface");run_target();check(g_cpu.r[2].sd[0]==1&&effects==before,"original target cancel return/no effect");check(!(ld32(G+51456)&1),"original target disable");check(ld16(S+1028)==x&&ld16(S+1030)==y&&!ld32(0xadea30),"cancel moved focus/global pad");}
 for(int i=0;i<8;++i){prepare();show();click(i);int before=effects;run_target();check(effects==before+1,"one all-party original effect call");check(ld16(S+1028)==0&&ld16(S+1030)==0,"all-party click moved individual cursor");run_target();check(effects==before+1,"all-party confirm replay");}
 for(int fault=0;fault<12;++fault){prepare();show(fault!=9);click(4);if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)st32(T+1032,2);if(fault==4)st16(T,2);if(fault==5)st8(G+51456,1);if(fault==6)st32(T+436,0x328050);if(fault==7)st16(S+1036,0x2700);if(fault==8)st32(0xadea30,0x4000);if(fault==10)st8(G+16+4*5360+40,127);if(fault==11)st16(S+1038,0x40);auto before=effects;run_target();check(effects==before,"invalid all-party confirm");st32(0xadea30,0);transport.publish_environment({true,true,false,false,1});}
 for(int fault=0;fault<8;++fault){prepare();show();click(4);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328414;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)st16(T,0);if(fault==1)st8(G+51456,1);if(fault==2)st32(T+36,0);if(fault==3)tick+=3;if(fault==4)transport.publish_environment({true,false,false,false,1});if(fault==5)st16(G+128,999);if(fault==6)st32(T+54924,999);
  g_cpu.r[4].sd[0]=S;g_cpu.r[29].sd[0]=T-112;g_cpu.r[31].sd[0]=0x2c21ac;st32(T-96,fault==7?0x328070:0x328414);input_native(g_cpu,0,0);check(g_cpu.r[2].w[0]!=1,"post-stage all-party stale confirm");transport.publish_environment({true,true,false,false,1});}
 std::cout<<"all-target original selector/stage1 consumer and stale arbitration PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'desktop.cpp';p.write_text('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f+prefix+bodies+support);exe=d/'desktop'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)
if __name__=='__main__':main()

