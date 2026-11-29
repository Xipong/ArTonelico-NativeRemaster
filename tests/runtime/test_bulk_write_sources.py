from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[2]
def extract(s,signature):
    assert s.count(signature)==1
    begin=s.index(signature);i=s.index('{',begin)+1;depth=1
    while depth:
        depth+=(s[i]=='{')-(s[i]=='}');i+=1
    return s[begin:i]
def test_sources(tmp_path):
    cdvd=(ROOT/'upstream/runtime/runtime/src/iop/cdvdfsv.cpp').read_text();sif=(ROOT/'upstream/runtime/runtime/src/iop/sif.cpp').read_text()
    selected=extract(cdvd,'void read_to_ee(')+'\n'+extract(sif,'std::uint32_t fit_copy(')+'\n'+extract(sif,'void other_data(')
    assert selected.count('bulk_write_epoch::Write mutation(')==2
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_bulk_write_epoch.hpp"
#include "source_memory_revision.hpp"
#include "ps2/disc.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
namespace ps2 {
constexpr unsigned kRamSize=32u<<20;std::uint8_t g_ram[kRamSize]{};
void watch_span(unsigned,unsigned,const char*){}
struct Job {unsigned a,b,c;};
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &) { return {}; }
namespace iop {constexpr unsigned kRamSize=2u<<20;std::uint8_t ram[kRamSize]{};unsigned phys(unsigned p){return p&0x1fffffff;}std::uint8_t*ram_ptr(unsigned p){return ram+(phys(p)&(kRamSize-1));}void bad_span(const char*,unsigned,std::uint64_t,const char*){}}
namespace disc {
bool movie_mounted = false, observing = false;
unsigned movie_reads = 0, installed_reads = 0;
std::uint64_t requested_offset = 0;
std::size_t requested_bytes = 0;

void publish(std::uint64_t offset, std::size_t bytes, const ByteSink &sink) {
    if (observing) assert(!at1_bulk_write_epoch::snapshot());
    requested_offset = offset;
    requested_bytes = bytes;
    const std::vector<std::uint8_t> data(bytes, 0x5a);
    sink(0, data.data(), bytes);
}

bool read_native_movie(std::uint32_t sector, std::uint32_t count, const ByteSink &sink) {
    if (!movie_mounted) return false;
    ++movie_reads;
    publish(std::uint64_t{sector} * kSector, std::size_t{count} * kSector, sink);
    return true;
}

void read_native_bytes(std::uint64_t offset, std::size_t bytes, const ByteSink &sink) {
    ++installed_reads;
    publish(offset, bytes, sink);
}
}
struct Header{unsigned words[4];};struct Rend{unsigned values[5];};Rend sent{};unsigned sends=0;
Rend make_rend(const Header&,unsigned record,unsigned paddr,unsigned rpc,unsigned receive,unsigned cmd){return {{record,paddr,rpc,receive,cmd}};}
void send(const void*p,std::size_t n){assert(n==sizeof sent);std::memcpy(&sent,p,n);++sends;}
'''+selected+r'''
}
int main(){using namespace ps2;using namespace at1_bulk_write_epoch;
 // No configure call means genuinely dormant default path.
 const auto start = detail::epoch.load();
 read_to_ee({0, 1, 0x1000});
 assert(detail::epoch == start && detail::writers == 0);
 for (bool movie : {false, true}) {
     for (bool enabled : {false, true}) {
         configure_at_quiescent_boundary(enabled);
         disc::movie_mounted = movie;
         disc::observing = enabled;
         disc::movie_reads = disc::installed_reads = 0;
         std::memset(g_ram + 0x1000, 0, 4097);
         const auto old = snapshot();
         read_to_ee({3, 2, 0x80001000});
         assert(disc::movie_reads == unsigned(movie));
         assert(disc::installed_reads == unsigned(!movie));
         assert(disc::requested_offset == 3 * disc::kSector && disc::requested_bytes == 4096);
         assert(g_ram[0x1000 + 4096] == 0);
         for (unsigned i = 0; i < 4096; ++i) assert(g_ram[0x1000 + i] == 0x5a);
         if (enabled) assert(old && !unchanged(old) && snapshot());
         else assert(snapshot() == 0);
     }
 }
 configure_at_quiescent_boundary(true);
 disc::observing = true;
 read_to_ee({0, 1, kRamSize - 31});
 for (unsigned i = 0; i < 31; ++i) assert(g_ram[kRamSize - 31 + i] == 0x5a);
 auto old = snapshot();
 const auto reads = disc::movie_reads + disc::installed_reads;
 read_to_ee({0, 0, 0x1000});
 assert(unchanged(old));
 assert(disc::movie_reads + disc::installed_reads == reads);
 source_memory_revision::replace_ram(g_ram);
 const auto code=source_memory_revision::revision(g_ram,ps2::source_memory_revision::Proof::encounter_packet);
 read_to_ee({3, 1, 0x80114914});
 assert(g_ram[0x114914]==0x5a && source_memory_revision::revision(g_ram,ps2::source_memory_revision::Proof::encounter_packet)==code+1);
 // SIF retains clipping, exact copied bytes and reply data with observer off/on.
 std::array<std::uint8_t,48> packet{};auto word=[&](unsigned at,unsigned value){std::memcpy(packet.data()+at,&value,4);};word(16,1);word(20,2);word(24,3);word(28,4);word(32,iop::kRamSize-32);word(36,kRamSize-16);word(40,64);std::memset(iop::ram+iop::kRamSize-32,0x77,32);
 for(bool enabled:{false,true}){configure_at_quiescent_boundary(enabled);old=snapshot();sends=0;other_data(packet.data());assert(sends==1);for(unsigned i=0;i<16;++i)assert(g_ram[kRamSize-16+i]==0x77);for(unsigned i=0;i<4;++i)assert(sent.values[i]==i+1);assert(sent.values[4]==0x8000000c);if(enabled)assert(!unchanged(old)&&snapshot());}
 configure_at_quiescent_boundary(true);old=snapshot();word(40,0);other_data(packet.data());assert(unchanged(old));
 word(36,0x80114914);word(40,1);other_data(packet.data());
 assert(g_ram[0x114914]==0x77 && source_memory_revision::revision(g_ram,ps2::source_memory_revision::Proof::encounter_packet)==code+2);
}
''')
    exe=tmp_path/'test';subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
