#pragma once

#include "../../engine/include/at1/effect_recipe.hpp"
#include "../../engine/include/at1/effect_mode5_recipe.hpp"
#include "../../engine/include/at1/effect_plain_recipe.hpp"
#include "at1_native_effect_assets.hpp"
#include "ps2/memory.hpp"

#include <cstring>
#include <type_traits>

namespace ps2::at1_effect_recipe_binding {
namespace recipe = ::at1::effect_recipe;
namespace model = ::at1::effect_author;
namespace assets = at1_native_effect_assets;

struct SceneClip {
    model::ClipTransform chart;
    // From the scene owner. nullopt means *known* no extra inherited scissor.
    // If the scene owner does not know its clip, do not call the binding.
    std::optional<model::Scissor> inherited;
};

enum class Refusal {
    none, call, actor, wave, scene, surface_layout, projection, hse_owner,
    hse_payload, image, recipe, allocation, mode5, plain, layered, opacity, horizontal_wave=wave, mode17=wave
};

template<class Input> struct BoundInput {
    model::Group group;
    Input input;
    ::at1::effect_projection::Matrix projection;
    // For a later owner of the ordered EE writes, not a lifetime handle.
    std::uint32_t effect_address;
    // +120 is shifted by the original HSE author into texture-coordinate
    // staging. The full +122 word is the loader's resource ID; the recipe's
    // legacy color_mask field carries only its low byte, not a material mask.
    std::uint16_t hse_texture_word, hse_resource_id;
    // This is a geometry/resource result, NOT a render admission receipt.
    // It leaves the per-part TEX/CLUT selector and indexed alpha policy,
    // exact sampling & fixed-function TEST/blend/depth state, and any scene
    // target/write-mask/allocator effects to their respective owners. Group
    // materials describe native draw policy, not exact retail TEST state.
};

template<class Input> struct BoundResult {
    std::optional<BoundInput<Input>> value;
    Refusal refusal{};
};
using Bound = BoundInput<recipe::WaveInput>;
using Result = BoundResult<recipe::WaveInput>;
using Mode5Result = BoundResult<recipe::Mode5Input>;
using PlainResult = BoundResult<recipe::PlainInput>;
using LayeredResult = BoundResult<recipe::LayeredInput>;

namespace detail {
inline std::span<const std::uint8_t> ram(std::uint64_t address, std::size_t size) noexcept {
    if (!address || address >= kRamSize || size > kRamSize-address) return {};
    return {PS2_RAM+address,size};
}

template<class T> inline T read(std::uint64_t address) noexcept {
    const auto src=ram(address,sizeof(T));
    return src.empty() ? T{} : recipe::detail::le<T>(src,0);
}

template<std::size_t N> inline bool copy(std::uint64_t address, std::array<std::uint8_t,N> &dst) noexcept {
    const auto src=ram(address,N);
    if (src.empty()) return false;
    std::memcpy(dst.data(),src.data(),N);
    return true;
}

struct Resources {
    const assets::Session &session;
    std::uint32_t table;
    std::int16_t animation;
    std::uint16_t resource_id;
    std::vector<std::uint8_t> hse;
    Refusal refusal{};

