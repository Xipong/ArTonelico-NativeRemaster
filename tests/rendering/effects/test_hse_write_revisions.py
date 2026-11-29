from pathlib import Path
import os, subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_actual_inline_stores(tmp_path):
    # Test-only observer replacement, exact production inline store implementation.
    source=(ROOT/'upstream/runtime/runtime/include/ps2/memory.hpp').read_text()
    for include in ['#include "cpu.hpp"','#include "scratch_revision.hpp"','#include "scene_registry_revision.hpp"']:
        assert source.count(include)==1
        source=source.replace(include,'')
    start=source.index('inline void note_scratch_write(')
    end=source.index('\ninline std::uint8_t ld8',start)
    source=source[:start]+'''inline void note_scratch_write(std::uint32_t a,unsigned bytes){ revisions.written(a,bytes); }
'''+source[end:]
    (tmp_path/'memory.hpp').write_text(source)
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_write_revisions.hpp"
#include "ps2/ram_address.hpp"
#include <cassert>
#include <cstring>
namespace ps2 {union Reg128 {unsigned w[4];unsigned long long d[2];long long sd[2];}; inline at1::hse_write_revisions::Ledger revisions;namespace scratch_revision {void before_access(unsigned,std::size_t){}}
namespace scene_registry_revision {void written(unsigned,unsigned){}}}
#include "memory.hpp"
namespace ps2 {
unsigned char g_ram[kRamSize+64]{},g_spr[kScratchpadSize]{};bool g_watch_on=false;unsigned g_watch_base=0,g_watch_end=0;
void watch_hit(unsigned,unsigned,const char*){}
template<class T>void slow(unsigned a,T value){std::memcpy(g_ram+(a&(kRamSize-1)),&value,sizeof value);}
void slow_st8(unsigned a,std::uint8_t v){slow(a,v);}void slow_st16(unsigned a,std::uint16_t v){slow(a,v);}void slow_st32(unsigned a,std::uint32_t v){slow(a,v);}void slow_st64(unsigned a,std::uint64_t v){slow(a,v);}void slow_st128(unsigned a,const Reg128&v){slow(a,v);}
}
int main(){using namespace ps2;using at1::hse_write_revisions::Stamp;Stamp s{},t{};unsigned a=0x1800000;
assert(!revisions.watch(a,112,s));
auto watch=[&]{assert(revisions.begin()&&revisions.watch(a,112,s)&&revisions.unchanged(s));};
watch();st8(a,0);assert(!revisions.unchanged(s));watch();st16(a+110,0);assert(!revisions.unchanged(s));watch();st32(a+108,0);assert(!revisions.unchanged(s));watch();st64(a+104,0);assert(!revisions.unchanged(s));watch();Reg128 zero{};st128(a+96,zero);assert(!revisions.unchanged(s));
for(unsigned alias:{0x20000000u,0x30000000u,0x80000000u,0xa0000000u,0x02000000u}){watch();st32(alias+a,0);assert(!revisions.unchanged(s));}
watch();st32(a-4,0);st32(a+112,0);assert(revisions.unchanged(s));st32(a-2,0);assert(!revisions.unchanged(s));
watch();revisions.written(0x70000000,16);revisions.written(0x10000000,16);assert(revisions.unchanged(s));
watch();t=s;assert(revisions.begin()&&revisions.watch(a,112,s)&&!revisions.unchanged(t));revisions.cancel();assert(!revisions.unchanged(s));
watch();assert(revisions.watch(a+16,16,t));st8(a+16,0);assert(!revisions.unchanged(s)&&!revisions.unchanged(t));
watch();revisions.written(kRamSize-1,2);assert(!revisions.unchanged(s));
watch();for(unsigned i=1;i<64;++i)assert(revisions.watch(a+i*112,112,t));assert(!revisions.watch(a,112,t)&&!revisions.unchanged(s));
watch();assert(!revisions.watch(kRamSize-1,2,t)&&!revisions.unchanged(s));
// Explicit counterexample: uninstrumented same-value native writes are invisible.
watch();std::memset(g_ram+a,0,112);assert(revisions.unchanged(s));
// Rewind/rewrite through observed EE lane invalidates even if bytes are identical.
st32(a,0);assert(!revisions.unchanged(s));
}
''')
    exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
