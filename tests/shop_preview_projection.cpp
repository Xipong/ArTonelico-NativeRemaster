#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <bit>
#include <cmath>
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

void identity(Cpu&,unsigned);void multiply(Cpu&,unsigned);void projection(Cpu&,unsigned);void camera(Cpu&,unsigned);
void unit_0090(Cpu&c,unsigned e,unsigned d){if(e==165)identity(c,d);else if(e==151)multiply(c,d);else if(e==199)projection(c,d);else throw std::runtime_error("unexpected matrix endpoint");}
// PRODUCERS
std::array<std::uint32_t,16> render(float focal,float near,float far){
 Cpu c{};c.budget=100000;c.r[29].w[0]=0x1d00000;c.r[31].w[0]=0x12c8ac;c.vu0.vf[0].w[3]=0x3f800000;
 constexpr auto p=0xc26870u;st32(p+448,std::bit_cast<unsigned>(focal));st32(p+452,std::bit_cast<unsigned>(near));st32(p+456,std::bit_cast<unsigned>(far));st32(p+460,std::bit_cast<unsigned>(0.94f));
 camera(c,0);check(c.pc==0x12c8ac,"camera ABI");std::array<std::uint32_t,16> m;for(unsigned i=0;i<16;++i)m[i]=ld32(p+4*i);return m;
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Sample{float focal,near,far;std::array<unsigned,16> original;};std::vector<Sample> samples;
 for(float focal:{256.f,512.f,1024.f})for(float near:{1.f,10.f})for(float far:{1000.f,10000.f})samples.push_back({focal,near,far,render(focal,near,far)});
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());
 for(const auto&t:samples){auto now=render(t.focal,t.near,t.far);for(unsigned i=0;i<16;++i)check(now[i]==(i==0?std::bit_cast<unsigned>(std::bit_cast<float>(t.original[i])*0.75f):t.original[i]),"only original camera X scale changes");
  for(float x:{-300.f,-173.f,0.f,173.f,300.f})for(float z:{1024.f,2048.f}){
   const auto oldx=std::bit_cast<float>(t.original[0])*x/z+2048.f,newx=std::bit_cast<float>(now[0])*x/z+2048.f;
   check(std::abs(newx-(2048.f+0.75f*(oldx-2048.f)))<0.001f,"projected preview coordinates share UI affine centre");
  }
 }
 std::cout<<"PASS: original preview camera setup and VU matrix multiplication; existing wide projection changes only X scale, matches UI affine centre, no second transform\n";

}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
