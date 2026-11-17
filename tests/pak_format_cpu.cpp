#include "at1_game_data_pak.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace ps2::at1::data;
namespace f = ps2::at1::data::pak_format;
int checks = 0;
void check(bool value) { ++checks; if (!value) throw std::runtime_error("format check failed"); }
template<class F> void refuses(F fn) {
    bool refused = false;
    try { fn(); } catch (const std::runtime_error &) { refused = true; }
    check(refused);
}
void put(std::uint8_t *p, std::uint64_t v, int n) { for (int i=0;i<n;++i) { p[i]=v&255; v>>=8; } }
int main() {
    // Deliberately unaligned backing memory: wire decoding must not reinterpret
    // disk bytes as a native struct or depend on host padding/alignment.
    std::array<std::uint8_t, f::header_bytes + 1> storage{};
    auto *p=storage.data()+1;
    std::copy_n("AT1PAK01",8,p);
    put(p+8,1,4); put(p+12,128,4); put(p+16,2048,4); put(p+20,65536,4);
    put(p+24,67584,8); put(p+32,2,8); put(p+40,128,8); put(p+48,160,8);
    const auto wire=std::span<const std::uint8_t, f::header_bytes>(p,f::header_bytes);
    auto h=f::decode_header(wire,160);
    check(h.logical_bytes==67584 && h.block_count==2 && h.index_bytes()==32);
    check(h.block_size(0)==65536 && h.block_size(1)==2048);
    refuses([&]{ h.block_size(2); });
    refuses([&]{ f::decode_header(wire,159); });
    // Provenance is not an authentication pin, nor reserved padding.
    std::fill_n(p+56,32,0xA5); check(f::decode_header(wire,160).block_count==2);
    p[88]=1; refuses([&]{ f::decode_header(wire,160); }); p[88]=0;
    put(p+24,UINT64_MAX,8); refuses([&]{ f::decode_header(wire,UINT64_MAX); });
    put(p+24,f::max_logical_bytes,8); put(p+32,f::max_logical_bytes/f::block_bytes,8);
    const auto end=f::header_bytes+(f::max_logical_bytes/f::block_bytes)*f::extent_bytes;
    put(p+48,end,8); h=f::decode_header(wire,end);
    check(h.index_bytes()==4194304 && h.block_size(h.block_count-1)==65536);
    std::array<std::uint8_t,f::extent_bytes+1> extent{};
    auto *e=extent.data()+1;
    const auto ew=std::span<const std::uint8_t,f::extent_bytes>(e,f::extent_bytes);
    check(f::decode_extent(ew,2048,160,160).size==0);
    put(e+12,1,4); refuses([&]{ f::decode_extent(ew,2048,160,160); });
    put(e,160,8); put(e+8,2048,4);
    auto b=f::decode_extent(ew,2048,160,2208); check(b.offset==160 && b.size==2048 && b.crc==1);
    refuses([&]{ f::decode_extent(ew,2048,160,2207); });
    refuses([&]{ f::decode_extent(ew,65536,160,2208); });
    put(e,UINT64_MAX,8); refuses([&]{ f::decode_extent(ew,2048,UINT64_MAX,UINT64_MAX); });
    std::cout << "typed_pak_format_checks=" << checks << '\n';
}
