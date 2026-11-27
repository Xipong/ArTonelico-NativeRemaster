#pragma once

#include "../../engine/include/at1/battle_particle_source.hpp"
#include "at1_native_effect_assets.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_battle_particle_binding {
namespace source = ::at1::battle_particle_source;
namespace model = source::model;
namespace assets = at1_native_effect_assets;
using assets::eff1_id;

// Retail pool layout, independent of GIF and the draw index. Slot addresses
// are lookup keys only; none is ever exported as a motion ID.
inline constexpr std::uint32_t pool_offset=0x10000, record_bytes=192;
struct PoolSlot {
    std::uint32_t pool, record, countdown;
};
inline bool ram_span(std::uint64_t address, std::uint32_t bytes, std::uint32_t alignment) noexcept {
    return address && !(address&(alignment-1)) && address<=kRamSize-bytes;
}
inline std::optional<PoolSlot> pool_slot(std::uint64_t pool, std::uint64_t index) noexcept {
    if (!ram_span(pool,56,4) || index>=ld32(pool+8)) return {};
    const auto counters=ld32(pool), records=ld32(pool+4);
    if (!ram_span(counters,4,4) || !ram_span(records,record_bytes,16)) return {};
    const auto countdown=counters+4*index, record=records+record_bytes*index;
    if (!ram_span(countdown,4,4) || !ram_span(record,record_bytes,16)) return {};
    return PoolSlot{static_cast<std::uint32_t>(pool),static_cast<std::uint32_t>(record),
                    static_cast<std::uint32_t>(countdown)};
}
// 0x162b60 writes the source emitter's duration into this ring slot, then
// 0x162b64 unconditionally resets age, even on an occupied slot.
inline std::optional<PoolSlot> spawning_slot(const Cpu &c) noexcept {
    const auto sp=c.r[29].d[0];
    if (!ram_span(sp,52,16)) return {};
    const auto pool=ld32(sp+48);
    if (!ram_span(pool,56,4)) return {};
    auto slot=pool_slot(pool,ld32(pool+12));
    if (!slot || slot->record!=c.r[20].d[0] || slot->countdown!=c.r[15].d[0]) return {};
    return slot;
}
// 0x163400 visits one active source particle and increments its age; s5 is
// the pool metadata, s2 the source update index, s0 its actual record.
inline std::optional<PoolSlot> updating_slot(const Cpu &c) noexcept {
    auto slot=pool_slot(c.r[21].d[0],c.r[18].d[0]);
    if (!slot || slot->record!=c.r[16].d[0]) return {};
    return slot;
}

// Hook only at the pinned 0x1622bc entry from 0x12f948. This does not use
// Cpu::pc (not authoritative in generated code), a packet cursor, or DMA.
// Bind on the author thread; scene clip and target order come from its owner.
struct BoundParticle {
    std::uint16_t image;
    std::uint8_t draw_mode;
    source::Particle particle;
};

inline std::optional<BoundParticle> read_record(std::uint64_t address) noexcept {
    if (!address || (address&15) || address>kRamSize-192) return {};
    const auto p=static_cast<std::uint32_t>(address);
    const auto image=ld16(p+8);
    const auto draw_mode=ld8(p+12);
    if (image>=0x1055 || draw_mode>127) return {};
    const auto real=[p](unsigned off) { return std::bit_cast<float>(ld32(p+off)); };
    const auto uv=[p](unsigned off) { return std::bit_cast<std::int32_t>(ld32(p+off)); };
    source::Particle out{{real(0xb0),real(0xb4),real(0xb8),real(0xbc)},
        real(0x10),real(0x70),real(0x74),{uv(0x60),uv(0x64),uv(0x68),uv(0x6c)},{}};
    for (unsigned i=0;i<out.tint.size();++i) {
        const auto word=ld32(p+0x40+4*i);
        if (word>255) return {};
        out.tint[i]=static_cast<std::uint8_t>(word);
    }
    if (!out.tint[3]) return {};
    return BoundParticle{image,draw_mode,out};
}

inline std::optional<BoundParticle> read(const Cpu &c) noexcept {
    const auto sp=c.r[29].d[0];
    if (c.r[31].d[0]!=0x12f950 || !sp || (sp&15) || sp>kRamSize-8 || ld64(sp)!=0x12f230) return {};
    const auto input=read_record(c.r[5].d[0]);
    return input && input->draw_mode==3 && !ld32(0x00c26aa0) ? input : std::nullopt;
}

