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
    memory=(ROOT/'upstream/runtime/runtime/src/memory.cpp').read_text()
    selected='\n'.join((extract(memory,'std::uint32_t physical('),
                        extract(memory,'inline std::uint8_t *ram_mirror('),
                        'template<typename T>\n'+extract(memory,'inline void store_fast('),
                        extract(memory,'void slow_st8('),
                        extract(cdvd,'void read_to_ee('),
                        extract(sif,'std::uint32_t fit_copy('),
                        extract(sif,'void other_data('),
                        extract(sif,'int fileio_read_to_ee(')))
    assert selected.count('bulk_write_epoch::Write mutation(')==2
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_bulk_write_epoch.hpp"
#include "source_memory_revision.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "at1_geometry.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <functional>
#include <stdexcept>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{};
std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){}
namespace hw {std::uint64_t g_slow_seq{};}
constexpr unsigned kIpuBase=0x10002000u;
void ipu_store32(std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected IPU write");}
void ipu_store64(std::uint32_t,std::uint64_t){throw std::runtime_error("unexpected IPU write");}
unsigned nonram_stores{};
template<typename T>void write_slow(std::uint32_t,T){++nonram_stores;}
void watch_span(unsigned,unsigned,const char*){}
struct Job { unsigned kind,a,b,c; };
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job&) { return {}; }
namespace iop {constexpr unsigned kRamSize=2u<<20;std::uint8_t ram[kRamSize]{};unsigned phys(unsigned p){return p&0x1fffffff;}std::uint8_t*ram_ptr(unsigned p){return ram+(phys(p)&(kRamSize-1));}void bad_span(const char*,unsigned,std::uint64_t,const char*){}}
namespace disc {
bool movie_mounted = false, observing = false;
bool fail_read=false;
std::uint8_t payload=0x5a;
std::function<void()> staging_check;
unsigned movie_reads = 0, installed_reads = 0;
std::uint64_t requested_offset = 0;
std::size_t requested_bytes = 0;

void publish(std::uint64_t offset, std::size_t bytes, const ByteSink &sink) {
    if (observing) assert(!at1_bulk_write_epoch::snapshot());
    requested_offset = offset;
    requested_bytes = bytes;
    const std::vector<std::uint8_t> data(bytes, payload);
    if(staging_check)staging_check();
    if(fail_read)throw std::runtime_error("failed staged read");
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
namespace iop::io {
bool native=true;
std::optional<int> read_native(int,unsigned size,const disc::ByteSink &sink) {
    if(!native)return {};
    disc::publish(0,size,sink);return int(size);
}
int read(int,void *out,unsigned size) {
    disc::publish(0,size,[out](std::size_t at,const std::uint8_t *data,std::size_t n) {
        std::memcpy(static_cast<std::uint8_t*>(out)+at,data,n);
    });
    return int(size);
}
}
struct Header{unsigned words[4];};struct Rend{unsigned values[5];};Rend sent{};unsigned sends=0;
std::function<void()> completion_check;
Rend make_rend(const Header&,unsigned record,unsigned paddr,unsigned rpc,unsigned receive,unsigned cmd){return {{record,paddr,rpc,receive,cmd}};}
void send(const void*p,std::size_t n){assert(n==sizeof sent);if(completion_check)completion_check();std::memcpy(&sent,p,n);++sends;}
'''+selected+r'''

void cached_consumers() {
    namespace source=scene_source;
    auto &resources=at1_geometry::world_resources;
    resources.clear();
    constexpr unsigned at=0x12000;
    std::memset(g_ram+at,0,256);
    unsigned reads=0;
    struct Image {
        std::shared_ptr<const source::WorldGeometry> mesh;
        std::shared_ptr<const source::WorldMaterial> material;
        std::shared_ptr<const std::array<std::uint8_t,16>> table;
        bool operator==(const Image&)const=default;
    };
    const auto load=[&] {
        const auto bytes=[&](unsigned address) {
            ++reads;return std::span<const std::uint8_t>(g_ram+address,16);
        };
        Image image;
        image.mesh=resources.get(at,16,[&]{return bytes(at);},
            [](source::WorldGeometry &mesh,std::span<const std::uint8_t> input) {
                mesh.count=3;mesh.topology=source::WorldTopology::triangles;
                mesh.vertices[0].local={float(input[0]),0,0,1};
                mesh.vertices[1].local={1,0,0,1};mesh.vertices[2].local={0,1,0,1};return true;
            });
        image.material=resources.get_material(at+64,16,[&]{return bytes(at+64);},
            [](source::WorldMaterial &material,std::span<const std::uint8_t> input) {
                material.registers={{0,input[0]}};return true;
            });
        image.table=resources.get_object<std::array<std::uint8_t,16>>(at+128,16,[&]{return bytes(at+128);},
            [](auto &table,std::span<const std::uint8_t> input) {std::copy(input.begin(),input.end(),table.begin());return true;});
        return image;
    };
    const auto value=[](const Image &image,unsigned byte) {
        assert(image.mesh->vertices[0].local[0]==float(byte));
        assert(image.material->registers[0].value==byte && (*image.table)[0]==byte);
    };
    auto current=load();const auto retained=current;
    value(current,0);assert(reads==3);
    disc::staging_check=[&] {const auto before=reads;assert(load()==current && reads==before);};
    // The real CDVDFSV publisher, with diagnostic tracking disabled, invalidates
    // all three production cache consumers only when staged bytes are copied.
    at1_bulk_write_epoch::configure_at_quiescent_boundary(false);
    disc::observing=false;disc::movie_mounted=false;disc::payload=0x5a;
    read_to_ee(Job{0,3,1,0x30012000});
    current=load();value(current,0x5a);value(retained,0);assert(reads==6);
    const auto equal=current;read_to_ee(Job{0,3,1,at});
    assert(load()==equal); // identical bytes keep all existing leases
    std::array<std::uint8_t,48> packet{};
    const auto word=[&](unsigned p,unsigned v){std::memcpy(packet.data()+p,&v,4);};
    word(32,0x1000);word(36,0xa0012000);word(40,256);
    std::memset(iop::ram+0x1000,0x77,256);
    completion_check=[&] {current=load();value(current,0x77);};
    other_data(packet.data());completion_check={};value(retained,0);
    // Both native FILEIO and its staged in-memory fd path use the same boundary.
    for(bool native:{true,false}) {
        iop::io::native=native;disc::payload=native?0x31:0x32;
        assert(fileio_read_to_ee(3,0x20012000,256)==256);
        current=load();value(current,disc::payload);
        const auto count=reads;disc::fail_read=true;bool threw=false;
        try {fileio_read_to_ee(3,at,256);}catch(const std::runtime_error&){threw=true;}
        assert(threw && load()==current && reads==count);disc::fail_read=false;
    }
    const auto count=reads;word(36,0x22000);other_data(packet.data());
    word(36,at);word(40,0);other_data(packet.data());
    assert(load()==current && reads==count); // no whole-scene invalidation
    // Use the production st8 -> slow_st8 -> store_fast chain. Main-memory
    // mirrors and both uncached aliases must dirty the same physical source.
    for(const auto mirror:{0u,0x02000000u,0x20000000u,0x30000000u,0x80000000u,0xa0000000u}) {
        const auto before=reads;const auto byte=std::uint8_t(current.mesh->vertices[0].local[0]+1);
        st8(mirror+at,byte);const auto next=load();
        assert(next.mesh->vertices[0].local[0]==byte && next.mesh!=current.mesh &&
               next.material==current.material && next.table==current.table && reads==before+1);
        current=next;
    }
    const auto unchanged_reads=reads;
    st8(at+0x300,7); // same source page, outside each actual allocation
    for(const auto address:{0x10012000u,0x1fc12000u,0x50012000u})st8(address,9);
    assert(nonram_stores==3 && load()==current && reads==unchanged_reads);
    const auto same=current;st8(0x30012000,std::uint8_t(current.mesh->vertices[0].local[0]));
    assert(load()==same && reads==unchanged_reads+1);
    disc::staging_check={};resources.clear();source::world_write_observer.store(nullptr);
}
}
int main(){using namespace ps2;using namespace at1_bulk_write_epoch;
 // No configure call means genuinely dormant default path.
 const auto start = detail::epoch.load();
 read_to_ee(Job{0,0,1,0x1000});
 assert(detail::epoch == start && detail::writers == 0);
 for (bool movie : {false, true}) {
     for (bool enabled : {false, true}) {
         configure_at_quiescent_boundary(enabled);
         disc::movie_mounted = movie;
         disc::observing = enabled;
         disc::movie_reads = disc::installed_reads = 0;
         std::memset(g_ram + 0x1000, 0, 4097);
         const auto old = snapshot();
         read_to_ee(Job{0,3,2,0x80001000});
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
 read_to_ee(Job{0,0,1,kRamSize-31});
 for (unsigned i = 0; i < 31; ++i) assert(g_ram[kRamSize - 31 + i] == 0x5a);
 auto old = snapshot();
 const auto reads = disc::movie_reads + disc::installed_reads;
 read_to_ee(Job{0,0,0,0x1000});
 assert(unchanged(old));
 assert(disc::movie_reads + disc::installed_reads == reads);
 source_memory_revision::replace_ram(g_ram);
 constexpr unsigned code_address=0x114914;
 const auto revision=[&] {return source_memory_revision::revision(g_ram,source_memory_revision::Proof::encounter_packet);};
 const auto code=revision();
 ram_revision::Proof page;
 unsigned comparisons=0;
 const auto prove=[&] {
     assert(page.check(code_address,1,[&] {++comparisons;return true;}));
 };
 prove();prove();
 assert(comparisons==1);
 read_to_ee(Job{0,3,1,0x80000000u|code_address});
 assert(g_ram[code_address]==0x5a && revision()==code+1);
 prove();
 assert(comparisons==2);
 // SIF retains clipping, exact copied bytes and reply data with observer off/on.
 std::array<std::uint8_t,48> packet{};auto word=[&](unsigned at,unsigned value){std::memcpy(packet.data()+at,&value,4);};word(16,1);word(20,2);word(24,3);word(28,4);word(32,iop::kRamSize-32);word(36,kRamSize-16);word(40,64);std::memset(iop::ram+iop::kRamSize-32,0x77,32);
 for(bool enabled:{false,true}){configure_at_quiescent_boundary(enabled);old=snapshot();sends=0;other_data(packet.data());assert(sends==1);for(unsigned i=0;i<16;++i)assert(g_ram[kRamSize-16+i]==0x77);for(unsigned i=0;i<4;++i)assert(sent.values[i]==i+1);assert(sent.values[4]==0x8000000c);if(enabled)assert(!unchanged(old)&&snapshot());}
 configure_at_quiescent_boundary(true);old=snapshot();word(40,0);other_data(packet.data());assert(unchanged(old));
 word(36,0x80000000u|code_address);word(40,1);other_data(packet.data());
 assert(g_ram[code_address]==0x77 && revision()==code+2);
 prove();
 assert(comparisons==3);
 st8(0x30000000u|(code_address+0x100),0x21);
 prove();
 assert(comparisons==4 && revision()==code+2); // generic page only
 st8(0xa0000000u|code_address,0x77);
 prove();
 assert(comparisons==5 && revision()==code+3); // same value, both observers
 cached_consumers();
}
''')
    exe=tmp_path/'test';subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
