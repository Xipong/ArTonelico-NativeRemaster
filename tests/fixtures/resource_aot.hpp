#pragma once

// Shared source boundaries for the separate resource and TIM2 AOT slices.
#include "at1_native_resources.hpp"
#include "at1_retail_elf.hpp"
#include "ps2/generated.hpp"
#include "ee_ram_only.hpp"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2 {
Cpu g_cpu{};

std::uint32_t mfc0(Cpu &c,std::uint32_t reg,std::uint32_t){return c.cop0[reg];}
void set_interrupts(Cpu &c,bool b){if(b)c.cop0[12]|=0x10000;else c.cop0[12]&=~0x10000;}
bool preempt(Cpu &c){c.budget+=20000000;return false;}
}
void sliced_dispatch(ps2::Cpu &, std::uint32_t);

namespace resource_aot_fixture {
using namespace ps2;

inline void check(bool valid, const char *reason) {
    if (!valid) throw std::runtime_error(reason);
}

inline unsigned io_reads{}, allocations{}, frees{}, alloc_size{};
inline bool forbid_io{};

inline void copy_original_pack(Cpu &c, unsigned entry, std::string_view root_name,
                               const std::vector<std::uint8_t> &pack) {
    check(entry == 104, "unexecuted cache/IO entry");
    ++io_reads;
    check(!forbid_io, "handled path attempted original disc/cache IO");
    const auto name = c.r[4].w[0];
    check(name < kRamSize && root_name.size() < kRamSize - name, "FP name escapes guest RAM");
    check(std::equal(root_name.begin(), root_name.end(), g_ram + name) &&
          g_ram[name + root_name.size()] == 0, "unexpected FP IO");

    constexpr auto storage = 0x1100000;
    check(pack.size() <= kRamSize - storage, "fixture FP exceeds guest RAM");
    std::copy(pack.begin(), pack.end(), g_ram + storage);
    st32(c.r[5].w[0], 0);
    st32(c.r[6].w[0], pack.size());
    set32(c.r[2], storage);
    c.budget -= 7;
    c.pc = c.r[31].w[0];
}

inline void witness_allocator(Cpu &c, unsigned pc) {
    if (pc == 0x100388) {
        ++allocations;
        check(c.r[4].w[0] == 16, "allocator alignment");
        alloc_size = c.r[5].w[0];
    }
    if (pc == 0x1003c0) ++frees;
}

inline std::vector<std::uint8_t> read_fixture_file(const std::filesystem::path &path, std::size_t limit) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    check(bool(stream), "file open");
    const auto size = stream.tellg();
    check(size >= 0 && std::uint64_t(size) <= limit, "file bound");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    stream.seekg(0);
    check(bool(stream.read(reinterpret_cast<char *>(bytes.data()), size)), "file short");
    return bytes;
}
inline void setup_retail_heap(const std::vector<std::uint8_t> &elf) {
    constexpr auto start = RetailElf::file_offset;
    constexpr auto size = RetailElf::initialized_size;
    check(elf.size() >= start + size, "truncated retail fixture ELF");
    std::memset(g_ram, 0, kRamSize);
    std::copy_n(elf.begin() + start, size, g_ram + RetailElf::guest_base);
    g_cpu={};g_cpu.cop0[12]=0x70010c01;g_cpu.r[28].sd[0]=0xa7ea70;
    for(unsigned i=0;i<128;++i){auto p=0x8fb800+i*8;st32(p+8,p);st32(p+12,p);}
    st32(0x8fb7f8,0x8fb7f0);st32(0x8fb804,0);st32(0x8fb808,0xe00008);
    st32(0xe0000c,0x100001);st64(0x8fbc08,0xfffffff0ull);
    st32(0x8fbc58,0);st32(0x8fbc5c,0);
    st32(0xacd660,0);st32(0xacd664,0);st32(0xacd668,0);
    io_reads = allocations = frees = alloc_size = 0;
}

inline void resume(Cpu &c) {
    for (unsigned n = 0; c.pc != 0xface000; ++n) {
        check(n < 20000, "AOT fixture loop");
        c.pc &= ~kUnwind;
        sliced_dispatch(c, 0);
    }
}
inline void check_restored(const Cpu &before,const Cpu &after){
    check(after.pc==0xface000 && after.r[29].w[0]==before.r[29].w[0] && after.r[31].d[0]==before.r[31].d[0],"return/stack/RA ABI");
    for(unsigned i=16;i<=23;++i)check(!std::memcmp(&before.r[i],&after.r[i],sizeof(Reg128)),"callee-save128 ABI");
    check(after.budget<before.budget,"allocator/native copy budget lost");
    check(ld32(0x8fbc58)==0 && ld32(0x8fbc5c)==0 && after.cop0[12]==before.cop0[12],"original lock/interrupt lifetime");
    check(at1_native_resources::session().pending_count()==0,"pending frame leaked");
}
}
