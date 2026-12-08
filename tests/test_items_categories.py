"""Actual category render call frames and tab geometry; private source only."""
import sys,os,subprocess,tempfile,shlex,hashlib
from pathlib import Path
BASE=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(BASE/'tests'))
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def source_parts():
 elf=Path(os.environ['AT1_ELF']);raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 case=old.Items('test_original_list_consumers');case.source_only=True;bodies=case.test_original_list_consumers()
 src={n:(raw/f'unit_{n}.cpp').read_text() for n in ('0006','0007','000F','0071')}
 assert hashlib.sha256(src['000F'].encode()).hexdigest()=='5f840dbd0db39c198329204287e5ef3f76c89d33241f94f7bc4f5a1700555c91'
 prefix=(BASE/'tests/items_pointer_fixture.cpp').read_text().split('int main(')[0]
 prefix=prefix.replace('#include "at1_items_pointer.hpp"','#include "at1_items_pointer.hpp"\n#include "at1_items_categories.hpp"')
 prefix+='\nnamespace cats=ps2::at1_items_categories;cats::Bridge tabs(rp::retail_sha256);cats::Snapshot captured;\n'
 endpoints=(BASE/'tests/items_source_endpoints.hpp').read_text()
 endpoints=endpoints.replace('void unit_0006(Cpu &c,unsigned e,unsigned d) {', 'void category_pixels(Cpu&,unsigned,unsigned);\nvoid unit_0006(Cpu &c,unsigned e,unsigned d) {if(e==77){category_pixels(c,0,d);return;}')
 endpoints=endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void render_widget(Cpu&,unsigned,unsigned);\nvoid unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==41){c.pc=c.r[31].w[0];return;}if(e==106){render_widget(c,0,d);return;}')
 endpoints+='''
void category_getter(Cpu&,unsigned,unsigned);void category_frame(Cpu&,unsigned,unsigned);void widget_packets(Cpu&,unsigned,unsigned);
void unit_0071(Cpu&c,unsigned e,unsigned d){if(e!=75)throw std::runtime_error("category getter dependency");category_getter(c,0,d);}
void unit_000F(Cpu&c,unsigned e,unsigned d){if(e==141){category_frame(c,0,d);return;}if(e==139||e==158||e==147||e==153){c.pc=c.r[31].w[0];return;}throw std::runtime_error("category animation dependency");}
void unit_000E(Cpu&c,unsigned e,unsigned){if(e!=15)throw std::runtime_error("category opacity dependency");c.pc=c.r[31].w[0];}
void unit_0004(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected alternate renderer");}
'''
 needle=' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");'
 capture=''' {const auto record=c.r[21].w[0];for(unsigned i=0;i<8;++i)if(record==0x421260+48*(i<4?3+5*i:22+3*(i-4))) check(tabs.row(ram(),c.r[29].w[0],record),"actual category packet chain");}'''
 assert needle in bodies;bodies=bodies.replace(needle,capture)
 # Source packet path executes the real prologues/returns at every stack level.
 renderer=old.part(src['0007'],0x11e3d4,0x11e444)
 packets=old.part(src['0007'],0x11e444,0x11e504)
 renderer=renderer.replace('unit_0007(c, 111u, depth + 1u)','widget_packets(c, 0u, depth + 1u)')
 bodies+=old.wrap('render_widget',renderer)+old.wrap('widget_packets',packets)
 bodies+=old.wrap('category_frame',old.part(src['000F'],0x13d02c,0x13d0fc))
 bodies+=old.wrap('category_pixels',old.part(src['0006'],0x119060,0x119088))
 bodies+=old.wrap('category_getter',old.part(src['0071'],0x2c47fc,0x2c4804))
 draw=old.part(src['0071'],0x2c44cc,0x2c47c4)
 draw=draw.replace('L_002C479C:\n','L_002C479C:\ncheck(tabs.finish(ram(),c.r[29].w[0],c.r[19].w[0],captured),"category finished actual draw");\n')
 bodies+=old.wrap('category_draw',draw)
 return prefix,endpoints,bodies
def main():
 prefix,endpoints,bodies=source_parts()
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 endpoints=endpoints.replace('void unit_0004(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected alternate renderer");}', 'void category_opacity(Cpu&,unsigned,unsigned); void unit_0004(Cpu&c,unsigned e,unsigned d){check(e==255,"category opacity entry");category_opacity(c,0,d);}')
 bodies+=old.wrap('category_opacity',old.part((raw/'unit_0004.cpp').read_text(),0x1138b4,0x1138f4))
 elf=Path(os.environ['AT1_ELF'])
 end='''
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(unsigned render_mode:{0u,1u})for(unsigned selected=0;selected<8;++selected){
  fixture();const auto C=R+1524,V=C+1048,S=C+4;
  st32(R+29432,selected);st16(C+1032,selected);st16(S+1024,1);st16(S+1026,8);st16(S+1030,0);st16(S+1036,0x2100);
  for(unsigned i=0;i<8;++i)st8(S+i,3);
  st32(V,0x421260);st16(V+8,59);st16(V+10,50);st8(V+17,1);st8(V+28,1);st8(V+44,128);st16(V+72,59);st16(V+76,50);st32(V+96,render_mode);st32(C+1148,1);
  check(tabs.begin(ram(),bridge.binding(),10,{0,0,640,448,1},C,0x2c4970),"category begin");
  Cpu c{};c.budget=100000;c.r[4].w[0]=0x100;c.r[5].w[0]=C;c.r[29].w[0]=SP;c.r[31].w[0]=0x2c4970;category_draw(c,0,0);
  for(int i=0;i<8;++i){const auto&r=captured.tabs[i];check(r.left==59+(i<4?42*i:168+13*(i-4))&&r.top==50&&r.bottom==96,"source tab bounds");check(tabs.hit(ram(),bridge.binding(),captured,r.left+2,60,1)==i,"actual tab hit");}
  check(tabs.hit(ram(),bridge.binding(),captured,60,60,2)==-1,"viewport drift");st16(R,1);check(tabs.hit(ram(),bridge.binding(),captured,60,60,1)==-1,"nested parent");
 }
 std::cout<<"category actual render frames+8 tabs PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'tabs.cpp';p.write_text(prefix+endpoints+bodies+end);exe=d/'tabs'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(BASE/'native'),'-I'+str(BASE/'upstream/runtime/runtime/include'),str(p),str(ROOT/'native/at1_items_categories.cpp'),str(BASE/'native/at1_items_pointer.cpp'),'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=120)
  subprocess.run([str(exe),str(elf)],check=True,timeout=30)

def test_items_categories(raw_aot):
    main()


if __name__=='__main__':main()
