#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
void breakpoint(Cpu&,std::uint32_t) {throw std::runtime_error("unexpected EE breakpoint");}
}
using namespace ps2;
void check(bool v,const char*s){if(!v)throw std::runtime_error(s);}
namespace ps2 { void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("IO128");} void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");} }

#include <cstdio>
void rounding(Cpu&,unsigned);void decompose(Cpu&,unsigned);void fontindex(Cpu&,unsigned);void setup(Cpu&,unsigned);void wrap(Cpu&,unsigned);void glyphs(Cpu&,unsigned);void width(Cpu&,unsigned);void width_inner(Cpu&,unsigned);void right(Cpu&,unsigned);void center(Cpu&,unsigned);void draw(Cpu&,unsigned);void token(Cpu&,unsigned);void character(Cpu&,unsigned);void setfont(Cpu&,unsigned);void setscale(Cpu&,unsigned);void setcolor(Cpu&,unsigned);void descriptor(Cpu&,unsigned);
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected flush");}
void unit_0003(Cpu&c,unsigned e,unsigned){check(e==249||e==209||e==175||e==92||e==108,"state endpoint");c.pc=c.r[31].w[0];}
void unit_0004(Cpu&c,unsigned e,unsigned d){if(e==194)fontindex(c,d);else if(e==244)setfont(c,d);else if(e==246)setscale(c,d);else if(e==247)setcolor(c,d);else {std::cerr<<"font entry "<<e<<"\n";throw std::runtime_error("font setup endpoint");}}
void unit_00B5(Cpu&c,unsigned e,unsigned d){if(e==72){decompose(c,d);return;}if(e==254)c.r[2].sd[0]=std::strlen(reinterpret_cast<const char*>(g_ram+c.r[4].w[0]));else if(e==225){auto n=std::snprintf(reinterpret_cast<char*>(g_ram+c.r[4].w[0]),64,"%d",std::int32_t(c.r[6].w[0]));c.r[2].sd[0]=n;}else throw std::runtime_error("string endpoint");c.pc=c.r[31].w[0];}
void unit_00B4(Cpu&c,unsigned e,unsigned d){check(e==132,"round endpoint");rounding(c,d);}
void unit_0006(Cpu&c,unsigned e,unsigned d){switch(e){case 10:c.r[31].w[0]=0x118248;draw(c,d);break;case 129:c.r[2].w[0]=0;c.pc=c.r[31].w[0];break;case 132:setup(c,d);break;case 136:wrap(c,d);break;case 138:glyphs(c,d);break;case 159:width(c,d);break;case 161:width_inner(c,d);break;case 178:right(c,d);break;case 175:center(c,d);break;case 234:token(c,d);break;case 231:character(c,d);break;default:std::cerr<<"entry "<<e<<"\n";throw std::runtime_error("numeric endpoint");}}
// PRODUCERS
std::vector<std::uint64_t> render(unsigned record,unsigned value,unsigned fault=0,unsigned phase=3){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 constexpr unsigned owner=card,g=owner+2224,base=0x429510;
 st16(owner,phase);st16(owner+2,phase);st32(owner+8,owner);st32(owner+24,0x2dbba8);
 st32(g,base);st32(g+12,fault==1?4:5);st32(g+16,6);st32(g+20,13);st32(g+28,13);st32(g+32,5);st32(g+40,4);st32(g+44,72);
 st32(base+77*48,fault==4?1:0);st16(base+4*48+12,fault==3?25:26);
 unsigned d=base+record*48;st32(d+16,value);
 st32(sp+2216,0x116480);st32(sp+2232,g);st32(sp+2280,fault==2?0:0x142658);
 st32(sp+2288+64,0x14278c);st32(sp+2288+96,0x2e62e4);st32(sp+2288+112,phase==3?0x2dbc14:0x2dbc58);
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0xa7a778,0x3f800000);st32(0xa7a780,0);st32(0xc265dc,128);
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 Cpu c{};c.r[28].w[0]=0xa7ea70;c.budget=1000000;c.r[29].w[0]=sp;c.r[21].w[0]=d;c.r[23].w[0]=ctx;c.r[22].w[0]=(1728+20)*16;c.r[30].w[0]=(1824+30)*16;
 descriptor(c,0);check(c.pc==0x118248&&c.r[29].w[0]==sp,"numeric completion ABI");
 const auto bytes=ld32(ctx)-buffer;check(bytes&&bytes<16384,"numeric packets");std::vector<std::uint64_t> out(bytes/8);std::memcpy(out.data(),g_ram+buffer,bytes);return out;
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Case{unsigned r,v;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r:{12u,14u,15u,25u,27u,28u,38u,40u,41u,51u,53u,54u,64u,66u,67u})for(unsigned v:{0u,1u,12u,99u,1234u})cases.push_back({r,v,render(r,v)});
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"begin");
 for(auto&t:cases){auto now=render(t.r,t.v);check(now.size()==t.original.size(),"packet size");check(render(t.r,t.v,0,10)==now,"sell composition equals buy");unsigned changes=0;for(unsigned i=0;i<now.size();++i)if(now[i]!=t.original[i]){auto old=t.original[i];auto want=(old&~65535ull)|((3*(old&65535)+32768)/4);check(now[i]==want,"non-X numeric mutation");++changes;}check(changes==2*std::to_string(t.v).size(),"every numeric glyph transformed");check(render(t.r,t.v,1)==t.original,"non-Shop mode unchanged");check(render(t.r,t.v,2)==t.original,"other caller unchanged");check(render(t.r,t.v,3)==t.original,"changed sibling refuses new Shop composition");check(render(t.r,t.v,4)==t.original,"changed terminator refuses new Shop composition");}
 std::cout<<"PASS: original type20 full numeric packets, right alignment, all fifteen Shop numeric descriptors, XYZ-only scoped transform\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
