#include "at1_battle_materials.hpp"
#include "../upstream/runtime/runtime/src/render/gpu/display/caption_arena.hpp"
#include <cassert>
#include <cstdint>
#include <iostream>

static const at1::resources::SourceAsset *legacy_original(unsigned slot,
        const at1::resources::SourceCatalog &catalog,std::uint64_t &checks) {
    for(const auto &asset:catalog.assets) {
        ++checks;
        if(at1::battle_materials::owns(slot,asset))return &asset;
    }
    return nullptr;
}

static void fallback_rasters() {
    namespace ui=at1::native_ui;
    ps2::renderer::gpu::detail::CaptionArena arena;
    std::array<std::array<unsigned,64>,4> rows{};
    std::array<unsigned,64> storage{};
    auto publish=[&](unsigned transient,bool replaced=false) {
        std::size_t written=0;
        arena.upload(storage.size(),transient,replaced,rows,[&](std::size_t offset,const auto &pixels) {
            assert(offset>=transient && offset+pixels.size()<=storage.size());
            std::copy(pixels.begin(),pixels.end(),storage.begin()+offset);
            written+=pixels.size();
        });
        std::fill_n(storage.begin(),transient,0xdeadbeefu);
        arena.finish();
        return written;
    };
    ui::Canvas a{0,0,1,1,std::vector<unsigned>(16,0x80765432u),4};
    ui::Canvas b{0,0,2,1,std::vector<unsigned>(32,0x80345678u),4};
    a.retain_caption();b.retain_caption();
    arena.record(0,a.caption);arena.finish(); // no physical submission
    rows[1][6]=2;rows[0][32]=ui::neutral_tint;rows[3][32]=0x40404040u;
    for(unsigned turn=0;turn<32;++turn) {
        arena.record(0,a.caption);arena.record(2,b.caption);arena.record(3,a.caption);
        assert(arena.pending_words()==48 && publish(16)==(turn ? 0u : 48u));
        assert(rows[1][6]==2 && rows[0][6]==rows[3][6]);
        assert(std::equal(a.pixels().begin(),a.pixels().end(),storage.begin()+rows[0][6]));
        assert(std::equal(b.pixels().begin(),b.pixels().end(),storage.begin()+rows[2][6]));
        assert(ui::tint_pixel(storage[rows[3][6]],rows[3][32])==0x403b2a19u);
    }
    // Transient-only pressure overwrites the previous tail. The next turn
    // must re-admit the image, as it must after a buffer replacement.
    assert(!publish(64));
    arena.record(0,a.caption);assert(publish(0)==16 && storage[rows[0][6]]==0x80765432u);
    std::weak_ptr<const ui::CaptionRaster> old=a.caption;
    arena.record(0,a.caption);a.caption.reset();assert(!old.expired());
    storage.fill(0);
    assert(publish(0,true)==16 && storage[rows[0][6]]==0x80765432u && old.expired());
}

int main() {
    fallback_rasters();
    namespace bm=at1::battle_materials;
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    constexpr unsigned unrelated=20;
    for(unsigned i=0;i<unrelated;++i)
        catalog->assets.push_back({"other-original","fpack/other.fp","other.tm2.lzr",i,0,0,{}});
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
    assert(selected && selected.get()==&catalog->assets[unrelated+unsigned(bm::Atlas::names)]);
    for(unsigned i=0;i<bm::slots.size();++i) {
        const auto asset=bm::original(i);
        assert(asset && bm::owns(i,*asset));
        for(unsigned j=0;j<bm::slots.size();++j)
            assert(bm::owns(j,*asset)==(bm::slots[j].atlas==bm::slots[i].atlas));
    }
    // The production entry point receives the same authored 21 caption slots
    // repeatedly. Compare each selected record to the original inventory scan,
    // counting actual predicate evaluations rather than asserting elapsed time.
    const auto warm=bm::source_bindings().work();
    std::uint64_t legacy_checks=0;
    constexpr unsigned rounds=4096;
    for(unsigned frame=0;frame<rounds;++frame)for(unsigned slot=0;slot<bm::slots.size();++slot)
        assert(bm::original(slot).get()==legacy_original(slot,*catalog,legacy_checks));
    const auto &work=bm::source_bindings().work();
    assert(work.requests-warm.requests==rounds*bm::slots.size() &&
           work.catalog_scans==warm.catalog_scans && work.asset_checks==warm.asset_checks &&
           work.publications==warm.publications && work.reused-warm.reused==rounds*bm::slots.size());
    std::cout<<"battle_source_bindings requests="<<work.requests-warm.requests
             <<" baseline_asset_checks="<<legacy_checks<<" retained_asset_checks="<<work.asset_checks-warm.asset_checks
             <<" retained_catalog_scans="<<work.catalog_scans-warm.catalog_scans<<'\n';
    assert(!bm::original(unsigned(bm::slots.size())));
    bm::sources.publish(catalog);
    assert(bm::original(bm::names)==selected && bm::source_bindings().work().asset_checks==warm.asset_checks);

    // A replacement may omit an atlas. Its negative selection is reusable,
    // while prior submitted captions still own their exact original record.
    auto replacement=std::make_shared<at1::resources::SourceCatalog>(*catalog);
    replacement->assets.erase(replacement->assets.begin()+unrelated+unsigned(bm::Atlas::headings));
    bm::sources.publish(replacement);
    const auto replaced=bm::original(bm::names);
    assert(replaced && replaced!=selected && selected->original_name==replaced->original_name);
    assert(!bm::original(bm::headings));
    const auto missing=bm::source_bindings().work();
    for(unsigned i=0;i<1024;++i)assert(!bm::original(bm::headings));
    assert(bm::source_bindings().work().asset_checks==missing.asset_checks &&
           bm::source_bindings().work().catalog_scans==missing.catalog_scans);
    bm::sources.publish(std::make_shared<const at1::resources::SourceCatalog>());
    for(unsigned i=0;i<bm::slots.size();++i)assert(!bm::original(i));
    // Remount changes only later source choices. A queued caption keeps its
    // exact package record; no render-side publication can replace its witness.
    bm::sources.publish(nullptr);
    catalog.reset();
    assert(selected->original_name=="res/TIM/battle/AT_BATTLE.tm2.lzr");
    assert(!bm::original(bm::names));
    auto foreign_catalog=std::make_shared<at1::resources::SourceCatalog>();
    auto foreign=*selected;foreign.container="fpack/unrelated.fp";
    foreign_catalog->assets.push_back(std::move(foreign));bm::sources.publish(foreign_catalog);
    assert(!bm::original(bm::names));

    // Explicit source withdrawal releases both the binding table and observer,
    // even before another publication is observed. Restoring served permission
    // must rebuild the table and must not confuse its empty values with a hit.
    auto gated=std::make_shared<at1::resources::SourceCatalog>();
    gated->assets.push_back(*selected);
    bm::sources.publish(gated);
    assert(bm::original(bm::names));
    bm::battle_resource_served=false;
    assert(!bm::original(bm::names));
    bm::battle_resource_served=true;
    assert(bm::original(bm::names));
    const std::weak_ptr<const at1::resources::SourceCatalog> retired=gated;
    bm::sources.publish(nullptr);gated.reset();
    assert(!retired.expired());
    bm::battle_resource_served=false;
    assert(!bm::original(bm::names) && retired.expired());
}
