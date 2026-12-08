#include "iop/sif.cpp"

#include <cassert>
#include <cstdlib>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) {std::abort();}
}

int main() {
    using namespace ps2;
    constexpr auto capture=0x1000000u,descriptor=0x2000u;
    store_ram<std::uint32_t>(descriptor,0x87654321u);
    g_spr[5]=0xa9;
    store_ram<std::uint8_t>(kRamSize-1,0x41);
    store_ram<std::uint8_t>(0,0x42);
    unsigned joins=0;
    defer_ram_write(capture,1,[&](std::uint8_t *out) {++joins;*out=0x6a;});
    assert(sif::ee_read<std::uint32_t>(0xa0000000u|descriptor)==0x87654321u);
    assert(*sif::ee_ptr(kScratchpadBase+5,1)==0xa9);
    assert(sif::ee_bytes(kRamSize-1,2)=="AB");
    assert(joins==0 && deferred_ram::pending.load());
    assert(sif::ee_read<std::uint8_t>(capture)==0x6a);
    assert(joins==1 && !deferred_ram::pending.load());
}
