
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os, subprocess
ROOT=Path(__file__).resolve().parents[3]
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

def test_tracked_signature_drift(tmp_path):
    source = tmp_path / 'tracked.cpp'
    source.write_text(r'''
#include "at1_hse_owner_hooks.hpp"
#include "scene_registry_revision.hpp"
#include <cassert>
#include <vector>

namespace owner = ps2::at1_hse_owner_hooks;
namespace proofs = ps2::source_memory_revision;
namespace signatures = at1::hse_source_signatures;
constexpr unsigned address = signatures::dma_spans[1].address;
constexpr signatures::Span sample[] = {{address, 1, 0x050c5d1fu}};

int main() {
    constexpr unsigned ram_size = 32u << 20;
    std::vector<std::uint8_t> ram(ram_size), foreign(ram_size);
    const auto matches = owner::tracked_source_matches<proofs::Proof::hse_dma, sample>;
    const auto view = at1::hse_owner_layout::MemoryView{ram.data(), ram.size()};
    proofs::replace_ram(view.data);
    assert(matches(view));

    const auto old_dma = proofs::revision(view.data, proofs::Proof::hse_dma);
    const auto old_owner = proofs::revision(view.data, proofs::Proof::hse_owner);
    ps2::scene_registry_revision::written_ram(signatures::owner_spans[0].address, 1);
    assert(proofs::revision(view.data, proofs::Proof::hse_owner) == old_owner + 1);
    assert(proofs::revision(view.data, proofs::Proof::hse_dma) == old_dma);
    assert(matches(view));

    ps2::scene_registry_revision::written_ram(address - 1, 2);
    ram[address] = 1;
    assert(!matches(view));
    ps2::scene_registry_revision::written_ram(address, 1);
    ram[address] = 0;
    assert(matches(view));

    foreign[address] = 1;
    assert(!matches({foreign.data(), foreign.size()}));
    proofs::replace_ram(foreign.data());
    assert(!matches({foreign.data(), foreign.size()}));
    assert(matches(view)); // Former tracked memory is now a live borrowed view.
    assert(!matches({foreign.data(), address}));
}
''')
    exe = tmp_path / 'tracked'
    subprocess.run(['g++', '-std=c++20', '-O1', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie', '-I'+str(ROOT/'native'),
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'), str(source), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})

def test_delivery_inventory():
    name='at1_hse_source_signatures.hpp'
    from native_header_delivery import check_resource_header
    check_resource_header(name)
