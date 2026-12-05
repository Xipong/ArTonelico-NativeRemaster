#include "at1_dds.hpp"
#include <array>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

namespace {
void check(bool yes,const char *message) {
    if(!yes)throw std::runtime_error(message);
}
void rejects(const at1::dds::View &view,std::uint32_t x,std::uint32_t y) {
    try { (void)at1::dds::decode_texel(view,x,y); }
    catch(const std::runtime_error &) { return; }
    throw std::runtime_error("truncated native DDS view accepted");
}

void check_regions() {
    constexpr unsigned width = 13, height = 7;
    std::mt19937 rng(804273);
    for (unsigned format = 1; format <= 5; ++format) {
        const auto words = format >= 4 ? width * height : 8 * (format == 1 ? 2 : 4);
        std::vector<std::uint32_t> payload(words);
        for (auto& word : payload) word = rng();
        const at1::dds::View image{width, height, format, payload};
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
            for (unsigned h = 1; h <= height - y; ++h) for (unsigned w = 1; w <= width - x; ++w) {
                // Sentinels on both ends detect writes outside the requested crop.
                std::vector<std::uint32_t> output(w * h + 2, 0xd42b9768u);
                at1::dds::decode_region(image, x, y, w, h, std::span(output).subspan(1, w * h));
                check(output.front() == 0xd42b9768u && output.back() == output.front(), "DDS crop overrun");
                for (unsigned row = 0; row < h; ++row) for (unsigned col = 0; col < w; ++col)
                    check(output[1 + row * w + col] == at1::dds::decode_texel(image, x + col, y + row),
                          "DDS crop differs from its texels");
            }
        }
    }
    const auto maximum = std::numeric_limits<std::uint32_t>::max();
    std::array<std::uint32_t, 4> block{};
    for (unsigned format = 1; format <= 5; ++format) {
        try {
            at1::dds::decode_region({maximum, maximum, format, block}, maximum - 2, maximum - 2, 2, 2, block);
            throw std::logic_error("out-of-range DDS region wrapped into the first block");
        } catch (const std::runtime_error&) {}
    }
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
        check_regions();
        std::puts("NATIVE_DDS_VIEW PASS");
    } catch(const std::exception &error) {
        std::fprintf(stderr,"NATIVE_DDS_VIEW FAIL: %s\n",error.what());
        return 1;
    }
}
