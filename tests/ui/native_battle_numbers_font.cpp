#include "at1_battle_numbers_source.hpp"
#include <cassert>
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
std::uint16_t slow_ld16(std::uint32_t) { std::abort(); }
}
using namespace ps2;
namespace source=at1_battle_numbers_source::detail;
namespace numbers=at1::battle_numbers;
namespace proofs=source_memory_revision;

void initialize() {
    for (const auto [at,value] : std::array<std::array<unsigned,2>,12>{{
        {0x40c068,source::font},{source::font+20,source::alphabet},
        {0x56e288,0x3f800000},{0x56e28c,0x3f800000},{0x9680fc,0x3f800000},
        {0x968108,0x44d80000},{0x96810c,0x44e40000},{0x9680d8,0x6425},
        {0x94b1e4,0x44},{0x968110,0x118b58},{0x968160,0x117648},{0x970350,0x11b9e8}}})
        store_ram(at,value);
    constexpr char alphabet[]="0123456789+-*/:. ";
    copy_to_ram(source::alphabet,alphabet,sizeof alphabet);
    for (const auto kind : {numbers::Kind::stats,numbers::Kind::burst}) {
        const bool burst=kind==numbers::Kind::burst;
        const auto atlas=burst?0x49d6d8u:0x49da60u;
        for (unsigned i=0;i<11;++i) {
            const auto glyph=numbers::glyph(kind,i<10?char('0'+i):burst?'%':'/');
            const std::uint16_t sprite[]{785,std::uint16_t(glyph.u),std::uint16_t(glyph.v),
                std::uint16_t(glyph.u+glyph.width-1),std::uint16_t(glyph.v+glyph.height-1),
                std::uint16_t(glyph.width),std::uint16_t(glyph.height),0,0,0};
            copy_to_ram(atlas+i*sizeof sprite,sprite,sizeof sprite);
        }
    }
}

int main() {
    for(unsigned page=0;page<ram_write_pages::count;++page)
        assert(bool(ram_write_pages::load(page)&ram_write_pages::source)==proofs::watches_page(page));
    const auto stats=numbers::Kind::stats,burst=numbers::Kind::burst;
    const auto matches=source::font_source;
    const auto revision=[](proofs::Proof proof) { return proofs::revision(g_ram,proof); };
    const auto stats_proof=proofs::Proof::battle_stats_font,burst_proof=proofs::Proof::battle_burst_font;
    proofs::replace_ram(g_ram);initialize();
    constexpr unsigned unrelated=0x1b02000;
    bool complete=false;
    defer_ram_write(unrelated,1,[&](std::uint8_t *out) { *out=0x96;complete=true; });
    assert(matches(stats) && matches(burst) && !complete);
    for (unsigned i=0;i<10000;++i) assert(matches(stats) && matches(burst));

    assert(!complete);
    assert(*ram_access_range(unrelated,1)==0x96 && complete);

    // Controlled unnotified mutation distinguishes a warm cached proof from
    // another full table scan. Production stores and DMA must notify below.
    constexpr unsigned first=0x49da60;
    const auto saved=g_ram[first];
    const auto other=revision(burst_proof);
    g_ram[first]^=1;
    assert(matches(stats));
    scene_registry_revision::written_ram(first-1,2);
    assert(!matches(stats) && matches(burst));
    assert(revision(burst_proof)==other);
    store_ram(first,saved);assert(matches(stats));

    for (const auto kind : {stats,burst}) {
        const auto atlas=kind==burst?0x49d6d8u:0x49da60u;
        const auto unaffected=kind==burst?stats_proof:burst_proof;
        for (unsigned offset=0;offset<220;++offset) {
            const auto old=g_ram[atlas+offset];
            const auto prior=revision(unaffected);
            store_ram(atlas+offset,std::uint8_t(old^1));
            assert(!matches(kind));
            assert(matches(kind==burst?stats:burst) && revision(unaffected)==prior);
            store_ram(atlas+offset,old);assert(matches(kind));
        }
        // Last-byte overlap must invalidate, even when the write continues
        // past the admitted glyph table into an unrelated source descriptor.
        const auto old=g_ram[atlas+219];
        g_ram[atlas+219]^=1;
        scene_registry_revision::written_ram(atlas+219,2);
        assert(!matches(kind));store_ram(atlas+219,old);assert(matches(kind));
    }
    for (unsigned i=0;i<18;++i) {
        const auto old=g_ram[source::alphabet+i];
        store_ram(source::alphabet+i,std::uint8_t(old^1));
        assert(!matches(stats) && !matches(burst));
        store_ram(source::alphabet+i,old);assert(matches(stats) && matches(burst));
    }

    // Real font commits and live scales do not invalidate the immutable
    // glyph proof. A changed live scale/selector must still refuse immediately.
    const auto prior_stats=revision(stats_proof),prior_burst=revision(burst_proof);
    for (unsigned offset : {0u,28u,32u,36u}) store_ram(source::font+offset,123u);
    assert(matches(stats) && matches(burst));
    store_ram(0x56e288,0x40000000u);assert(!matches(stats) && !matches(burst));
    store_ram(0x56e288,0x3f800000u);assert(matches(stats) && matches(burst));
    store_ram(source::font+20,0u);assert(!matches(stats) && !matches(burst));
    store_ram(source::font+20,source::alphabet);assert(matches(stats) && matches(burst));
    assert(revision(stats_proof)==prior_stats && revision(burst_proof)==prior_burst);

    // Replacing RAM at the same host address invalidates all admissions.
    g_ram[first]^=1;proofs::replace_ram(g_ram);assert(!matches(stats));
    store_ram(first,saved);assert(matches(stats));
    // An untracked borrowed RAM image is always validated live.
    proofs::replace_ram(nullptr);assert(matches(stats));
    g_ram[first]^=1;assert(!matches(stats));g_ram[first]=saved;assert(matches(stats));
    proofs::replace_ram(g_ram);assert(matches(stats) && matches(burst));
    std::cout<<"battle font proofs: warm reuse, every bound byte, overlap, live state and RAM replacement\n";
}
