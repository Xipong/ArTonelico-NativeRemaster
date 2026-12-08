"""Bounded target surface and original actor consumer; no host integration claim.

Executes exact type14 geometry producer and original stage-0 actor mapping.
GS submission/effect endpoints are recording boundaries, not simulated gameplay.
"""
import hashlib,os,shlex,subprocess,tempfile
from pathlib import Path
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
def source_parts():
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in ('0005','0006','008A')}
 assert hashlib.sha256(src['0005'].encode()).hexdigest()==old.PINS['0005']
 assert hashlib.sha256(src['0006'].encode()).hexdigest()==old.PINS['0006']
 assert hashlib.sha256(src['008A'].encode()).hexdigest()==TARGET_PIN
 prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
 prefix+='''
#include "at1_items_target.hpp"
namespace target=ps2::at1_items_target;
constexpr unsigned P=0x1900000,T=P-55072,G=T+1584,S=G+42912,SP=0x1e00000;
target::Bridge bridge(rp::retail_sha256);target::Snapshot shown;
auto ram(){return std::span<const std::uint8_t>(g_ram,kRamSize);}
void geometry(Cpu&,unsigned,unsigned);void geometry_return(Cpu&,unsigned,unsigned);void tail(Cpu&,unsigned,unsigned);void consumer(Cpu&,unsigned,unsigned);
int frames=0,fills=0,effects=0,last_actor=-1,operand=0;
void unit_0003(Cpu&c,unsigned e,unsigned){check(e==247,"alpha endpoint");c.pc=c.r[31].w[0];}
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==148){geometry(c,0,d);return;}if(e==88){++fills;c.pc=c.r[31].w[0];return;}if(e==139||e==144){c.pc=c.r[31].w[0];return;}throw std::runtime_error("unexpected template endpoint");}
void unit_0006(Cpu&c,unsigned e,unsigned d){geometry_return(c,e,d);}
void unit_0007(Cpu&c,unsigned e,unsigned){if(e==185){std::memset(g_ram+c.r[4].w[0],0,48);}else if(e==188){++frames;check(ld32(c.r[5].w[0])==0x411020,"actual frame resource");}else throw std::runtime_error("unexpected frame endpoint");c.pc=c.r[31].w[0];}
void unit_0070(Cpu&c,unsigned e,unsigned){check(e==207||e==217||e==227||e==229,"target grid endpoint");if(e==207)c.r[2].sd[0]=operand;c.pc=c.r[31].w[0];}
void unit_0089(Cpu&c,unsigned e,unsigned){if(e==320){++effects;last_actor=ld32(T+54928);c.r[2].sd[0]=1;}else check(e==276||e==288,"target label endpoint");c.pc=c.r[31].w[0];}
void unit_0071(Cpu&c,unsigned e,unsigned){check(e==211,"target amount endpoint");c.pc=c.r[31].w[0];}
void unit_000F(Cpu&c,unsigned e,unsigned){check(e==124,"target nested error endpoint");c.pc=c.r[31].w[0];}
void fixture(){
 std::memset(g_ram+T,0,55072+29472);bridge.reset();
 st32(P+8,P);st32(P+20,0x2c48ec);st32(P+24,0x2c492c);st32(P+1032,1);st32(P+29436,104);
 st32(T+8,T);st32(T+20,0x327cdc);st32(T+24,0x327cfc);st32(T+32,0x327f84);st32(T+432,0x328050);st32(T+1032,1);st32(T+54960,0x2c4f80);st32(T+54924,104);
 st16(G+42896,8);st8(G+51456,1);st16(S+1024,4);st16(S+1026,2);st16(S+1036,0x2700);
 for(unsigned i=0;i<8;++i){const auto c=G+16+i*5360;st16(c+112,100+i);st8(c+13,1);st8(c+40,128);st8(S+i,3);std::memcpy(g_ram+c+212,g_ram+0x418230,48);st32(c+52,(1728+240+190*(i/4))*16);st32(c+56,(1824+20+95*(i%4))*16);}
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st8(0xd26fb0+104*3,1);
 check(bridge.lifetime(ram(),{P,7,true},0x3285d8,T),"target registration");
}
void draw(){
 check(bridge.begin(ram(),12,{0,0,640,448,5},G,0x327d34),"target begin");
 for(unsigned i=0;i<8;++i){auto card=G+16+i*5360;Cpu c{};c.budget=100000;c.r[4].w[0]=0x100;c.r[17].w[0]=card;c.r[5].w[0]=card+212;c.r[6].w[0]=ld32(card+52);c.r[7].w[0]=ld32(card+56);c.r[29].w[0]=SP;c.r[31].w[0]=0x2c09b8;
 // Surrounding card, loop and grid return frames, outside this bounded producer.
 st32(SP+192,0x2c18f4);st32(SP+248,0x2c22d4);st32(SP+272,0x327d34);tail(c,0,0);check(c.pc==0x2c09b8,"original type14 returned");}
 st32(SP+16,0x327d34);check(bridge.finish(ram(),SP,G,shown),"target finish");
}
'''
 prologue=old.part(src['0005'],0x116588,0x116608).split('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);')[0]
 producer=prologue+'check(ld16(c.r[21].w[0]+12)==14,"actual type14");goto L_0011700C;\n'+old.part(src['0005'],0x11700c,0x117164)
 producer=producer.replace('L_0011715C:\n','L_0011715C:\ncheck(bridge.row(ram(),c.r[29].w[0],c.r[21].w[0]),"completed target frame capture");\n')
 bodies=old.wrap('geometry',producer)+old.wrap('geometry_return','if(entry==76)goto L_00119030;\n'+old.part(src['0006'],0x118fe4,0x119060))+old.wrap('tail',old.part(src['0005'],0x1163b0,0x116420))+old.wrap('consumer',old.part(src['008A'],0x328050,0x32818c))
 end='''
int main(int argc,char**argv){try{
 std::ifstream f(argv[1],std::ios::binary);std::vector<char>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324,"ELF");std::memcpy(g_ram+0x100000,b.data()+0x1000,9938616);
 fixture();draw();const auto live=bridge.binding();check(!bridge.lifetime(ram(),{P,7,true},0x3285d8,T-16),"unrelated ctor admitted");check(bridge.binding()==live&&bridge.hit(ram(),shown,250,30,5)==0,"unrelated ctor erased modal owner");check(frames==8&&fills==8,"all actual type14 frames and fills");
 for(int i=0;i<8;++i){auto r=shown.cards[i].rect;check(r.left==240+190*(i/4)&&r.top==20+95*(i%4),"actual scaled packet geometry");int ordinal=target::selector_ordinal(i);check(bridge.hit(ram(),shown,r.left+10,r.top+10,5)==ordinal,"card to row-major target");check(target::physical_card(ordinal)==i,"inverse mapping");}
 check(bridge.hit(ram(),shown,431,30,5)<0,"overlapping two-pixel frame seam rejects");
 for(int ordinal=0;ordinal<8;++ordinal){st16(S+1028,ordinal%2);st16(S+1030,ordinal/2);operand=1;Cpu c{};c.budget=100000;c.r[4].w[0]=T;c.r[29].w[0]=SP;c.r[31].w[0]=0x12345678;consumer(c,0,0);check(last_actor==100+target::physical_card(ordinal),"original stage actor mapping");check(c.pc==0x12345678,"original consumer return");}check(effects==8,"one source effect endpoint per explicit selector confirm");
 fixture();draw();st16(S+1028,1);
 check(bridge.hit(ram(),shown,250,30,5)==0,"moving focus discarded the visible actor cards");
 check(!target::matches_after_focus(ram(),shown,0),"changed focus committed the wrong actor");
 for(int fault=0;fault<8;++fault){fixture();draw();if(fault==0)st16(T,2);if(fault==1)st32(T+1032,2);if(fault==2)st32(T+54924,105);if(fault==3)st16(G+128,999);if(fault==4)st8(S,0);if(fault==5)st32(T+54960,0);if(fault==6)st32(P+20,0);if(fault==7)st32(G+16+52,0);check(bridge.hit(ram(),shown,250,30,5)<0,"stale target invalidation");}
 fixture();draw();check(bridge.hit(ram(),shown,250,30,6)<0,"viewport stale");check(bridge.lifetime(ram(),{P,7,true},0x328628,T),"retire target");check(bridge.hit(ram(),shown,250,30,5)<0,"retired target");
 std::cout<<"target type14 source geometry + original actor mapping PASS\\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\\n';return 1;}}
'''
 return prefix,bodies,end

def main():
 prefix,bodies,end=source_parts()
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'target.cpp';p.write_text(prefix+bodies+end);exe=d/'target'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-ffunction-sections','-fdata-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(p),str(ROOT/'native/at1_items_target.cpp'),'-Wl,--gc-sections','-o',str(exe)],check=True,timeout=120)
  subprocess.run([str(exe),os.environ['AT1_ELF']],check=True,timeout=30)
TARGET_PIN='63b457cd709320491467f222e4b1a3130e812852436750a6e15ec3606f480b0d'

def test_items_target(raw_aot):
    main()


if __name__=='__main__':main()
