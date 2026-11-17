#include "ps2/memory.hpp"
#include <iostream>
#include <stdexcept>
#include <algorithm>
#include <limits>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;unsigned g_watch_base=0,g_watch_end=0;
void watch_hit(unsigned,unsigned,const char*){}
std::uint8_t slow_ld8(unsigned){return 0;}std::uint16_t slow_ld16(unsigned){return 0;}
std::uint32_t slow_ld32(unsigned){return 0;}std::uint64_t slow_ld64(unsigned){return 0;}
void slow_ld128(unsigned,Reg128&){}
// The test driver supplies the real slow-store bodies from memory.cpp below.
namespace hw {void write32(unsigned,unsigned){} void write64(unsigned,std::uint64_t){} void write128(unsigned,const Reg128&){} }
namespace vu {void code_changed(unsigned){} }
enum class Region {Ram,Scratchpad,Io,Vu,Rom,None};
struct Target {Region region;std::uint8_t*host;unsigned address;};
Target resolve(unsigned a){if((a>>14)==(kScratchpadBase>>14))return{Region::Scratchpad,g_spr+(a&16383),a};return{Region::None,nullptr,a};}
unsigned physical(unsigned a){if(a>=0x80000000&&a<0xc0000000)return a&0x1fffffff;if((a>>28)==2||(a>>28)==3)return a&0xfffffff;return a;}
std::uint8_t*ram_mirror(unsigned p){return p<0x10000000?g_ram+(p&(kRamSize-1)):nullptr;}
void unmapped(const char*,unsigned){}
/* REAL_SLOW */
void slow_st8(unsigned a,std::uint8_t v){write_slow(a,v);}
void slow_st16(unsigned a,std::uint16_t v){write_slow(a,v);}
void slow_st32(unsigned a,std::uint32_t v){write_slow(a,v);}
void slow_st64(unsigned a,std::uint64_t v){write_slow(a,v);}
}
int main(){try{
using namespace ps2;using namespace ps2::scratch_revision;
unsigned checks=0;
auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("check "+std::to_string(checks));};
const auto initial=snapshot80(0);check(matches(initial));check(!matches({}));
for(unsigned offset=0;offset<kScratchpadSize;++offset){
 auto s=snapshot80(offset);check(matches(s)==(!(offset&15)&&offset<=kScratchpadSize-80));
}
// Every store width and aligned scratch destination, both public fast stores
// and direct slow entrypoints used by ABI clients. Identical bytes still age.
for(unsigned width:{1u,2u,4u,8u,16u})for(bool slow:{false,true})for(unsigned offset=0;offset+width<=kScratchpadSize;offset+=16){
 const unsigned at=offset<=kScratchpadSize-80?offset:kScratchpadSize-80;
 auto s=snapshot80(at);check(matches(s));
 const unsigned address=kScratchpadBase+offset;Reg128 value{};
 switch(width){
 case 1:slow?slow_st8(address,0):st8(address,0);break;
 case 2:slow?slow_st16(address,0):st16(address,0);break;
 case 4:slow?slow_st32(address,0):st32(address,0);break;
 case 8:slow?slow_st64(address,0):st64(address,0);break;
 default:slow?slow_st128(address,value):st128(address,value);break;
 }
 check(!matches(s));
}
for(unsigned width:{1u,2u,4u,8u,16u})for(unsigned offset=0;offset+width<=kScratchpadSize;++offset){
 auto s=snapshot80(8192);written(offset,width);
 const bool overlap=offset/16<517&&(offset+width-1)/16>=512;
 check(matches(s)==!overlap);
}
auto s=snapshot80(0);st32(0,0x1234);check(matches(s));(void)ld32(kScratchpadBase);check(matches(s));
written(0,0);check(matches(s));written(16380,8);check(!matches(s));
s=snapshot80(8192);invalidate();check(!matches(s));
s=snapshot80(8192);written(0xffffffff,0xffffffff);check(!matches(s));
check(!matches(snapshot80(0xffffffff)));
// Counter and epoch wrap never resurrect an old snapshot.
s=snapshot80(0);detail::revisions[0]=std::numeric_limits<std::uint64_t>::max();written(0,1);check(!matches(s));check(!matches(snapshot80(0)));
detail::exhausted=false;detail::revisions.fill(0);detail::epoch=std::numeric_limits<std::uint64_t>::max();s=snapshot80(0);check(matches(s));invalidate();check(!matches(s));check(!matches(snapshot80(0)));
std::cout<<"PASS "<<checks<<" scratch revision checks, actual fast and slow store bodies; ABA and overflow fail closed\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
