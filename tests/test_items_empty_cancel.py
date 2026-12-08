"""Category actual packet chain plus production coordinator and native selector."""
from pathlib import Path
from items_kernel_sources import ITEMS_KERNEL_INCLUDES, WIDE_LIST_KERNEL_SOURCES, controlled_geometry, wide_list_producers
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
 fixture=(ROOT/'tests/items_category_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE')
 support=fixture[1].split('int main(')[0]
 support=support.replace('void render_items(){','void render_items(){if(packet_mode){st32(0x100,0x1c01000);st32(0x130,1);std::memset(g_ram+0x1c01000,0,1024);}')
 end='''
void prepare(int selected,bool empty){
 category_setup(selected);const auto C=R+1524,V=C+1048;
 st32(V,0x421260);st16(V+8,59);st16(V+10,50);st8(V+17,1);st8(V+28,1);st8(V+44,128);st16(V+72,59);st16(V+76,50);st32(V+96,0);st32(C+1148,1);
 if(empty){st16(L+21550,0);st32(G+24,0);Cpu init{};init.budget=100000;init.r[4].w[0]=G;init.r[29].w[0]=SP;init.r[31].w[0]=0x142e04;empty_show(init,0,0);check(init.pc==0x142e04&&ld16(G+1082)==0&&ld16(G+1090)==0,"original empty selector init");st16(G+2172,0);st8(G+2214,0);st8(G+2212,128);}
 Cpu c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54a4,ram());check(co.owner()==dp::Owner::items,"category owner even for empty list");
}
void show(bool rows=false,bool success=true,bool aspect=true){
 if(packet_mode){st32(0x100,0x1c01000);st32(0x130,1);std::memset(g_ram+0x1c01000,0,1024);}
 Cpu c{};c.budget=100000;c.r[4].w[0]=0x100;c.r[5].w[0]=R+1524;c.r[29].w[0]=SP;c.r[31].w[0]=0x2c4970;category_draw(c,0,0);
 if(rows)render_items();
 ++tick;co.on_frame_submitted(ram(),tick,aspect);check(co.on_frame_presented(tick,success),"category render ACK");co.frame_boundary(ram());
}
void choose(int target,unsigned event_delay=0){
 const int x=59+(target<4?42*target:168+13*(target-4))+2;
 transport.click(tick,(x*65536+639)/640,(60*65536+447)/448,false);tick+=event_delay;
 setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=ld16(R+2556);co.items_observe(g_cpu,0x2c4ad0,ram());
}
void choose_wide(int target){
 const double x=80+0.75*(59+(target<4?42*target:168+13*(target-4))+2);
 transport.click(tick,int(x*65536/640+0.999),int(60.0*65536/448+0.999),false);
 setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=ld16(R+2556);co.items_observe(g_cpu,0x2c4ad0,ram());
}
unsigned consume_empty(){g_cpu={};g_cpu.budget=100000;g_cpu.r[4].w[0]=R;g_cpu.r[29].w[0]=R-48;g_cpu.r[31].w[0]=0x13ccf8;items_tick(g_cpu,0,0);check(g_cpu.pc==0x13ccf8,"original Items tick");return ld32(R+29428);}
void queue_empty(unsigned event_delay=0){transport.click(tick,20000,20000,true);tick+=event_delay;setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=ld16(R+2556);co.items_observe(g_cpu,0x2c4ad0,ram());run_mapping();}
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF size");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,1});
 for(int cat=0;cat<8;++cat){prepare(cat,true);show();auto before=dispatch_count;queue_empty();check(before==dispatch_count,"4:3 empty cancel setter");check(consume_empty()==2&&!ld32(0xadea30),"4:3 empty original cancel");}
 // 31BE34 writes a single non-usable display row for an empty category.
 const auto placeholder=[]{
  prepare(0,false);st16(L+21550,1);st32(G+24,1);st16(G+1082,1);st16(G+1090,1);
  st16(L+20416,0xffff);st16(L+21552,0);st8(SEL,1);st32(R+29436,0xffffffff);
 };
 placeholder();show(true);auto before_placeholder=dispatch_count;click_items(40,123);run_mapping();check(dispatch_count==before_placeholder,"placeholder selected by pointer");
 queue_empty();check(consume_empty()==2,"empty placeholder cancel");
 placeholder();show(true);choose(1);check(ld16(R+2556)==1,"empty placeholder lost category navigation");
 for(bool empty:{false,true})for(int target=1;target<8;++target){prepare(0,empty);show();const auto count=dispatch_count;choose(target);
  check(dispatch_count==count+1&&ld16(R+2556)==target&&g_cpu.r[2].sd[0]==target,"ACK tab->original selector->getter continuation");
  check(ld32(R+29432)==0&&ld32(R+29436)==104,"host rewrote native category rebuild/ItemID");
  check(co.selector_pressed(g_cpu,std::span<std::uint8_t>(g_ram,kRamSize),0)==0,"tab click confirmed item");
 }
 for(int fault=0;fault<6;++fault){prepare(0,false);show();
  if(fault==0)transport.publish_environment({true,false,false,1});if(fault==1)transport.publish_environment({true,true,false,2});
  if(fault==2)st16(R,1);if(fault==3)st32(R+1032,2);if(fault==4)st32(0xadea30,1);
  const auto count=dispatch_count;choose(2,fault==5?3:0);check(dispatch_count==count,"stale category click dispatched");st32(0xadea30,0);transport.publish_environment({true,true,false,1});
 }
 prepare(0,false);show(true);click_items();
 setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=0;co.items_observe(g_cpu,0x2c4ad0,ram());
 auto count=dispatch_count;run_mapping();check(dispatch_count==count+1&&ld32(R+29436)==10,"category seam lost deferred row click");check(run_input()==1,"deferred row did not confirm original selector");
 prepare(0,false);show(true);click_items();
 setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=0;co.items_observe(g_cpu,0x2c4ad0,ram());
 count=dispatch_count;tick+=3;run_mapping();check(dispatch_count==count,"deferred row renewed expired event");
 prepare(0,false);show(true);transport.wheel(tick,(40*65536+639)/640,(147*65536+447)/448,-1);
 setup_cpu();g_cpu.r[4].sd[0]=R+1524;g_cpu.r[2].sd[0]=0;co.items_observe(g_cpu,0x2c4ad0,ram());
 count=dispatch_count;run_mapping();check(dispatch_count==count+1&&ld16(G+1088)==1,"category seam lost deferred wheel");
 // Two equal category captures in wide mode must not rotate the shared
 // list surface token or drop the click queued after the first presented ACK.
 std::string wide_error;auto &wide=at1_widescreen::session();
 check(wide.bind_cold_boot(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(b.data()),b.size()),wide_error),wide_error.c_str());
 transport.publish_environment({true,true,true,3});prepare(0,false);packet_mode=true;
 check(wide.begin_frame(tick+1),"wide category first frame");show(true);wide.finish_frame(tick);
 auto prior=dispatch_count;choose(1);check(dispatch_count==prior,"4:3 category hit admitted in wide mode");
 click_items(110,147);
 check(wide.begin_frame(tick+1),"wide category second frame");show(true);wide.finish_frame(tick);
 run_mapping();check(dispatch_count==prior+1&&ld32(R+29436)==10,"repeated raw tabs capture lost proven wide row click");
 check(run_input()==1,"wide row original confirm after category capture");
 placeholder();check(wide.begin_frame(tick+1),"wide placeholder");show(true);wide.finish_frame(tick);
 choose_wide(1);check(ld16(R+2556)==1,"wide placeholder lost category navigation");
 for(bool empty:{false,true})for(int target=1;target<8;++target){
  prepare(0,empty);check(wide.begin_frame(tick+1),"wide category frame");show();wide.finish_frame(tick);
  const auto before=dispatch_count;choose_wide(target);
  check(dispatch_count==before+1&&ld16(R+2556)==target&&g_cpu.r[2].sd[0]==target,"wide packet-proven category original setter");
  check(ld32(R+29432)==0&&ld32(R+29436)==104,"wide tab manufactured native rebuild");
 }
 for(int fault=0;fault<5;++fault){
  prepare(0,true);packet_mode=fault!=0;omit_record=fault==4?0x421260+8*48:0;
  check(wide.begin_frame(tick+1),"wide fault frame");show(false,fault!=1,fault!=2);wide.finish_frame(tick);
  if(fault==3)transport.publish_environment({true,true,true,4});
  const auto before=dispatch_count;choose_wide(2);check(dispatch_count==before,"unproven category pointer dispatched");
  packet_mode=true;omit_record=0;transport.publish_environment({true,true,true,3});
 }
 for(int cat=0;cat<8;++cat){prepare(cat,true);packet_mode=true;check(wide.begin_frame(tick+1),"empty wide frame");show();wide.finish_frame(tick);auto before=dispatch_count;queue_empty();check(before==dispatch_count,"empty cancel setter");check(consume_empty()==2,"empty original cancel");g_cpu.r[17].w[0]=R;g_cpu.r[29].w[0]=R-96;st32(R-64,0x13cd18);exit_branch(g_cpu,0,0);check(g_cpu.r[2].w[0]==1&&!ld32(0xadea30),"empty exit/global pad");}
 for(bool post:{false,true})for(int fault=0;fault<13;++fault){prepare(0,true);packet_mode=fault!=0;check(wide.begin_frame(tick+1),"empty negative frame");show(false,fault!=1,fault!=2);wide.finish_frame(tick);if(post)queue_empty();
 if(fault==3)transport.publish_environment({true,false,true,3});if(fault==4)transport.publish_environment({true,true,true,4});if(fault==5&&post)tick+=3;if(fault==6)st32(G+24,1);if(fault==7)st16(G+1094,ld16(G+1094)&~0x400);if(fault==8){st16(R+2556,1);st32(R+29432,1);}if(fault==9)st8(SEL,1);if(fault==10)st16(R+1524+1048+8,60);if(fault==11)st16(R,1);if(fault==12){auto c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54bc,ram());}
 if(!post)queue_empty(fault==5?3:0);check(consume_empty()!=2,"stale empty cancellation");transport.publish_environment({true,true,true,3});}
 prepare(0,true);packet_mode=true;check(wide.begin_frame(tick+1),"empty native priority frame");show();wide.finish_frame(tick);queue_empty();st32(0xadea30,0x2000);check(consume_empty()==3,"empty original disabled confirm");st32(0xadea30,0);check(consume_empty()!=2,"empty cancellation replayed native input");
 std::cout<<"Empty Items original init/category ACK/cancel/exit and stale guards PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'category-desktop.cpp';exe=d/'tabs'
  p.write_text(controlled_geometry('#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+fixture[0]+prefix+endpoints+bodies+support+end, wide_geometry='true'))

  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections',*(['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []),'-pthread',*ITEMS_KERNEL_INCLUDES,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*WIDE_LIST_KERNEL_SOURCES,'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)

def test_items_empty_cancel(raw_aot, wide_stage):
    main()


if __name__=='__main__':main()


