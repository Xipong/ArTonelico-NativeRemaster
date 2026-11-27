#pragma once

#include "effect_author.hpp"
#include "../../../runtime/include/ps2/fpu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>

namespace at1::battle_particle_source {

namespace model = effect_author;


// Retail 2f0a3fe2: the rotated branch of 0x1622bc. The battle sorter
// 0x12ed1c case 11 passes the simulation record after projecting its center.
// These are source values, not packed vertices or recovered GIF state.
struct Particle {
    std::array<float,4> center; // projected X/Y/Z, undivided W
    float angle, half_x, half_y;
    std::array<std::int32_t,4> uv16; // low U, low V, high U, high V
    std::array<std::uint8_t,4> tint;
};

// Evaluate the original cosf operation independently of transport. Retaining
// this seam permits exact source arithmetic instead of assuming host libm
// agrees at the original 1/16-pixel quantization boundary.
inline std::optional<std::array<model::SpriteVertex,4>> vertices(const Particle &p, float cosine) {
    namespace fp = ps2::fp;
    const auto word=[](float v) { return std::bit_cast<std::uint32_t>(v); };
    const auto fixed=[](std::uint32_t v) { return std::bit_cast<std::int32_t>(fp::to_fixed(v,4)); };
    if (!p.tint[3] || !(p.center[3]>0) || !(p.half_x>0) || !(p.half_y>0) ||
        !std::isfinite(p.angle) || !fp::key(word(p.angle)) || !std::isfinite(p.half_x) ||
        !std::isfinite(p.half_y) || !std::ranges::all_of(p.center,[](float v){return std::isfinite(v);})) return {};
    const auto [u0,v0,u1,v1]=p.uv16;
    if (u0<0 || v0<0 || u0>=u1 || v0>=v1 || u1>0x3fff || v1>0x3fff) return {};
    if (!(cosine>=-1.f && cosine<=1.f)) return {};
    const auto q=fp::div(fp::kOne,word(p.center[3]));
    if (q.invalid) return {};
    const auto x=fp::mul(word(p.half_x),q.value), y=fp::mul(word(p.half_y),q.value);
    std::uint32_t fcr{};
    const auto mul=[&](auto a,auto b) { return fp::ee::mul(fcr,a,b); };
    const auto add=[&](auto a,auto b) { return fp::ee::add(fcr,a,b); };
    const auto sub=[&](auto a,auto b) { return fp::ee::sub(fcr,a,b); };
    const auto negative=[](auto a) { return a^fp::kSign; };
    const auto cw=word(cosine);
    auto sw=fp::sqrt(sub(fp::kOne,mul(cw,cw)));
    if (p.angle<0) sw=negative(sw);
    const auto cx=mul(cw,x), cy=mul(cw,y), sx=mul(sw,x), sy=mul(sw,y);
    const std::array<std::array<std::uint32_t,2>,4> delta{{
        {sub(sy,cx),sub(negative(sx),cy)}, {add(cx,sy),sub(sx,cy)},
        {sub(negative(cx),sy),sub(cy,sx)}, {sub(cx,sy),add(sx,cy)}
    }};
    const auto z16=fixed(word(p.center[2]));
    if (z16<0 || p.center[2]>=16777216.f) return {};
    std::array<model::SpriteVertex,4> out;
    for (unsigned i=0;i<out.size();++i) {
        const auto px=fixed(fp::add(word(p.center[0]),delta[i][0]));
        const auto py=fixed(fp::add(word(p.center[1]),delta[i][1]));
        if (px<0 || px>65535 || py<0 || py>65535) return {};
        out[i]={px,py,z16>>4,(i&1)?u1:u0,(i&2)?v1:v0};
    }
    const auto area=[](const auto &a,const auto &b,const auto &c) {
        return std::int64_t(b.x16-a.x16)*(c.y16-a.y16)-std::int64_t(b.y16-a.y16)*(c.x16-a.x16);
    };
    const auto a=area(out[0],out[1],out[2]), b=area(out[1],out[3],out[2]);
    if (!a || !b || ((a>0)!=(b>0))) return {};
    return out;
}

// This is the qualified material, not premultiplied Material::Blend::additive.
// Decode/filter raw RGBA channels independently;
// modulation is floor(texel*tint/128), saturated to 255, F=255 multiplies RGB
// by 255/256, then the color write is saturating Cd + floor(Cs * As / 128).
// Alpha-test FB_ONLY must not discard color, and RGB24 preserves dest alpha.
// Depth compare is GEQUAL, read-only.
struct Evaluation {
    Particle particle;
    float cosine;
    // Allocated only by the authenticated source birth. The rotated writer
    // emits exactly one quad for this particle, so the same unique token also
    // names that sole primitive (not its order in the sorted output).
    std::uint64_t motion_birth{};
};
struct BoundEvaluation { const Evaluation *geometry; const model::Image *image; };

namespace detail {
template<class Select>
inline std::optional<model::Group> author_sequence(model::ClipTransform chart, std::optional<model::Scissor> scissor,
        std::size_t count, Select select) {
    if (!chart.width || !chart.height || !count || count>128 ||
        (scissor && (scissor->left>scissor->right || scissor->top>scissor->bottom))) return {};
    model::Group batch;
    batch.surfaces.push_back({chart});
    batch.passes.reserve(count);
    const model::Image *previous{};
    const model::RgbaImage *atlas{};
    for (std::size_t i=0;i<count;++i) {
        const auto [geometry,image]=select(i);
        if (!geometry || !image) return {};
        if (image!=previous) {
            const auto *rgba=std::get_if<model::Image::Rgba>(&image->pixels);
            if (!rgba || !*rgba || !(*rgba)->width || !(*rgba)->height || !image->generation || !image->linear ||
                image->sampling!=model::Image::Sampling::straight_alpha128 ||
                std::uint64_t((*rgba)->width)*(*rgba)->height!=(*rgba)->pixels.size()) return {};
            const auto found=std::ranges::find(batch.images,image->ordinal,&model::Image::ordinal);
            if (found==batch.images.end()) {
                if (batch.images.size()==64) return {}; // consumer's image binding bound
                batch.images.push_back(*image);
            } else if (found->generation!=image->generation || found->pixels!=image->pixels) {
                return {}; // same group-local ordinal cannot name two immutable versions
            }
            previous=image;
            atlas=rgba->get();
        }
        const auto &[p,cosine,motion_birth]=*geometry;
        const auto quad=vertices(p,cosine);
        if (!quad || std::uint32_t(p.uv16[2])>16ull*atlas->width ||
            std::uint32_t(p.uv16[3])>16ull*atlas->height) return {};
        const auto material=model::Material::from_alpha128_tint(p.tint,model::Material::Blend::modulated_add_rgb,255);
        const auto part=motion_birth ? (std::uint64_t{0x505254}<<32)|motion_birth : 0;
        batch.passes.emplace_back(model::ImageQuad{0,image->ordinal,*quad,material,scissor,part,motion_birth});
    }
    return batch;
}
} // namespace detail

inline std::optional<model::Group> author(model::ClipTransform chart, std::optional<model::Scissor> scissor,
        const model::Image &image, std::span<const Evaluation> particles) {
    return detail::author_sequence(chart,scissor,particles.size(),[&](auto i) {
        return BoundEvaluation{&particles[i],&image};
    });
}

// Same recipe and draw order, with distinct immutable images. The caller
// still has to prove a contiguous transport range and compatible live state.
inline std::optional<model::Group> author_ordered(model::ClipTransform chart, std::optional<model::Scissor> scissor,
        std::span<const BoundEvaluation> particles) {
    return detail::author_sequence(chart,scissor,particles.size(),[&](auto i) { return particles[i]; });
}

} // namespace at1::battle_particle_source
