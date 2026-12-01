#include "at1_battle_materials.hpp"
#include <cassert>
#include <cstdint>

using namespace at1;

int main() {
    namespace bm = battle_materials;
    assert(!bm::active);
    assert(!std::atomic_load(&bm::materials));
    assert(!bm::requested("","table","1","1","1","1"));
    assert(!bm::requested("catalog","","0","0","0","0"));
    assert(bm::requested("catalog","table","","","",""));
    assert(bm::requested("catalog","","","1","",""));
    assert(bm::requested("catalog","","1","","",""));
    assert(bm::requested("catalog","","","","1",""));
    assert(bm::requested("catalog","","","","","1"));
    bm::Materials jpn, russian;
    for (unsigned i = 0; i < bm::slots.size(); ++i) {
        const auto &rect = bm::slots[i];
        const auto &sheet = bm::sheets[unsigned(rect.atlas)];
        const auto tex0 = (std::uint64_t(sheet.psm)<<20) |
            (std::uint64_t(sheet.width_bits)<<26) | (std::uint64_t(sheet.height_bits)<<30);
        const auto u0 = rect.x*16+8, v0 = rect.y*16+8;
        const auto u1 = (rect.x+rect.width)*16+8, v1 = (rect.y+rect.height)*16+8;
        assert(rect.x + rect.width <= (1u << sheet.width_bits));
        assert(rect.y + rect.height <= (1u << sheet.height_bits));
        assert(bm::caption(tex0, u0,v0,u1,v1) == i);
        assert(bm::caption(tex0, u0+1,v0,u1,v1) == bm::no_caption);
        assert(bm::caption(tex0, u0,v0,u1,v1-1) == bm::no_caption);
        assert(bm::caption(tex0, u1,v1,u0,v0) == bm::no_caption);
        assert(bm::caption(tex0 & ~(std::uint64_t{63}<<20), u0,v0,u1,v1) == bm::no_caption);
        const auto high_tex0 = (tex0 & ~(std::uint64_t{63}<<20)) |
            (std::uint64_t(sheet.psm==0x13 ? 0x1b : 0x24)<<20);
        assert(bm::caption(high_tex0, u0,v0,u1,v1) == i);
        const auto high_high_tex0 = (tex0 & ~(std::uint64_t{63}<<20)) | (std::uint64_t{0x2c}<<20);
        assert(bm::caption(high_high_tex0,u0,v0,u1,v1) == (sheet.psm==0x14 ? i : bm::no_caption));

        resources::SourceAsset asset{};
        asset.asset_id = "fixture";
        asset.original_name = std::string(sheet.path)+".lzr";
        asset.container = bm::container;
        assert(bm::owns(i, asset));
        for (unsigned j = 0; j < bm::slots.size(); ++j)
            assert(bm::owns(j, asset) == (bm::slots[j].atlas==rect.atlas));
        asset.container = "fpack/unrelated.fp";
        assert(!bm::owns(i, asset));

        assert(!jpn.find(i));
        auto &canvas = russian.rows[i];
        canvas = {0, 0, rect.width, rect.height, {}, 4};
        canvas.rgba.resize(std::size_t(rect.width)*rect.height*16);
        assert(russian.find(i) == &canvas);
        canvas.width += 1;
        assert(!russian.find(i));
        canvas.width = rect.width;
    }
    auto edited = russian;
    edited.rows[bm::names].rgba[1] = 0x80ffffffu;
    for (unsigned i = 0; i < bm::slots.size(); ++i)
        assert((edited.find(i)->rgba != russian.find(i)->rgba) == (i==bm::names));
}