enum class DrawOwner { battle_sorter, particle_list };
struct ProjectedCall {
    BoundParticle input;
    float cosine;
    DrawOwner owner;
    std::uint8_t fog;
};

// 0x1626e8, after original cosf, before any UV/XYZ write or transfer of
// this primitive. The leaf reserved 11 qwords; s0 now points at that record
// and s1 is the particle. Recover the actual caller ABI from saved SP, not
// from the texture writer's RA (which is a local upload/flush continuation).
inline std::optional<ProjectedCall> read_rotated_call(const Cpu &c) noexcept {
    const auto sp=c.r[29].d[0], record=c.r[17].d[0];
    const auto fog=c.r[19].d[0];
    if (c.r[31].d[0]!=0x1626e8 || !sp || (sp&15) || sp>kRamSize-112 || (fog&15) || fog>4080 ||
        ld64(sp+64)!=record) return {};
    const auto ret=ld64(sp+104);
    DrawOwner owner;
    std::uint64_t ctx;
    if (ret==0x12f950 && sp<=kRamSize-120 && ld64(sp+112)==0x12f230) {
        owner=DrawOwner::battle_sorter;
        ctx=ld64(sp+72); // sorter s1
    } else if (ret==0x163658 && ld64(sp+72)==record) {
        owner=DrawOwner::particle_list;
        ctx=ld64(sp+80); // list writer s2 (s0/s1 both identify the particle)
    } else return {};
    const auto packet=c.r[16].d[0];
    // EE addresses scratch at 0x70000000; DMA MADR uses the 0x80000000 alias.
    if (!ctx || (ctx&7) || ctx>kRamSize-104 || (packet&15) || packet<kScratchpadBase ||
        packet>kScratchpadBase+kScratchpadSize-176 || (packet&0x1fffu)>0x2000-176 ||
        ld32(ctx)!=packet+176 || (ld32(ctx+100)&0x80000000u)) return {};
    auto input=read_record(record);
    if (!input || c.r[18].d[0]!=input->image || c.r[20].d[0]!=input->image ||
        ld32(0x00c26520+44)!=input->draw_mode) return {};
    const auto n=ld32(ctx+48), base=ld32(ctx+4);
    if (n<11 || n>=512 || (base!=kScratchpadBase && base!=kScratchpadBase+0x2000u) ||
        packet<base || packet+176>base+0x2000) return {};
    return ProjectedCall{*input,std::bit_cast<float>(c.f[0]),owner,static_cast<std::uint8_t>(fog>>4)};
}

// The existing Hypnos cut remains its qualified narrow subset. Authorship
// alone does not qualify the effective GS state of other calls.
inline std::optional<ProjectedCall> read_projected_call(const Cpu &c) noexcept {
    auto call=read_rotated_call(c);
    if (!call || call->owner!=DrawOwner::battle_sorter || call->input.draw_mode!=3 ||
        call->fog!=255 || ld32(0x00c26aa0)) return {};
    return call;
}

// Owned pre-GIF primitive + original asset. The mode is the selected guest
// material recipe, not yet a promise about effective renderer state; the
// consumer must prove the actual blend/depth/target and palette version.
struct AuthoredRotated {
    assets::RgbaLease original;
    std::array<model::SpriteVertex,4> vertices;
    std::array<std::uint8_t,4> tint;
    DrawOwner owner;
    std::uint8_t draw_mode, fog;
};

[[nodiscard]] inline std::optional<AuthoredRotated> author_rotated(const Cpu &c, const assets::Session &session) noexcept {
    const auto call=read_rotated_call(c);
    if (!call) return {};
    auto original=session.resident_tim2(assets::ImageId{call->input.image});
    if (!original) return {};
    const auto &p=call->input.particle;
    const auto &image=*std::get<model::Image::Rgba>(original->material.pixels);
    if (p.uv16[2]>16*static_cast<std::int32_t>(image.width) || p.uv16[3]>16*static_cast<std::int32_t>(image.height)) return {};
    const auto quad=source::vertices(p,call->cosine);
    if (!quad) return {};
    return AuthoredRotated{std::move(*original),*quad,p.tint,call->owner,call->input.draw_mode,call->fog};
}

} // namespace ps2::at1_battle_particle_binding
