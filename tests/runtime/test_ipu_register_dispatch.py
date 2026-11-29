"""Compare real memory dispatch functions with their pre-shortcut routing."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT/'upstream/runtime/runtime/src'
def function(source, signature):
    start=source.index(signature); end=source.index('{',start)+1; depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}'); end+=1
    return source[start:end]
class IpuRegisterDispatch(unittest.TestCase):
    def test_dispatch(self):
        memory=(SRC/'memory.cpp').read_text(); ipu=(SRC/'ipu/ipu.cpp').read_text()
        cxx=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
        if not cxx: self.skipTest('C++ compiler unavailable')
        harness=r'''
#include "scene_registry_revision.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include <iostream>
struct Event { unsigned kind; std::uint64_t a,v; bool operator==(const Event&) const=default; };
std::vector<Event> events;
namespace scene_registry_revision = ps2::scene_registry_revision;
namespace ram_address = ps2::ram_address;
namespace hw { std::uint64_t g_slow_seq; std::uint32_t read_intc_stat(){events.push_back({3,0,0});return 0x12345678;} }
namespace ipu {
std::uint32_t read32(std::uint32_t a){events.push_back({1,a,0});return a^0xa5b65c71;}
void write32(std::uint32_t a,std::uint32_t v){events.push_back({2,a,v});}
'''+function(ipu,'std::uint64_t read64(')+r'''
}
constexpr std::uint32_t kRamSize=32u<<20;
std::uint8_t g_ram[kRamSize];
bool g_watch_on; std::uint32_t g_watch_base=0, g_watch_end=kRamSize;
void watch_hit(std::uint32_t a,std::uint32_t v,const char*){events.push_back({4,a,v});}
std::uint32_t physical(std::uint32_t a){return a&0x1fffffffu;}
template<class T> T load(const void* p){auto a=static_cast<const std::uint8_t*>(p)-g_ram;events.push_back({5,std::uint64_t(a),sizeof(T)});return static_cast<T>(a^0x12345678);}
template<class T> void store(void* p,T v){events.push_back({6,std::uint64_t(static_cast<std::uint8_t*>(p)-g_ram),std::uint64_t(v)});}
template<class T> T read_slow(std::uint32_t a){events.push_back({7,a,sizeof(T)});return T(0x73915);}
template<class T> void write_slow(std::uint32_t a,T v){events.push_back({8,a,std::uint64_t(v)});}
'''
        start=memory.index('constexpr std::uint32_t kIpuBase')
        end=memory.index('\n}\n\nstd::uint8_t slow_ld8',start)
        harness+=memory[start:end]+'\n'
        for signature in ('std::uint32_t slow_ld32(', 'std::uint64_t slow_ld64(', 'void slow_st32(', 'void slow_st64('):
            harness+=function(memory,signature)+'\n'
        harness+=r'''
// Pre-shortcut paths: preserve both 32-bit register reads, low word first.
std::uint64_t old_load(std::uint32_t a,unsigned size) {
 if(size==4 && (a==0x1000F000u||a==0xB000F000u))return hw::read_intc_stat();
 auto p=physical(a);
 if(auto host=ram_mirror(p)){++hw::g_slow_seq;return size==4?load<std::uint32_t>(host):load<std::uint64_t>(host);}
 if(p-kIpuBase<(size==8?0x38u:0x40u)) {
   ++hw::g_slow_seq;
   if(size==4)return ipu::read32(p&~3u)>>((p&3u)*8u);
   auto lo=ipu::read32(p);return lo|(std::uint64_t(ipu::read32(p+4))<<32);
 }
 return size==4?read_slow<std::uint32_t>(a):read_slow<std::uint64_t>(a);
}
void old_store(std::uint32_t a,std::uint64_t v,unsigned size) {
 auto p=physical(a);
 if(auto host=ram_mirror(p)){
   ++hw::g_slow_seq;
   auto base=p&(kRamSize-1);
   if(g_watch_on&&base>=g_watch_base&&base<g_watch_end)watch_hit(base,std::uint32_t(v),"store-slow");
   if(size==4)store(host,std::uint32_t(v));else store(host,v);return;
 }
 if(p-kIpuBase<(size==8?0x38u:0x40u)){
   ++hw::g_slow_seq;ipu::write32(p,std::uint32_t(v));
   if(size==8)ipu::write32(p+4,std::uint32_t(v>>32));return;
 }
 if(size==4)write_slow(a,std::uint32_t(v));else write_slow(a,v);
}
int main(){
 std::vector<std::uint32_t> addresses={0,4,0x1fffff0,0x2000000,0x70000000,0x1000F000,0xB000F000,0xffffffff};
 for(unsigned offset=0x1ff0;offset<0x2050;++offset)
   for(auto mirror:{0x10000000u,0x90000000u,0xB0000000u})addresses.push_back(mirror+offset);
 unsigned checks=0;
 for(auto a:addresses)for(auto size:{4u,8u})for(bool watch:{false,true})for(bool writing:{false,true}){
   constexpr std::uint64_t value=0x1234567887654321;
   g_watch_on=watch;events.clear();hw::g_slow_seq=17;
   auto expected=writing?(old_store(a,value,size),0ull):old_load(a,size);
   auto trace=events;auto seq=hw::g_slow_seq;
   events.clear();hw::g_slow_seq=17;
   auto actual=writing?((size==4?slow_st32(a,std::uint32_t(value)):slow_st64(a,value)),0ull):
       (size==4?std::uint64_t(slow_ld32(a)):slow_ld64(a));
   assert(expected==actual&&trace==events&&seq==hw::g_slow_seq);++checks;
 }
 ps2::source_memory_revision::replace_ram(g_ram);
 const auto code=ps2::source_memory_revision::revision(g_ram,ps2::source_memory_revision::Proof::encounter_packet);
 slow_st32(0xa2114914u, 0); // Cached kernel alias plus a 32 MiB RAM mirror.
 assert(ps2::source_memory_revision::revision(g_ram,ps2::source_memory_revision::Proof::encounter_packet)==code+1);
 std::cout<<checks<<" register dispatch cases match\n";
}
'''
        harness=harness.replace('std::uint32_t physical(std::uint32_t a){return a&0x1fffffffu;}', function(memory, 'std::uint32_t physical('))
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'test.cpp'; binary=Path(tmp)/'test';path.write_text(harness)
            subprocess.run([cxx,'-std=c++20','-O2','-I'+str(SRC.parent/'include'),str(path),'-o',str(binary)],check=True)
            subprocess.run([str(binary)],check=True)
if __name__=='__main__': unittest.main()
