#pragma once
#include "at1_hud_packets.hpp"
#include "at1_texture_manager.hpp"
#include "source_memory_revision.hpp"

namespace ps2::at1_ui_texture_source {
// Exact retail 1147E8 owner, including its material/residency calls and the
// complete non-yielding sprite writer. Guest writes invalidate this cold
// proof through the shared source-memory boundary.
inline bool source_matches() noexcept {
    constexpr unsigned first=0x1147e8, bytes=0x240, expected=0xed6e6f28;
    constexpr auto proof=source_memory_revision::Proof::ui_texture;
    static_assert(source_memory_revision::covers_code(proof,first,bytes));
    static source_memory_revision::CachedCheck check;
    return check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
        unsigned hash=2166136261u;
        for (unsigned i=0;i<bytes;++i) hash=(hash^PS2_RAM[first+i])*16777619u;
        return hash==expected;
    });
}
inline ::at1::hud_packets::TextureSource capture(std::uint32_t index,std::uint64_t tex0) noexcept {
    constexpr auto first=at1_texture_manager::descriptors, stride=at1_texture_manager::stride;
    if (index>(kRamSize-first-stride)/stride || !source_matches()) return {};
    const auto descriptor=first+stride*index;
    if (ld64(descriptor+32)!=tex0) return {};
    return {tex0,{descriptor,0,0},at1_texture_manager::palette_source(descriptor,tex0)};
}
} // namespace ps2::at1_ui_texture_source
