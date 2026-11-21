"""Source confirmation widget: actual draw frames and type25 packets."""
import os,sys,subprocess,tempfile,shlex,hashlib
from pathlib import Path
import test_items_categories as cats
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def source_parts():
 prefix,endpoints,bodies=cats.source_parts()
 prefix+='\n#include "at1_items_confirmation.hpp"\nnamespace cf=ps2::at1_items_confirmation;cf::Bridge confirm(rp::retail_sha256);cf::Snapshot shown;\n'
 src=(Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])/'unit_006F.cpp').read_text()
 assert hashlib.sha256(src.encode()).hexdigest()=='5e76b8bcfd347ef916f0d7d109cac5f134508285d05dc43959caa5068d33d58e'
 # Geometry executes the actual widget, iterator and producer call frames.
 capture=''' {const auto record=c.r[21].w[0];for(unsigned i=0;i<8;++i)if(record==0x421260+48*(i<4?3+5*i:22+3*(i-4))) check(tabs.row(ram(),c.r[29].w[0],record),"actual category packet chain");}'''
 assert capture in bodies
 bodies=bodies.replace(capture,'if(c.r[21].w[0]==0x417c90)check(confirm.row(ram(),c.r[29].w[0],c.r[21].w[0]),"actual confirm packet chain");')
 endpoints=endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==81){st16(c.r[4].w[0],0);st16(c.r[4].w[0]+2,0);st16(c.r[4].w[0]+4,189);st16(c.r[4].w[0]+6,24);c.pc=c.r[31].w[0];return;}if(e==98){c.pc=c.r[31].w[0];return;}')
 endpoints=endpoints.replace('void unit_0004(Cpu&,unsigned,unsigned){throw std::runtime_error("unselected alternate renderer");}', 'void unit_0004(Cpu&c,unsigned e,unsigned){if(e!=255&&e!=263)throw std::runtime_error("confirm color endpoint");c.pc=c.r[31].w[0];}')
 draw=old.part(src,0x2bec78,0x2bee40).replace('L_002BEE10:\n','L_002BEE10:\ncheck(confirm.finish(ram(),c.r[29].w[0],c.r[16].w[0],shown),"confirm finish");\n')
 bodies+=old.wrap('confirm_draw',draw)
 return prefix,endpoints,bodies

def main():
 prefix,endpoints,bodies=source_parts()
 end='''
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 for(int selected=0;selected<2;++selected){
  fixture();const auto W=R+28224,S=W+28;st16(R,1);st16(R+2,1);st32(R+1032,2);st16(R+834,0);st32(R+36,0x2c514c);st32(R+436,0x2c5204);
  st32(W,0x417c30);st32(W+4,225);st32(W+8,200);st32(W+12,2);st32(W+16,1);st32(W+20,0);st32(W+24,R+29304);st8(W+1070,128);st32(W+1076,0x3f800000);
  st16(S+1024,2);st16(S+1026,1);st16(S+1028,0);st16(S+1030,selected);st16(S+1036,0x2700);st8(S,3);st8(S+1,3);
  check(confirm.begin(ram(),bridge.binding(),10,{0,0,640,448,1},W,0x2c49a0),"confirm begin");
  Cpu c{};c.budget=100000;c.r[4].w[0]=0x100;c.r[5].w[0]=W;c.r[29].w[0]=SP;c.r[31].w[0]=0x2c49a0;confirm_draw(c,0,0);
  for(int i=0;i<2;++i){auto&r=shown.tabs[i];check(r.left==225&&r.top==200+25*i&&r.right==415&&r.bottom==223+25*i,"confirmed packet bounds");check(confirm.hit(ram(),bridge.binding(),shown,r.left+3,r.top+3,1)==i,"confirmed choice hit");}
  st32(R+29436,999);check(confirm.hit(ram(),bridge.binding(),shown,230,205,1)<0,"changed item accepted");
 }
 std::cout<<"Items confirmation actual source geometry PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'confirm.cpp';p.write_text(prefix+endpoints+bodies+end);exe=d/'confirm'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(p),*[str(ROOT/'native'/(n+'.cpp')) for n in ('at1_items_confirmation','at1_items_categories','at1_items_pointer')],'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=120)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)

def test_items_confirmation(raw_aot):
    main()


if __name__=='__main__':main()
