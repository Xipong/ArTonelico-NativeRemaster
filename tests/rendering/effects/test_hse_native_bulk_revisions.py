from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_native_bulk(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_write_revisions.hpp"
#include "at1_native_lzr.hpp"
#include "at1_native_memory.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdint>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false,observe=false;
std::uint32_t g_watch_base{},g_watch_end{};
at1::hse_write_revisions::Ledger revisions;
bool preempt(Cpu &){return false;}
void watch_hit(std::uint32_t,std::uint32_t,const char *){std::abort();}
// The controlled MMIO boundary is unreachable: RAM writes use the actual
// memory.hpp publication path, including the native bulk helpers.
#define SLOW(T,N) T slow_ld##N(std::uint32_t){std::abort();} \
 void slow_st##N(std::uint32_t,T){std::abort();}
SLOW(std::uint8_t,8) SLOW(std::uint16_t,16) SLOW(std::uint32_t,32) SLOW(std::uint64_t,64)
void slow_ld128(std::uint32_t,Reg128&){std::abort();}
void slow_st128(std::uint32_t,const Reg128&){std::abort();}
}
int main(){using namespace ps2;using at1::hse_write_revisions::Stamp;Stamp stamp;constexpr unsigned dst=0x1800000,src=0x10000,sp=0x20000,out=0x30000;
 // Use the production subscription boundary, not replacement store wrappers.
 scene_registry_revision::watch_world_page(dst>>scene_source::world_page_shift,true);
 scene_source::world_write_observer.store(+[](std::uint32_t a,unsigned n){if(observe)revisions.written(a,n);});
 auto put=[](unsigned a,unsigned v){std::memcpy(g_ram+a,&v,4);};
 auto arm=[&]{assert(revisions.begin()&&revisions.watch(dst,112,stamp));};
 constexpr unsigned words[]{0x7ce80000,0x24c6ffe0,0x24e70010,0x2cc20020,0x7ce80000,0x1040fffa,0x24e70010};
 for(unsigned i=0;i<7;++i)put(0x3d5bb8+i*4,words[i]);
 for(bool on:{false,true}){observe=on;arm();Cpu c{};c.budget=14;c.r[7].d[0]=dst;c.r[6].d[0]=128;std::memset(c.r[8].b,0x55,16);assert(at1_native_memory::fill_blocks(c)==2);assert(c.r[7].d[0]==dst+64&&c.r[6].d[0]==64&&c.budget==0);for(unsigned i=0;i<64;++i)assert(g_ram[dst+i]==0x55);assert(revisions.unchanged(stamp)==!on);}
 observe=true;arm();Cpu rejected{};rejected.budget=6;assert(!at1_native_memory::fill_blocks(rejected)&&revisions.unchanged(stamp));
 for(auto pair:{std::pair{0x1037bcu,0x27bdfff0u},{0x1037f0u,0x012f7024u},{0x10397cu,0x00094882u},{0x103a44u,0x0c0400e2u},{0x103a78u,0x0c040defu}})put(pair.first,pair.second);
 // Four tokens: literal A; literal run BC; fill DD; overlapping backref DDD.
 constexpr unsigned char payload[]{'A',2,'B','C',2,'D',0,0x13};
 auto setup=[&]{Cpu c{};std::memcpy(g_ram+src,"LZR\0",4);put(src+4,8);put(src+8,sizeof payload);put(src+12,8);g_ram[src+16]=0x1b;std::memcpy(g_ram+src+17,payload,sizeof payload);put(sp+16,dst);put(sp+24,src+16);put(sp+28,8);put(sp+32,src+17);put(sp+36,sizeof payload);c.r[31].d[0]=0x103a80;c.r[29].d[0]=sp;c.r[4].d[0]=sp+16;c.r[16].d[0]=src;c.r[17].d[0]=out;c.r[18].d[0]=8;c.r[8].d[0]=src+16;c.r[9].d[0]=192;c.r[10].d[0]=src+17;c.r[11].d[0]=dst;c.r[15].d[0]=0x1b;c.budget=1000;return c;};
 Cpu reference{};
 for(bool on:{false,true}){observe=on;auto c=setup();arm();assert(at1_native_lzr::decode_tokens(c));assert(!std::memcmp(g_ram+dst,"ABCDDDDD",8));assert(revisions.unchanged(stamp)==!on);if(!on)reference=c;else{assert(c.budget==reference.budget);assert(!std::memcmp(c.r,reference.r,sizeof c.r));}}
 observe=true;auto c=setup();c.budget=0;arm();assert(!at1_native_lzr::decode_tokens(c)&&revisions.unchanged(stamp));
 c=setup();g_ram[src+17+7]=3;arm();assert(!at1_native_lzr::decode_tokens(c)&&revisions.unchanged(stamp)); // invalid zero-distance backref: preflight refuses before ANY writes.
}
''')
    exe=tmp_path/'test';subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),str(ROOT/'native/at1_native_memory.cpp'),str(ROOT/'native/at1_native_lzr.cpp'),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
