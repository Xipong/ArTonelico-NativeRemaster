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
 for(int i=0;i<8;++i){prepare();show();click(i);int before=effects;run_target();check(effects==before+1,"one all-party original effect call");check(ld16(S+1028)==0&&ld16(S+1030)==0,"all-party click moved individual cursor");run_target();check(effects==before+1,"all-party confirm replay");}
 for(int fault=0;fault<10;++fault){prepare();show(fault!=9);click(4);if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(T+54924,999);if(fault==2)tick+=3;if(fault==3)st32(T+1032,2);if(fault==4)st16(T,2);if(fault==5)st8(G+51456,1);if(fault==6)st32(T+436,0x328050);if(fault==7)st16(S+1036,0x2700);if(fault==8)st32(0xadea30,0x4000);auto before=effects;run_target();check(effects==before,"invalid all-party confirm");st32(0xadea30,0);transport.publish_environment({true,true,false,false,1});}
 for(int fault=0;fault<7;++fault){prepare();show();click(4);
  g_cpu.r[4].sd[0]=G;g_cpu.r[16].sd[0]=G;g_cpu.r[17].sd[0]=T;g_cpu.r[29].sd[0]=T-80;g_cpu.r[31].sd[0]=0x328414;st32(T-64,0x13cd18);co.items_target_observe(g_cpu,0x2c20cc,ram());
  if(fault==0)st16(T,0);if(fault==1)st8(G+51456,1);if(fault==2)st32(T+36,0);if(fault==3)tick+=3;if(fault==4)transport.publish_environment({true,false,false,false,1});if(fault==5)st16(G+128,999);if(fault==6)st32(T+54924,999);
  g_cpu.r[4].sd[0]=S;g_cpu.r[29].sd[0]=T-112;g_cpu.r[31].sd[0]=0x2c21ac;st32(T-96,0x328414);input_native(g_cpu,0,0);check(g_cpu.r[2].w[0]!=1,"post-stage all-party stale confirm");transport.publish_environment({true,true,false,false,1});}
 std::cout<<"all-target original selector/stage1 consumer and stale arbitration PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 # Replace only renderer boundaries with the actual transformed frame producers.
 import sys,re
 sys.path.insert(0,str(ROOT/'tools'))
 import instrument_widescreen_units as wide
 src=Path(os.environ['AT1_WIDE_GENERATED'])
 files={n:(src/n).read_bytes() for n in wide.COMPOSITION_UNITS}
 out,_=wide.composition_transform(files,True)
 s5=out['unit_0005.cpp'].decode();s8=out['unit_0008.cpp'].decode();s7=(src/'unit_0007.cpp').read_text();s4=(src/'unit_0004.cpp').read_text()
 frame=s7[s7.index('L_0011FDD0:'):].rsplit('\n}',2)[0]
 for e,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',s8):frame=frame.replace(f'[[clang::musttail]] return unit_0008(c, {e}u, depth);',f'goto {label};')
 frame+='\n'+old.part(s8,0x120000,0x120f24)
 producers={'frame':frame}
 for n,t,a,b in [('caps',s5,0x1147e8,0x114a28),('sprite_wrapper',s5,0x114a28,0x114a90),('fill',s5,0x114ccc,0x114f44),('fill_wrapper',s5,0x1158f0,0x115948),('frame_init',s7,0x11fbf0,0x11fc64),('rotate_x',s4,0x113784,0x1137bc),('rotate_y',s4,0x1137bc,0x1137f4)]:producers[n]=old.part(t,a,b)
 declarations=''.join(f'void {n}(Cpu&,unsigned,unsigned);\n' for n in producers)
 prefix=prefix.replace('void geometry(Cpu&',declarations+'bool omit_seal=false,omit_shadow=false;\nvoid geometry(Cpu&',1)
 prefix=re.sub(r'void unit_0005\(Cpu&c,unsigned e,unsigned d\)\{[^\n]+', '''void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==148){if(ld16(c.r[5].w[0]+12)==14)geometry(c,0,d);else c.pc=c.r[31].w[0];return;}if(e==24){caps(c,0,d);return;}if(e==30){sprite_wrapper(c,0,d);return;}if(e==39){fill(c,0,d);return;}if(e==88){if(omit_shadow){c.pc=c.r[31].w[0];return;}fill_wrapper(c,0,d);return;}if(e==139||e==144){c.pc=c.r[31].w[0];return;}throw std::runtime_error("wide target renderer boundary");}''',prefix)
 prefix=re.sub(r'void unit_0007\(Cpu&c,unsigned e,unsigned d\)\{[^\n]+', '''void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==41){c.pc=c.r[31].w[0];return;}if(e==135){input_native(c,0,d);return;}if(e==185){frame_init(c,0,d);return;}if(e==188){frame(c,0,d);return;}throw std::runtime_error("wide target frame boundary");}''',prefix)
 prefix=prefix.replace('check(e==247,"alpha endpoint");','check(e==175||e==92||e==108||e==247||e==251,"alpha endpoint");')
 prefix+='\nvoid unit_0004(Cpu&c,unsigned e,unsigned d){if(e==248)rotate_x(c,0,d);else if(e==249)rotate_y(c,0,d);else{check(e==290,"residency");c.pc=c.r[31].w[0];}}\nvoid unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("DMA flush");}\nnamespace ps2 {void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");}void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("breakpoint");}}\n'
 prefix=prefix.replace('g_ram+0x418230,48);','g_ram+0x418230,14*48);')
 prefix=prefix.replace('c.r[4].w[0]=0x100;','c.r[4].w[0]=0x1c00000;')
 needle='check(c.pc==0x2c09b8,"original type14 returned");}'
 assert needle in prefix
 prefix=prefix.replace(needle,'''check(c.pc==0x2c09b8,"original type14 returned");if(!omit_seal||i!=3){Cpu seal{};seal.r[29].w[0]=SP;seal.r[17].w[0]=card;co.items_target_observe(seal,0x2c1014,ram());}}''')
 bodies+=''.join(old.wrap(n,body) for n,body in producers.items())
 support=support.split('int main(')[0]
 support=support.replace('void show(bool ok=true){draw();++tick;co.on_frame_submitted(ram(),tick);','void show(bool ok=true,bool aspect=true){st32(0x1c00000,0x1c01000);st32(0x1c00000+48,1);draw();++tick;co.on_frame_submitted(ram(),tick,aspect);')
 support=support.replace('((250+190*(card/4))*65536+639)/640','((80+(250+190*(card/4))*3/4)*65536+639)/640')
 support+='''
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");auto&wide=at1_widescreen::session();std::string error;check(wide.bind_cold_boot(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(b.data()),b.size()),error),"wide boot");transport.publish_environment({true,true,false,true,3});
 prepare();check(wide.begin_frame(tick+1),"cancel wide frame");show();wide.finish_frame(tick);{const auto before=effects;check(transport.click(tick,20000,20000,true).owned,"proved wide cancel surface");run_target();check(g_cpu.r[2].sd[0]==1&&effects==before&&!(ld32(G+51456)&1),"original wide target cancellation");check(!ld32(0xadea30),"wide cancel global pad");}
 for(int fault=0;fault<4;++fault){prepare();omit_seal=fault==0;omit_shadow=fault==1;check(wide.begin_frame(tick+1),"cancel proof fault");show(fault!=2,fault!=3);wide.finish_frame(tick);transport.click(tick,20000,20000,true);auto before=effects;run_target();check(g_cpu.r[2].sd[0]!=1&&effects==before,"unproven wide cancel");omit_seal=omit_shadow=false;}
 for(int card=0;card<8;++card){prepare();check(wide.begin_frame(tick+1),"wide frame");show();wide.finish_frame(tick);click(card);auto before=effects;run_target();check(effects==before+1&&ld16(S+1028)==0&&ld16(S+1030)==0,"actual wide all-party consumer");}
 prepare();check(wide.begin_frame(tick+1),"queued first frame");show();wide.finish_frame(tick);click(6);check(wide.begin_frame(tick+1),"queued second frame");show();wide.finish_frame(tick);{auto before=effects;run_target();check(effects==before+1&&ld16(S+1028)==0&&ld16(S+1030)==0,"identical source ACK erased queued target");}
 for(int fault=0;fault<6;++fault){prepare();omit_seal=fault==0;omit_shadow=fault==1;check(wide.begin_frame(tick+1),"fault frame");if(fault==5)wide.finish_frame(tick+1);show(fault!=2,fault!=3);wide.finish_frame(tick);if(fault==4)transport.publish_environment({true,true,false,true,4});click(4);auto before=effects;run_target();check(effects==before,"unproven wide target activated");omit_seal=omit_shadow=false;transport.publish_environment({true,true,false,true,3});}
 std::cout<<"wide target actual transformed frame/finish/ACK/original selector/consumer PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'desktop.cpp';p.write_text('#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f+prefix+bodies+support);exe=d/'desktop'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)
if __name__=='__main__':main()

