#include "at1_battle_materials.hpp"
#include <cassert>
#include <cstdint>

int main() {
    namespace bm=at1::battle_materials;
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    for(const auto &sheet:bm::sheets) {
        at1::resources::SourceAsset asset;
        asset.asset_id="checked-original";
        asset.container=bm::container;
        asset.original_name=std::string(sheet.path)+".lzr";
        catalog->assets.push_back(std::move(asset));
    }
    bm::sources.publish(catalog);
    for(unsigned i=0;i<bm::slots.size();++i) {
        const auto &rect=bm::slots[i];
        const auto &sheet=bm::sheets[unsigned(rect.atlas)];
        assert(rect.x+rect.width<=(1u<<sheet.width_bits));
        assert(rect.y+rect.height<=(1u<<sheet.height_bits));
        assert(!bm::original(i));
    }
    bm::battle_resource_served=true;
    auto selected=bm::original(bm::names);
    assert(selected && selected.get()==&catalog->assets[unsigned(bm::Atlas::names)]);
    for(unsigned i=0;i<bm::slots.size();++i) {
        const auto asset=bm::original(i);
        assert(asset && bm::owns(i,*asset));
        for(unsigned j=0;j<bm::slots.size();++j)
            assert(bm::owns(j,*asset)==(bm::slots[j].atlas==bm::slots[i].atlas));
    }
    // Remount changes only later source choices. A queued caption keeps its
    // exact package record; no render-side publication can replace its witness.
    bm::sources.publish(nullptr);
    catalog.reset();
    assert(selected->original_name=="res/TIM/battle/AT_BATTLE.tm2.lzr");
    assert(!bm::original(bm::names));
    auto unrelated=std::make_shared<at1::resources::SourceCatalog>();
    auto foreign=*selected;foreign.container="fpack/unrelated.fp";
    unrelated->assets.push_back(std::move(foreign));bm::sources.publish(unrelated);
    assert(!bm::original(bm::names));
}
