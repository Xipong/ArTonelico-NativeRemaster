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
    constexpr std::string_view locale_keys[]{
        "dac1a02e5ffabe03-4514c7b761160214-000021d4",
        "3de99bceacf70448-4514c7b761160214-000021e4",
        "3de99bceacf70448-4514c7b761160214-000021ec"
    };
    for(auto key:locale_keys) {
        for(unsigned i=0;i<10;++i)assert(bm::localized_command_slot(i,key,128,256));
        assert(!bm::localized_command_slot(bm::names,key,128,256));
        assert(!bm::localized_command_slot(bm::no_caption,key,128,256));
        assert(!bm::localized_command_slot(0,key,64,256));
        assert(!bm::localized_command_slot(0,key,128,128));
    }
    assert(!bm::localized_command_slot(0,"asset-fake",128,256));
    assert(!bm::localized_command_slot(0,"dac1a02e5ffabe03-0000000000000000-000021d4",128,256));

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
