from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_native_bulk(tmp_path):
    parts=[]
    for filename in ['at1_native_memory.cpp','at1_native_lzr.cpp']:
        source=(ROOT/'upstream/runtime/runtime/src'/filename).read_text()
        source='\n'.join(l for l in source.splitlines() if not l.startswith('#include "'))
        # Existing world registry call is observed only in this isolated fixture.
        # This is not a production replacement of world-registry tracking.
        assert source.count('scene_registry_revision::written(')==1
        parts.append(source)
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_write_revisions.hpp"
#include "at1_native_lzr.hpp"
#include "at1_native_memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <cstdint>
namespace ps2 {
constexpr unsigned kRamSize=32u<<20;unsigned char g_ram[kRamSize]{};bool g_watch_on=false,observe=false;
at1::hse_write_revisions::Ledger revisions;
namespace scene_registry_revision{void written(unsigned a,unsigned n){if(observe)revisions.written(a,n);}}
bool preempt(Cpu &){return false;}
std::uint8_t ld8(unsigned a){return g_ram[a];}
std::uint32_t ld32(unsigned a){std::uint32_t v;std::memcpy(&v,g_ram+a,4);return v;}
void st8(unsigned a,std::uint8_t v){scene_registry_revision::written(a,1);g_ram[a]=v;}
void st64(unsigned a,std::uint64_t v){scene_registry_revision::written(a,8);std::memcpy(g_ram+a,&v,8);}
void st128(unsigned a,const Reg128 &v){scene_registry_revision::written(a,16);std::memcpy(g_ram+a,&v,16);}
}
'''+ '\n'.join(parts)+r'''
int main(){using namespace ps2;using at1::hse_write_revisions::Stamp;Stamp stamp;constexpr unsigned dst=0x1800000,src=0x10000,sp=0x20000,out=0x30000;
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
    exe=tmp_path/'test';subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
