"""Source draw/ACK -> original list selector, active-state update and Items exit branch."""
from pathlib import Path
from items_kernel_sources import ITEMS_KERNEL_INCLUDES, ITEMS_KERNEL_SOURCES, controlled_geometry
import os, shlex, subprocess, tempfile, hashlib
import test_native_items_pointer as src
ROOT=Path(__file__).resolve().parents[1]
def main():
 case=src.Items('test_original_list_consumers');case.source_only=True;bodies=case.test_original_list_consumers()
 prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text();prefix=prefix[prefix.index('using namespace ps2;'):prefix.index('int main(')]
 common='ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
 bodies=bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");',common+'row_rendered,ram());')
 bodies=bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");',common+'list_rendered,ram());')
 bodies=bodies.replace('L_00142338:\n','L_00142338:\n'+common+'list_begin,ram());\n',1)
 bodies=bodies.replace('L_002C4CA8:\n','L_002C4CA8:\nps2::at1_desktop_pointer::session().items_observe(c,0x2c4ca8,ram());\n',1)
 co='ps2::at1_desktop_pointer::session()'
 bodies=bodies.replace('set32(c.r[15],fixture_operand);',f'set32(c.r[15],{co}.selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
 cancel='    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
 assert bodies.count(cancel)==1
 bodies=bodies.replace(cancel,cancel.replace('ld32((c.r[15].w[0] - 5584u))',f'{co}.selector_cancel_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'))
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']); u10=(raw/'unit_0010.cpp').read_text();u71=(raw/'unit_0071.cpp').read_text();u86=(raw/'unit_0086.cpp').read_text()
 assert hashlib.sha256(u86.encode()).hexdigest()=='025e5298d85a08606cf6e3f0328bbfc9ef2f48b95f00904ab1bab966055b3006', 'original unit0086 source drift'
 u7=(raw/'unit_0007.cpp').read_text()
 for name,text,a,b in [('empty_show',u10,0x1427a8,0x142870),('selector_dimensions',u7,0x11f3fc,0x11f420),('selector_fill',u7,0x11f420,0x11f540),('selector_clear',u7,0x11f3d0,0x11f3fc),('scroll_setup',u10,0x142c4c,0x142ca8),('scroll_init',u10,0x142058,0x1420e0),('scroll_position',u10,0x1420e0,0x1420e8),('list_input',u10,0x142294,0x142338),('list_enable',u10,0x14302c,0x14305c),('items_list_input',u86,0x31add8,0x31adf4),('items_tick',u71,0x2c48ec,0x2c492c)]:bodies+=src.wrap(name,src.part(text,a,b))
 # The exact stage result branch; item-use branches fail loudly, not mocked success.
 branch=src.part(u71,0x2c4efc,0x2c4f38)+src.part(u71,0x2c5130,0x2c514c)
 bodies+=src.wrap('exit_branch',branch)
 endpoints=(ROOT/'tests/items_source_endpoints.hpp').read_text()
 decl='void empty_show(Cpu&,unsigned,unsigned);void selector_dimensions(Cpu&,unsigned,unsigned);void selector_fill(Cpu&,unsigned,unsigned);void selector_clear(Cpu&,unsigned,unsigned);void scroll_setup(Cpu&,unsigned,unsigned);void scroll_init(Cpu&,unsigned,unsigned);void scroll_position(Cpu&,unsigned,unsigned);void input_native(Cpu&,unsigned,unsigned);void list_input(Cpu&,unsigned,unsigned);void list_enable(Cpu&,unsigned,unsigned);void items_list_input(Cpu&,unsigned,unsigned);\n'
 endpoints=decl+endpoints
 endpoints=endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==135){input_native(c,0,d);return;}if(e==160){selector_dimensions(c,0,d);return;}if(e==162){selector_fill(c,0,d);return;}if(e==158){selector_clear(c,0,d);return;}if(e==77){c.pc=c.r[31].w[0];return;}')
 endpoints=endpoints.replace('void unit_0010(Cpu &c,unsigned e,unsigned) {','void unit_0010(Cpu &c,unsigned e,unsigned d) {if(e==221){list_input(c,0,d);return;}if(e==289){list_enable(c,0,d);return;}if(e==268){scroll_setup(c,0,d);return;}if(e==206){scroll_init(c,0,d);return;}if(e==209){scroll_position(c,0,d);return;}')
 endpoints=endpoints.replace('if(e!=73&&e!=76)', 'if(e==114){c.pc=c.r[31].w[0];return;}if(e!=73&&e!=76)')
 endpoints+='namespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected breakpoint");}}\n'
 endpoints+='\nvoid unit_0086(Cpu&c,unsigned e,unsigned d){check(e==319,"list input wrapper");items_list_input(c,0,d);}\nvoid unit_0071(Cpu&c,unsigned e,unsigned){check(e==54||e==236,"category/preview animation boundary");c.pc=c.r[31].w[0];}\n'
 f=(ROOT/'tests/items_desktop_fixture.cpp').read_text().split('// ORIGINAL FIXTURE HERE');support=f[1].split('int main(')[0]
 support+='''
unsigned consume(){g_cpu={};g_cpu.budget=100000;g_cpu.r[4].w[0]=R;g_cpu.r[29].w[0]=R-48;g_cpu.r[31].w[0]=0x13ccf8;items_tick(g_cpu,0,0);check(g_cpu.pc==0x13ccf8,"tick return");return ld32(R+29428);}
void request(){auto p=transport.click(tick,20000,20000,true);check(p.buttons==0,"cancel global buttons");run_mapping();}
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 check(co.bind_cold_boot(rp::retail_sha256),"boot");transport.publish_environment({true,true,false,1});
 for(int mode:{3,4})for(int scroll:{0,4}){birth_items(mode,scroll);present_items();auto before=dispatch_count;const auto selected=ld16(G+1088);request();check(before==dispatch_count&&selected==ld16(G+1088),"cancel moved focus");check(consume()==2&&!(ld16(G+1094)&0x100),"original cancel and widget deactivation");
 g_cpu.r[17].w[0]=R;g_cpu.r[29].w[0]=R-96;st32(R-64,0x13cd18);exit_branch(g_cpu,0,0);check(g_cpu.r[2].w[0]==1&&g_cpu.pc==0x13cd18,"original Items phase exit");check(!ld32(0xadea30),"global pad mutation");}
 for(int fault=0;fault<9;++fault){birth_items();present_items(fault!=0);request();if(fault==1)transport.publish_environment({true,false,false,1});if(fault==2)transport.publish_environment({true,true,false,2});if(fault==3)tick+=3;if(fault==4)st16(R,1);if(fault==5)st32(R+1032,2);if(fault==6)st32(R+29432,1);if(fault==7)st16(G+1094,ld16(G+1094)&~0x400);if(fault==8)st16(G+1088,1);check(consume()!=2,"stale cancellation escaped");transport.publish_environment({true,true,false,1});}
 // Native disabled confirm must retire cancellation before native early return.
 birth_items();st8(SEL,1);st16(L+21552,0);present_items();request();st32(0xadea30,0x2000);check(consume()==3,"native disabled confirm");st32(0xadea30,0);check(consume()!=2,"native arbitration replayed cancel");
 for(int mode:{3,4}){fixture(mode,1,0);setup_cpu();st16(L+21550,0);st32(G+24,0);Cpu init{};init.budget=100000;init.r[4].w[0]=G;init.r[29].w[0]=SP;init.r[31].w[0]=0x142e04;empty_show(init,0,0);check(init.pc==0x142e04,"empty original show return");
 check(ld16(G+1082)==0&&ld16(G+1084)==1&&ld16(G+1090)==0&&(ld16(G+1094)&0x700)==0x700,"empty original selector shape/permissions");for(int i=0;i<1024;++i)check(ld8(SEL+i)==0,"empty item flags initialized");
 st32(0xadea30,0x4000);check(consume()==2&&!(ld16(G+1094)&0x100),"empty original cancellation");st32(0xadea30,0);g_cpu.r[17].w[0]=R;g_cpu.r[29].w[0]=R-96;st32(R-64,0x13cd18);exit_branch(g_cpu,0,0);check(g_cpu.r[2].w[0]==1,"empty original Items exit");}
 std::cout<<"Items populated and empty selector cancel/exit PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  p=Path(d);cpp=p/'test.cpp';exe=p/'test';cpp.write_text(controlled_geometry('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+f[0]+prefix+endpoints+bodies+support))

  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O0','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-pthread',*ITEMS_KERNEL_INCLUDES,'-DAT1_KERNEL_CPP="'+str(ROOT/'upstream/runtime/runtime/src/kernel.cpp')+'"',str(cpp),*ITEMS_KERNEL_SOURCES,'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=240)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)

def test_items_list_cancel(raw_aot):
    main()


if __name__=='__main__':main()
