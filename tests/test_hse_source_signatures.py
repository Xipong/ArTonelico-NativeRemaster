from pathlib import Path
import os, subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_signatures(tmp_path):
    source=tmp_path/'test.cpp'
    source.write_text(r'''
#include "at1_hse_source_signatures.hpp"
#include <array>
#include <cassert>
#include <limits>
namespace s=at1::hse_source_signatures;
bool old(at1::hse_owner_layout::MemoryView m,std::span<const s::Span> spans){
 for(const auto&v:spans){if(!m.contains(v.address,v.bytes))return false;std::uint32_t h=2166136261u;for(unsigned i=0;i<v.bytes;++i)h=(h^m.data[v.address+i])*16777619u;if(h!=v.hash)return false;}return true;
}
int main(){
 std::array<std::uint8_t,256> bytes{};for(unsigned i=0;i<bytes.size();++i)bytes[i]=i;
 const auto original=bytes;std::uint32_t seed=7;
 for(unsigned n=0;n<10000;++n){seed=seed*1664525u+1013904223u;
  s::Span spans[2]={{seed%300,(seed>>8)%300,seed},{(seed>>16)%300,(seed>>24)%80,seed^1}};
  auto m=at1::hse_owner_layout::MemoryView{n%7?bytes.data():nullptr,n%257};
  assert(old(m,spans)==s::matches(m,spans));
 }
 s::Span good[2]={{0,16,2166136261u},{240,16,2166136261u}};
 for(auto&v:good)for(unsigned i=0;i<v.bytes;++i)v.hash=(v.hash^bytes[v.address+i])*16777619u;
 assert(s::matches({bytes.data(),256},good));assert(!s::matches({bytes.data(),255},good));
 ++good[0].hash;assert(!s::matches({bytes.data(),256},good));--good[0].hash;
 ++good[1].hash;assert(!s::matches({bytes.data(),256},good));
 s::Span empty{256,0,2166136261u};assert(s::matches({bytes.data(),256},{&empty,1}));
 empty.address=std::numeric_limits<std::uint32_t>::max();assert(!s::matches({bytes.data(),256},{&empty,1}));
 assert(s::matches({},{}));assert(bytes==original);
 static_assert(s::owner_spans[0].address==0x125c00&&s::owner_spans[1].hash==0x337f1081);
 static_assert(s::dma_spans[0].bytes==0xbf0&&s::dma_spans[1].hash==0xdd1e9500);
}
''')
    exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_delivery_inventory():
    name='at1_hse_source_signatures.hpp'
    assert (ROOT/'tools/build_windows.py').read_text().count("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'")==1
    assert (ROOT/'tools/resource_profile.py').read_text().count("'native/"+name+"'")==1
    assert (ROOT/'tools/package_port.py').read_text().count("'"+name+"'")==2
