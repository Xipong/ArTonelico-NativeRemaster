"""Actual nested confirmation draw/input/consumer with production coordinator."""
from pathlib import Path
import os,shlex,tempfile,subprocess
import test_items_confirmation as source
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def main():
 prefix,endpoints,bodies=source.source_parts();prefix=prefix[prefix.index('using namespace ps2;'):]
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);s=(raw/'unit_006F.cpp').read_text();u=(raw/'unit_0071.cpp').read_text()
 bodies+=old.wrap('category_move_native',old.part((raw/'unit_0007.cpp').read_text(),0x11efbc,0x11f238))
 bodies+=old.wrap('confirm_input',old.part(s,0x2bec40,0x2bec78).replace('L_002BEC40:\n','L_002BEC40:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec40,ram());\n'))
 bodies+=old.wrap('confirm_update',old.part(u,0x2c5204,0x2c5290))
 bodies=bodies.replace('check(confirm.row(ram(),c.r[29].w[0],c.r[21].w[0]),"actual confirm packet chain");','ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());')
 bodies=bodies.replace('check(confirm.finish(ram(),c.r[29].w[0],c.r[16].w[0],shown),"confirm finish");','ps2::at1_desktop_pointer::session().items_observe(c,0x2bee10,ram());')
 bodies=bodies.replace('L_002BEC78:\n','L_002BEC78:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec78,ram());\n')
 bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
 cancel_read='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert bodies.count(cancel_read)==1
 bodies=bodies.replace(cancel_read,cancel_read.replace('ld32((c.r[15].w[0] - 5584u))','ps2::at1_desktop_pointer::session().selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 endpoints='void input_native(Cpu&,unsigned,unsigned);\n'+endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==135){input_native(c,0,d);return;}')
 endpoints=endpoints.replace('void unit_000F(Cpu&c,unsigned e,unsigned d){','void unit_000F(Cpu&c,unsigned e,unsigned d){if(e==289||e==245){set32(c.r[2],0);c.pc=c.r[31].w[0];return;}')
 endpoints+='\nunsigned effects=0,effect_item=0;void unit_0086(Cpu&c,unsigned e,unsigned){check(e==305,"confirmation effect endpoint");++effects;effect_item=c.r[4].w[0];check(c.r[5].sd[0]==-1,"original consume quantity");c.pc=c.r[31].w[0];}\n'
 endpoints+='\nvoid confirm_input(Cpu&,unsigned,unsigned);void unit_006F(Cpu&c,unsigned e,unsigned d){check(e==274,"confirmation input endpoint");confirm_input(c,0,d);}\n'
 f=(ROOT/'tests/items_confirmation_kernel_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE');support=f[1].split('int main(')[0]
 end='''
void prepare(int selected){
 setup_confirmation(selected);const auto W=R+28224;
 st16(R,0);st16(R+2,0);st32(R+1032,1);Cpu c=g_cpu;c.r[29].w[0]=R;co.items_observe(c,0x2c54a4,ram());
 st16(R,1);st16(R+2,1);st32(R+1032,2);
 st32(W+4,225);st32(W+8,200);st32(W+16,1);st32(W+20,0);st32(W+24,R+29304);
 co.frame_boundary(ram());check(co.owner()==dp::Owner::items_confirmation,"nested confirmation owns input");
}
void show(){Cpu c{};c.budget=100000;c.r[4].w[0]=0x100;c.r[5].w[0]=R+28224;c.r[29].w[0]=SP;c.r[31].w[0]=0x2c49a0;confirm_draw(c,0,0);++tick;co.on_frame_submitted(ram(),tick);check(co.on_frame_presented(tick,true),"confirm ACK");co.frame_boundary(ram());}
void click(int target){transport.click(tick,(230*65536+639)/640,((205+25*target)*65536+447)/448,false);}
void run_update(){g_cpu.r[4].sd[0]=R;g_cpu.r[29].sd[0]=R-144;g_cpu.r[31].sd[0]=0x13cd18;g_cpu.budget=10000;confirm_update(g_cpu,0,0);}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,false,1});
 for(int fault=0;fault<5;++fault){prepare(0);show();transport.click(tick,20000,20000,true);
  if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(R+29436,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,false,2});if(fault==4)st16(R+29288,ld16(R+29288)&~0x400u);
  auto before=effects;run_update();check(g_cpu.r[2].sd[0]!=1&&effects==before,"stale Items confirmation cancel");transport.publish_environment({true,true,false,false,1});}
 for(int fault=0;fault<4;++fault){prepare(0);show();transport.click(tick,20000,20000,true);co.items_observe(g_cpu,0x2bec40,ram());
  if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(R+29436,999);if(fault==2)tick+=3;if(fault==3)transport.publish_environment({true,true,false,false,2});
  auto before=effects;run_update();check(g_cpu.r[2].sd[0]!=1&&effects==before,"post-staged Items confirmation cancel");transport.publish_environment({true,true,false,false,1});}
 prepare(0);show();transport.click(tick,20000,20000,true);co.items_observe(g_cpu,0x2bec40,ram());st8(R+28252,1);st32(0xadea30,0x2000);{auto before=effects;run_update();check(effects==before,"disabled native confirm effect");st32(0xadea30,0);st8(R+28252,3);run_update();check(g_cpu.r[2].sd[0]==-1&&effects==before,"native confirm left stale Items cancel");}
 for(int selected=0;selected<2;++selected){prepare(selected);show();const auto before=effects;check(transport.click(tick,20000,20000,true).owned,"confirmation right-click surface");run_update();check(g_cpu.r[2].sd[0]==1&&effects==before,"original confirmation cancel no effect");check(ld16(R+29282)==selected&&!ld32(0xadea30),"cancel moved focus/global pad");}
 for(unsigned pad_address:{0xadea30u,0xadea28u}){ prepare(0);show();click(0);{const auto before=effects;
  st32(pad_address,0x1000);run_update();check(effects==before,"native input lost to Items confirmation click");
  st32(pad_address,0);run_update();check(effects==before,"Items confirmation click replayed after native input");}}

 for(int selected=0;selected<2;++selected)for(int target=0;target<2;++target){prepare(selected);show();click(target);auto before=effects;run_update();check(effects==before+unsigned(target==0),"original confirmation consumer effect count");check(g_cpu.r[2].sd[0]==target,"original yes/no return");if(target==0)check(effect_item==104,"native consumer item ID");check(ld32(0xadea30)==0,"global confirm manufactured");}
 for(int fault=0;fault<5;++fault){prepare(0);show();click(0);if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(R+29436,999);if(fault==2)tick+=3;if(fault==3)st32(R+1032,3);if(fault==4)st32(R+29300,0);auto before=effects;run_update();check(effects==before,"stale confirmation invoked effect");transport.publish_environment({true,true,false,false,1});}
 for(int fault=0;fault<6;++fault){prepare(0);show();click(1);co.items_observe(g_cpu,0x2bec40,ram());check(ld16(R+29282)==1,"pending confirmation original focus");
  if(fault==0)transport.publish_environment({true,false,false,false,1});if(fault==1)st32(R+29436,999);if(fault==2)tick+=3;if(fault==3)st32(R+1032,3);if(fault==4)transport.publish_environment({true,true,false,false,2});if(fault==5)st16(R+29282,0);
  g_cpu.r[4].w[0]=R+28252;g_cpu.r[29].w[0]=R-208;g_cpu.r[31].w[0]=0x2bec6c;st32(R-192,0x2c5224);st32(R-160,0x13cd18);
  check(co.selector_pressed(g_cpu,std::span<std::uint8_t>(g_ram,kRamSize),0)==0,"stale post-focus confirmation pulse");transport.publish_environment({true,true,false,false,1});}
 std::cout<<"Items confirmation original draw/ACK/selector/consumer PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'confirmation.cpp';p.write_text('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+endpoints+bodies+support+end);exe=d/'confirm'
  modules=('at1_pointer','at1_pointer_runtime','at1_crafting_pointer','at1_dialogue_pointer','at1_recipe_pointer','at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer','at1_battle_pointer','at1_input_prompts','at1_desktop_pointer','at1_system_menu','at1_widescreen')
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'upstream/runtime/host'),'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in modules],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)
if __name__=='__main__':main()