    bool snapshot_hse() {
        // 0x125dfc stores the result of 0x12a828 in actor+8. The latter
        // looks up actor+122 (u16) in this 32-slot registry. It allocates
        // separate spans of n*20, n*648, n*4 bytes under the same owner.
        // 0x12ae30 writes counts and per-group pointers into the selected
        // 648-byte row and roots the HSE allocation in owner+12.
        constexpr std::uint32_t registry=0x00c265e0;
        std::uint32_t owner=0;
        for (unsigned i=0;i<32;++i) {
            const auto slot=registry+20*i;
            if (read<std::uint32_t>(slot+4)!=table) continue;
            if (owner || read<std::uint16_t>(slot)!=resource_id) return false;
            owner=slot;
        }
        if (!owner || !table || resource_id>=414 || (table&15)) return false;
        const auto n=read<std::uint16_t>(owner+16);
        const auto arena=read<std::uint32_t>(owner+8), allocations=read<std::uint32_t>(owner+12);
        if (animation<0 || animation>=n || n>49 || (arena&15) || (allocations&15) ||
            ram(table,n*20u).empty() || ram(arena,n*648u).empty() || ram(allocations,n*4u).empty()) return false;
        const auto descriptor=std::uint64_t(table)+20u*animation;
        const auto row=std::uint64_t(arena)+648u*animation;
        const auto start=read<std::uint32_t>(std::uint64_t(allocations)+4u*animation);
        const auto commands=read<std::uint32_t>(descriptor+4);
        if (!start || (start&15) || commands!=std::uint64_t(start)+12 ||
            read<std::uint32_t>(descriptor+12)!=row+516 || read<std::uint32_t>(descriptor+16)!=row+4)
            return false;

        refusal=Refusal::hse_payload;
        const auto head=ram(start,12);
        if (head.empty() || head[0]!='H' || head[1]!='S' || head[2]!='E') return false;
        const auto cels=head[3], groups=head[4];
        const auto command_count=recipe::detail::le<std::uint16_t>(head,8);
        if (!cels || !groups || groups>127 || command_count>128 || cels>command_count ||
            cels!=read<std::uint8_t>(descriptor) || groups!=read<std::uint8_t>(descriptor+8)) return false;
        const auto aligned=[](unsigned v){return (v+3)&~3u;};
        const unsigned counts_at=12+aligned(command_count*10), parts_at=counts_at+aligned(groups);
        const auto counts=ram(std::uint64_t(start)+counts_at,groups);
        if (counts.empty() || !std::ranges::equal(counts,ram(row+516,groups))) return false;
        unsigned total=0;
        for (unsigned g=0;g<groups;++g) {
            if (counts[g]>127 || read<std::uint32_t>(row+4+4u*g)!=std::uint64_t(start)+parts_at+28u*total)
                return false;
            total+=counts[g];
        }
        const auto source=ram(start,parts_at+28u*total);
        if (source.empty()) return false;
        hse.assign(source.begin(),source.end());
        refusal=Refusal::none;
        return true;
    }

