#include "at1_texture_manager.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
}
using namespace ps2;
namespace {
bool accept=true;
bool reset_in_receiver{};
unsigned calls{};
std::array<std::uint8_t,64> copied{};
std::vector<std::uint64_t> retired;
bool receive(Cpu&,unsigned,const at1_tim2_transfer::Upload &value) {
    ++calls;
    if(!accept)return false;
    std::copy(value.pixels.begin(),value.pixels.end(),copied.begin());
    if(reset_in_receiver)at1_tim2_transfer::reset_publications();
    return true;
}
}
int main() {
    constexpr unsigned descriptor=at1_texture_manager::descriptors+320*785;
    Cpu cpu{};
    std::array<std::uint8_t,64> pixels{};
    pixels[0]=17;
    source_memory_revision::replace_ram(g_ram);
    at1_tim2_transfer::submit.store(receive);
    const at1_tim2_transfer::Upload image{{descriptor,0,0},4,4,0,pixels};
    const at1_tim2_transfer::Upload palette{{descriptor,1,3},4,4,0,pixels};
    st32(descriptor,0xa5a5a5a5);st32(descriptor+4,0x7ffffff0);st16(descriptor+304,3);
    assert(!at1_texture_manager::image_ready(descriptor));
    assert(!at1_texture_manager::palette_ready(descriptor));
    accept=false;
    assert(!at1_tim2_transfer::publish(cpu,0,image));
    assert(!at1_texture_manager::image_ready(descriptor));
    accept=true;
    assert(at1_tim2_transfer::publish(cpu,0,image));
    assert(at1_tim2_transfer::publish(cpu,0,palette));
    for(unsigned i=0;i<10000;++i) {
        assert(at1_texture_manager::image_ready(descriptor));
        assert(at1_texture_manager::palette_ready(descriptor));
    }
    assert(calls==3 && copied[0]==17);
    pixels[0]=91;
    assert(copied[0]==17);
    st16(descriptor+304,4);
    assert(!at1_texture_manager::palette_ready(descriptor));
    st16(descriptor+304,3);
    at1_tim2_transfer::invalidate(descriptor,1);
    assert(at1_texture_manager::image_ready(descriptor));
    assert(!at1_texture_manager::palette_ready(descriptor));
    assert(at1_tim2_transfer::publish(cpu,0,palette));
    at1_tim2_transfer::invalidate(descriptor);
    assert(!at1_texture_manager::image_ready(descriptor));
    assert(!at1_texture_manager::palette_ready(descriptor));
    assert(at1_tim2_transfer::publish(cpu,0,image));
    source_memory_revision::replace_ram(g_ram);
    assert(!at1_texture_manager::image_ready(descriptor));
    assert(at1_tim2_transfer::publish(cpu,0,image));
    assert(copied[0]==91 && at1_texture_manager::image_ready(descriptor));
    at1_tim2_transfer::reset_publications();
    assert(!at1_texture_manager::image_ready(descriptor) && copied[0]==91);
    reset_in_receiver=true;
    assert(at1_tim2_transfer::publish(cpu,0,image));
    assert(!at1_texture_manager::image_ready(descriptor));
    reset_in_receiver=false;
    assert(at1_tim2_transfer::publish(cpu,0,image));
    assert(ld32(descriptor)==0xa5a5a5a5 && ld32(descriptor+4)==0x7ffffff0);
    const at1_tim2_transfer::Upload native_image{{0xc800000000000001ull,0,0},4,4,0,pixels};
    const at1_tim2_transfer::Upload glyph_image{{at1_glyph_cache::object,0,0},4,4,0,pixels};
    assert(at1_tim2_transfer::publish(cpu,0,native_image));
    assert(at1_tim2_transfer::publish(cpu,0,glyph_image));
    at1_tim2_transfer::retire.store(+[](Cpu&,std::uint64_t object) {retired.push_back(object);});
    at1_texture_manager::retire(cpu,0);
    assert(!at1_texture_manager::image_ready(descriptor));
    assert(!at1_tim2_transfer::published(glyph_image.source));
    assert(at1_tim2_transfer::published(native_image.source));
    assert((retired==std::vector<std::uint64_t>{at1_glyph_cache::object,0}));
    at1_tim2_transfer::invalidate(0);
    assert(!at1_texture_manager::image_ready(descriptor));
    assert(!at1_tim2_transfer::published(native_image.source));
    std::puts("PASS native source publication: ownership, bank selection, retirement, RAM replacement and renderer reset");
}
