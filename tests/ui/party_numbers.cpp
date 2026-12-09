#include "shop_numbers_fixture.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_source.hpp"
#include "shop_numeric_layout.hpp"
// PRODUCERS
std::vector<std::uint64_t> render(unsigned record,unsigned value,unsigned fault=0){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 std::memcpy(g_ram+card+212,g_ram+0x418230,14*48);st8(card+13,1);st16(card+112,1);st16(card+104,fault==1?5:0);
 st32(card+212+14*48,fault==4?1:0);if(fault==3)st16(card+212+2*48+12,16);
 unsigned d=card+212+record*48;st32(d+16,value);st32(sp+2232,card);st32(sp+2216,0x1163f4);st32(sp+2256,0x2c09b8);st32(sp+2464,0x2c18f4);st32(sp+2520,0x2c22d4);st32(sp+2544,fault==2?0:0x327d34);
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0xa7a778,0x3f800000);st32(0xa7a780,0);st32(0xc265dc,128);
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 Cpu c{};c.r[28].w[0]=0xa7ea70;c.budget=1000000;c.r[29].w[0]=sp;c.r[21].w[0]=d;c.r[23].w[0]=ctx;c.r[22].w[0]=(1728+20)*16;c.r[30].w[0]=(1824+30)*16;
 descriptor(c,0);check(c.pc==0x118248&&c.r[29].w[0]==sp,"numeric completion ABI");
 const auto bytes=ld32(ctx)-buffer;check(bytes&&bytes<16384&&bytes%8==0,"numeric packets");std::vector<std::uint64_t> out(bytes/8);std::memcpy(out.data(),g_ram+buffer,bytes);return shop_layout::finish(record, value, buffer, out);
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Case{unsigned r,v;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r:{4u,8u,10u,12u})for(unsigned v:{0u,1u,12u,99u,1234u})cases.push_back({r,v,render(r,v)});
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"begin");
 for(auto&t:cases){auto now=render(t.r,t.v);check(now.size()==t.original.size(),"packet size");unsigned changes=0;for(unsigned i=0;i<now.size();++i)if(now[i]!=t.original[i]){auto old=t.original[i];auto want=(old&~65535ull)|((3*(old&65535)+32768)/4);check(now[i]==want,"non-X numeric mutation");++changes;}check(changes==2*std::to_string(t.v).size(),"every numeric glyph transformed");check(render(t.r,t.v,1)==t.original,"mode5 numbers unchanged");check(render(t.r,t.v,2)==t.original,"other owner unchanged");check(render(t.r,t.v,3)==t.original,"changed sibling record refuses whole card");check(render(t.r,t.v,4)==t.original,"changed terminator refuses whole card");}
 std::cout<<"PASS: original type20/type21 full numeric packets, both alignment wrappers, all four party descriptors, XYZ-only scoped transform\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
