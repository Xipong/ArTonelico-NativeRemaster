#include "shop_numbers_fixture.hpp"
#include "shop_numeric_layout.hpp"
// PRODUCERS
std::vector<std::uint64_t> render(unsigned record,unsigned value,unsigned fault=0,unsigned phase=3){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 constexpr unsigned owner=card,g=owner+70768,base=0x41d8d0;
 st16(owner,phase);st16(owner+2,phase);st32(owner+8,owner);st32(owner+24,0x2dbba8);
 st32(g+2576,base);st16(g+106,fault==1?4:5);st8(g+40,128);
 st32(base+19*48,fault==4?1:0);st32(base+9*48+12,fault==3?0:15);
 unsigned d=base+record*48;st32(d+16,value);
 st32(sp+2216,0x1163f4);st32(sp+2232,g);st32(sp+2256,0x31dce0);
 st32(sp+2272,owner);st32(sp+2296,fault==2?0:phase==3?0x2dbc28:0x2dbc4c);
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0xa7a778,0x3f800000);st32(0xa7a780,0);st32(0xc265dc,128);
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 Cpu c{};c.r[28].w[0]=0xa7ea70;c.budget=1000000;c.r[29].w[0]=sp;c.r[21].w[0]=d;c.r[23].w[0]=ctx;c.r[22].w[0]=(1728+20)*16;c.r[30].w[0]=(1824+30)*16;
 descriptor(c,0);check(c.pc==0x118248&&c.r[29].w[0]==sp,"numeric completion ABI");
 const auto bytes=ld32(ctx)-buffer;check(bytes&&bytes<16384,"numeric packets");std::vector<std::uint64_t> out(bytes/8);std::memcpy(out.data(),g_ram+buffer,bytes);return shop_layout::finish(record, value, buffer, out);
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Case{unsigned r,v;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r:{6u,7u})for(unsigned v:{0u,1u,12u,99u,1234u})cases.push_back({r,v,render(r,v)});
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"begin");
 for(auto&t:cases){auto now=render(t.r,t.v);check(now.size()==t.original.size(),"packet size");check(render(t.r,t.v,0,10)==now,"sell composition equals buy");unsigned changes=0;for(unsigned i=0;i<now.size();++i)if(now[i]!=t.original[i]){auto old=t.original[i];auto want=(old&~65535ull)|((3*(old&65535)+32768)/4);check(now[i]==want,"non-X numeric mutation");++changes;}check(changes==2*std::to_string(t.v).size(),"every numeric glyph transformed");check(render(t.r,t.v,1)==t.original,"non-Shop mode unchanged");check(render(t.r,t.v,2)==t.original,"other caller unchanged");check(render(t.r,t.v,3)==t.original,"changed sibling refuses new Shop composition");check(render(t.r,t.v,4)==t.original,"changed terminator refuses new Shop composition");}
 std::cout<<"PASS: original type20 full numeric packets, right alignment, both Shop preview numeric descriptors, XYZ-only scoped transform\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