    static std::optional<::at1::hse_source::Pose> pose(void *p,const recipe::Actor &a) {
        auto &r=*static_cast<Resources *>(p);
        if (a.animation_table==r.table && a.animation==r.animation && a.cel>=0) {
            if (auto selected=::at1::hse_source::pose(r.hse,a.cel,a.image_slots)) return selected;
        }
        r.refusal=Refusal::hse_payload;
        return {};
    }
    static assets::Image image(void *p,std::uint16_t ordinal) {
        auto &r=*static_cast<Resources *>(p);
        if (const auto lease=r.session.lookup(assets::ImageId{ordinal})) return lease->image;
        r.refusal=Refusal::image;
        return {};
    }
};
// Only at the executable-pinned dispatcher hooks. There
// must be no yielding, guest mutation or deferred RAM lookup while binding.
// c.pc is not authoritative for an AOT label; use the hook, call ABI and
// stack-saved caller. These retail callers explicitly loaded VF20-23 before
// dispatch (0x1db8b8 / 0x130414); other paths have not established their source.
enum class Author { wave, mode5, plain, layered };
template<Author Kind> inline auto bind_author(const Cpu &c, SceneClip scene, const assets::Session &session,
                                             recipe::ProjectionBatch *replay) noexcept {
    using Input = std::conditional_t<Kind==Author::mode5,recipe::Mode5Input,
        std::conditional_t<Kind==Author::plain,recipe::PlainInput,
        std::conditional_t<Kind==Author::layered,recipe::LayeredInput,recipe::WaveInput>>>;
    using Output = BoundResult<Input>;
    using recipe::detail::le;
    const auto reject=[](Refusal reason) -> Output { return {{},reason}; };
    // Mode 5/layered set a0=s0 in their JAL delay slot. The direct call's
    // a0 is the actor, while s0 still owns the effect. Only the wave hook
    // arrives with a0/a1 prepared as effect/axis.
    const auto effect=c.r[Kind==Author::wave ? 4 : 16].w[0], gp=c.r[28].w[0], sp=c.r[29].w[0];
    if ((Kind==Author::wave && (c.r[4].d[0]!=effect || c.r[5].d[0]>1)) || c.r[16].d[0]!=effect ||
        c.r[28].d[0]!=gp || c.r[29].d[0]!=sp || (effect&7) || (sp&15)) return reject(Refusal::call);
    const auto caller=detail::read<std::uint64_t>(std::uint64_t(sp)+8);
    if (caller!=0x1db8e8 && caller!=0x130448) return reject(Refusal::call);

    std::array<std::uint8_t,264> effect_bytes{};
    std::array<std::uint8_t,160> actor_bytes{};
    if (!detail::copy(effect,effect_bytes)) return reject(Refusal::call);
    const auto actor=le<std::uint32_t>(effect_bytes,8);
    if ((actor&7) || !detail::copy(actor,actor_bytes)) return reject(Refusal::actor);
    auto input=[&] {
        if constexpr (Kind==Author::mode5) return recipe::read_mode5(effect_bytes,actor_bytes);
        else if constexpr (Kind==Author::plain) return recipe::read_plain(effect_bytes,actor_bytes);
        else if constexpr (Kind==Author::layered) return recipe::read_layered(effect_bytes,actor_bytes);
        else return recipe::read_wave(effect_bytes,actor_bytes);
    }();
    if (!input) return reject(Kind==Author::mode5 ? Refusal::mode5 : Kind==Author::plain ? Refusal::plain :
        Kind==Author::layered ? Refusal::layered : Refusal::wave);
    if constexpr (Kind==Author::plain || Kind==Author::layered) {
        // The source owner at 0x10df5c publishes its palette alpha policy
        // here. The ordinary surface and direct-HSE shortcuts inherit it;
        // they do not configure TEXA themselves. This is game-authored
        // state, never reconstructed from a GIF stream or GS register.
        constexpr auto opacity=0x00c26520u;
        if (detail::read<std::uint32_t>(opacity)!=128 || detail::read<std::uint32_t>(opacity+4)!=128 ||
            detail::read<std::uint32_t>(opacity+8)!=1) return reject(Refusal::opacity);
    }
    if constexpr (Kind==Author::wave) {
        if (c.r[5].d[0]!=unsigned(recipe::horizontal_wave_mode(input->mode,input->subtype)))
            return reject(Refusal::call);
    } else if constexpr (Kind==Author::plain) {
        if (!recipe::detail::bit(input->flags,10) || c.r[4].d[0]!=actor || c.r[5].d[0]!=1 ||
            c.r[6].d[0] || c.r[8].d[0] || c.r[7].sd[0]!=input->rotation_phase ||
            (input->mode!=0 && recipe::detail::bit(input->flags,13) && input->actor.material.rgba[3]!=128))
            return reject(Refusal::call);
    }

    std::array<std::uint8_t,18> globals{};
    if (gp<=26616 || !detail::copy(gp-26616,globals) ||
        !globals[0] || !scene.chart.width || !scene.chart.height) return reject(Refusal::scene);
    if (globals[1]!=unsigned(recipe::detail::bit(input->flags,9)) ||
        le<std::uint16_t>(globals,2)!=256 || le<std::uint16_t>(globals,4)!=256 ||
        globals[6]!=8 || globals[7]!=8) return reject(Refusal::surface_layout);
    auto clip=scene.inherited;
    if (le<std::int16_t>(globals,8)) {
        // 0x17ae20 / 0x179c84 program this box instead of inheriting it.
        clip=model::Scissor{le<std::int16_t>(globals,10),le<std::int16_t>(globals,12),
                            le<std::int16_t>(globals,14),le<std::int16_t>(globals,16)};
    }
    if (clip && (clip->left<0 || clip->top<0 || clip->right>2047 || clip->bottom>2047 ||
                 clip->left>clip->right || clip->top>clip->bottom)) return reject(Refusal::scene);
    ::at1::effect_projection::Matrix matrix{};
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
        matrix[col][row]=std::bit_cast<float>(c.vu0.vf[20+col].w[row]);
        if (!std::isfinite(matrix[col][row])) return reject(Refusal::projection);
    }
    try {
        const auto plan=[&] {
            if constexpr (Kind==Author::mode5) return recipe::plan_mode5(*input,true);
            else if constexpr (Kind==Author::plain) return recipe::plan_plain(*input,true);
            else if constexpr (Kind==Author::layered) return recipe::plan_layered(*input,true);
            else return recipe::plan_wave(*input,true);
        }();
        if (!plan) return reject(Refusal::recipe);
        const auto resource_id=le<std::uint16_t>(actor_bytes,122);
        detail::Resources res{session,input->actor.animation_table,input->actor.animation,
                              resource_id,{},Refusal::hse_owner};
        const bool direct_hse=[&] {
            if constexpr (Kind==Author::plain || Kind==Author::layered) {
                for (const auto *gen:{&plan->leading,&plan->middle,&plan->trailing})
                    if (std::ranges::any_of(gen->draws,[](const auto &draw){return draw.direct_hse;})) return true;
            }
            return false;
        }();
        const bool painted=[&] {
            if constexpr (Kind==Author::mode5) return plan->leading.paint || plan->trailing.paint;
            else return plan->leading.paint || plan->middle.paint || plan->trailing.paint;
        }();
        if ((painted || direct_hse) &&
            input->actor.animation>=0 && !res.snapshot_hse()) return reject(res.refusal);
        res.refusal=Refusal::none;
        recipe::Source source{scene.chart,true,clip,matrix,&res,detail::Resources::pose,detail::Resources::image};
        source.inherited_scissor=scene.inherited;
        if (direct_hse) {
            constexpr auto context=0x00d01850u;
            std::array<std::uint8_t,64> stored{};
            if (!detail::copy(context+208,stored) || detail::ram(context+1156,4).empty())
                return reject(Refusal::projection);
            recipe::Source::HseProjection projection{};
            for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
                const auto coefficient=le<float>(stored,16*col+4*row);
                if (!std::isfinite(coefficient)) return reject(Refusal::projection);
                projection.matrix[col][row]=coefficient;
            }
            projection.sprites=detail::read<std::uint32_t>(context+1156)!=0;
            source.hse_projection=projection;
        }
        auto group=[&] {
            if constexpr (Kind==Author::mode5) return recipe::compile_mode5(*input,source,replay);
            else if constexpr (Kind==Author::plain) return recipe::compile_plain(*input,source,replay);
            else if constexpr (Kind==Author::layered) return recipe::compile_layered(*input,source,replay);
            else return recipe::compile_wave(*input,source,replay);
        }();
        if (!group) return reject(res.refusal==Refusal::none ? Refusal::recipe : res.refusal);
        return Output{BoundInput<Input>{std::move(*group),*input,matrix,effect,le<std::uint16_t>(actor_bytes,120),resource_id},Refusal::none};
    } catch (...) {
        return reject(Refusal::allocation);
    }
}
} // namespace detail

