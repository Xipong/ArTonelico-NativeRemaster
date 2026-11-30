from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def function(source,signature):
    assert source.count(signature)==1
    begin=source.index(signature);brace=source.index('{',begin);depth=1;i=brace+1
    while depth:
        depth+=(source[i]=='{')-(source[i]=='}');i+=1
    return source[begin:i]
def test_actual_dma_writers(tmp_path):
    source=(ROOT/'upstream/runtime/runtime/src/dmac.cpp').read_text()
    selected='\n'.join(function(source,s) for s in ['std::uint8_t *vu_window(', 'std::uint8_t *target(', 'bool ipu_push(', 'std::size_t ipu_push_many('])
    memory=(ROOT/'upstream/runtime/runtime/include/ps2/memory.hpp').read_text()
    selected=function(memory,'inline void copy_to_ram(')+'\n'+selected
    # Test-only taps at resolved RAM target and the common actual bulk writer.
    for anchor,extra in [
        ('if (bytes) scene_registry_revision::written(address & (kRamSize - 16),bytes);','if(observe && bytes)revisions.written(address & (kRamSize - 16),bytes);'),
        ('scene_registry_revision::written(at, static_cast<unsigned>(bytes));','if(observe)revisions.written(at,static_cast<unsigned>(bytes));')]:
        assert selected.count(anchor)==1
        selected=selected.replace(anchor,anchor+'\n'+extra)
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_write_revisions.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <stdexcept>
constexpr unsigned kRamSize=32u<<20,kScratchpadSize=16u<<10;
std::uint8_t g_ram[kRamSize+64]{},g_spr[kScratchpadSize]{},g_vu0_code[4096]{},g_vu0_mem[4096]{};
struct Channel{unsigned chcr{},qwc{},madr{};};Channel g_ch[10];bool g_watch_on=false,observe=false;unsigned finishes=0,drains=0;
namespace scratch_revision{void written(unsigned,unsigned){}}
namespace scene_registry_revision{void written(unsigned,unsigned){}}
namespace vu{void code_changed(){}}
void drain_ingress_thread(){++drains;}void watch_span(unsigned,unsigned,const char*){}
void finish(int ch){++finishes;g_ch[ch].chcr&=~0x100u;}
at1::hse_write_revisions::Ledger revisions;
'''+selected+r'''
int main(){using at1::hse_write_revisions::Stamp;Stamp stamp{};constexpr unsigned at=0x1800000;std::array<std::uint8_t,64> data{};for(unsigned i=0;i<64;++i)data[i]=i+1;
 auto arm=[&](unsigned a,unsigned n){assert(revisions.begin()&&revisions.watch(a,n,stamp));};
 // Identical source functions with observer off/on: byte output and channel accounting agree.
 for(bool watched:{false,true}){std::array<std::uint8_t,48> reference{};for(bool on:{false,true}){observe=on;g_watch_on=watched;std::memset(g_ram+at,0,48);finishes=0;g_ch[3]={0x100,3,at};arm(at+16,16);assert(ipu_push_many(data.data(),4)==3);assert(g_ch[3].madr==at+48&&g_ch[3].qwc==0&&finishes==1);assert(revisions.unchanged(stamp)==!on);if(!on)std::memcpy(reference.data(),g_ram+at,48);else assert(!std::memcmp(reference.data(),g_ram+at,48));}}
 observe=true;g_watch_on=false;
 arm(at,16);assert(target(at,0)==g_ram+at && revisions.unchanged(stamp));
 // DMA bit31 targets SPR, NOT the EE cached RAM alias at the same numeric address.
 arm(at,16);g_ch[3]={0x100,1,0x80000000u|at};assert(ipu_push(data.data()));assert(revisions.unchanged(stamp)&&!std::memcmp(g_spr,data.data(),16));
 // VU DMA window must not be mistaken for its RAM mirror.
 arm(0x1004000,16);g_ch[3]={0x100,1,0x11004000};assert(ipu_push(data.data()));assert(revisions.unchanged(stamp)&&!std::memcmp(g_vu0_mem,data.data(),16));
 // Retired VU1 addresses are refused before writes or RAM alias tracking.
 arm(0x100c000,16);g_ch[3]={0x100,1,0x1100c000};
 bool refused=false;try{(void)ipu_push(data.data());}catch(const std::runtime_error&){refused=true;}
 assert(refused&&revisions.unchanged(stamp)&&drains==0&&g_ch[3].madr==0x1100c000&&g_ch[3].qwc==1);
 // Actual target aligns/masks DMA addresses before revision observation.
 arm(at,16);g_ch[3]={0x100,1,at+3};assert(ipu_push(data.data())&&!revisions.unchanged(stamp));
 arm(at,16);g_ch[3]={0x100,1,at+kRamSize};assert(ipu_push(data.data())&&!revisions.unchanged(stamp));
 // Bulk crossing RAM end falls back per quadword and reaches wrapped watched RAM.
 arm(0,16);g_ch[3]={0x100,2,kRamSize-16};assert(ipu_push_many(data.data(),2)==2&&!revisions.unchanged(stamp));assert(!std::memcmp(g_ram,data.data()+16,16));
 arm(at,16);g_ch[3]={0,1,at};assert(ipu_push_many(data.data(),1)==0&&revisions.unchanged(stamp));
 arm(at,16);g_ch[3]={0x100,0,at};assert(!ipu_push(data.data())&&revisions.unchanged(stamp));
 // No false proof: native bulk write outside these taps remains unobserved.
 arm(at,16);std::memcpy(g_ram+at,data.data(),16);assert(revisions.unchanged(stamp));
}
''')
    exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
