#include "at1_dds.hpp"
#include <array>
#include <cstdio>
#include <limits>

namespace {
void check(bool yes,const char *message) {
    if(!yes)throw std::runtime_error(message);
}
void rejects(const at1::dds::View &view,std::uint32_t x,std::uint32_t y) {
    try { (void)at1::dds::decode_texel(view,x,y); }
    catch(const std::runtime_error &) { return; }
    throw std::runtime_error("truncated native DDS view accepted");
}
}
int main() {
    try {
        const std::array<std::uint32_t,2> bc1{0x001ff800u,0};
        const std::array<std::uint32_t,4> bc2{0xffffffffu,0xffffffffu,0x001ff800u,0};
        const std::array<std::uint32_t,4> bc3{255u,0,0x001ff800u,0};
        const auto maximum=std::numeric_limits<std::uint32_t>::max();
        // These are borrowed native views, not admitted DDS files. The old
        // uint32 arithmetic aliased the first block or wrapped the bounds check.
        rejects({maximum,8,1,bc1},0,4);
        rejects({8,(1u<<31)+1,3,bc3},0,1u<<31);
        rejects({4,maximum,2,bc2},0,maximum-1);
        rejects({4,maximum,3,bc3},0,maximum-1);

        // Requested texel bounds remain exact for partial edge blocks and for
        // truncated color/alpha blocks, without requiring a full-image copy.
        const std::array<std::uint32_t,8> edges{
            0x001ff800u,0,0x001f07e0u,0,0xf800001fu,0,0x0000ffffu,0};
        check(at1::dds::decode_texel({7,5,1,edges},6,4)==0xffffffffu,"partial edge block");
        rejects({7,5,1,std::span(edges).first(7)},6,4);
        rejects({4,4,2,std::span(bc2).first(3)},0,0);
        rejects({4,4,3,std::span(bc3).first(3)},0,0);
        rejects({4,4,1,bc1},4,0);
        check(at1::dds::decode_texel({4,4,1,bc1},3,3)==0xff0000ffu,"BC1 color");
        check(at1::dds::decode_texel({4,4,2,bc2},3,3)==0xff0000ffu,"BC2 alpha/color");
        check(at1::dds::decode_texel({4,4,3,bc3},3,3)==0xff0000ffu,"BC3 alpha/color");

        const std::array<std::uint32_t,2> raw{0x7f332211u,0xff887766u};
        rejects({maximum,maximum,4,raw},maximum-1,maximum-1);
        check(at1::dds::decode_texel({2,1,4,raw},1,0)==0xff887766u,"RGBA bytes");
        check(at1::dds::decode_texel({2,1,5,raw},1,0)==0xff667788u,"BGRA bytes");
        std::puts("NATIVE_DDS_VIEW PASS");
    } catch(const std::exception &error) {
        std::fprintf(stderr,"NATIVE_DDS_VIEW FAIL: %s\n",error.what());
        return 1;
    }
}