inline Result bind_wave(const Cpu &c, SceneClip scene, const assets::Session &session,
                        recipe::ProjectionBatch *replay=nullptr) noexcept {
    return detail::bind_author<detail::Author::wave>(c,scene,session,replay);
}

inline Result bind_horizontal_wave(const Cpu &c, SceneClip scene, const assets::Session &session,
                                   recipe::ProjectionBatch *replay=nullptr) noexcept {
    const auto effect=std::uint64_t(c.r[4].w[0]);
    if (!recipe::horizontal_wave_mode(detail::read<std::uint32_t>(effect+20),detail::read<std::uint32_t>(effect+24)))
        return {{},Refusal::horizontal_wave};
    return bind_wave(c,std::move(scene),session,replay);
}

// Compatibility for the existing single-mode diagnostic consumer.
inline Result bind_mode17(const Cpu &c, SceneClip scene, const assets::Session &session,
                          recipe::ProjectionBatch *replay=nullptr) noexcept {
    if (detail::read<std::uint32_t>(std::uint64_t(c.r[4].w[0])+20)!=17)
        return {{},Refusal::mode17};
    return bind_horizontal_wave(c,std::move(scene),session,replay);
}

inline Mode5Result bind_mode5(const Cpu &c, SceneClip scene, const assets::Session &session,
                             recipe::ProjectionBatch *replay=nullptr) noexcept {
    return detail::bind_author<detail::Author::mode5>(c,scene,session,replay);
}

inline PlainResult bind_plain(const Cpu &c, SceneClip scene, const assets::Session &session,
                             recipe::ProjectionBatch *replay=nullptr) noexcept {
    return detail::bind_author<detail::Author::plain>(c,scene,session,replay);
}
inline LayeredResult bind_layered(const Cpu &c, SceneClip scene, const assets::Session &session,
                                 recipe::ProjectionBatch *replay=nullptr) noexcept {
    return detail::bind_author<detail::Author::layered>(c,scene,session,replay);
}
} // namespace ps2::at1_effect_recipe_binding
