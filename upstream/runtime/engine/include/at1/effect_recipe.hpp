#pragma once

#include "effect_author.hpp"
#include "effect_projection.hpp"
#include "effect_modes.hpp"
#include "../../../runtime/include/ps2/fpu.hpp" // pure EE arithmetic; no guest state

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>
#include <utility>

namespace at1::effect_recipe {

// Retail 2f0a3fe2, the shared wave author. This describes 0x17f244
// (a1 selects the band axis), not dispatcher setup/teardown, guest scheduling or permission to
// skip the call. It reads no live memory and emits no packets.
namespace model = effect_author;
constexpr unsigned mode17_slots = 8; // four eight-word arrays in the callee frame

struct SourceMaterial {
    std::array<std::uint8_t,4> rgba{};
    std::uint8_t blend{}, alpha_test{}; // original actor selectors

    constexpr std::optional<model::Material> resolve() const noexcept {
        using Blend = model::Material::Blend;
        if (blend!=1 && blend!=3) return {};
        // Preserve the native translation: actor alpha_test is not a decoded
        // comparison, and HSE's resource ID is not a color write mask.
        return model::Material{{rgba[0]/128.f,rgba[1]/128.f,rgba[2]/128.f,std::min(1.f,rgba[3]/128.f)},
            blend==3 ? Blend::additive : Blend::source_over};
    }
};

struct Actor {
    std::uint32_t animation_table{}; // decoded resource lookup key, not a texture ID
    std::array<std::int16_t,32> image_slots{};
    std::int16_t animation{}, cel{}, x{}, y{}, rotation{};
    std::int32_t z{};
    float sx{}, sy{};
    std::uint32_t flags{};
    SourceMaterial material;
    std::uint8_t color_mask{};
    std::int16_t pivot_x{},pivot_y{}; // projected HSE rotation pivot, actor +134/+136
};
struct Layer {
    std::int32_t phase{}, amplitude{};
    float sx{}, sy{};
    std::uint8_t alpha{};
};
struct WaveInput {
    Actor actor;
    std::int8_t count{};
    std::uint64_t flags{};
    std::uint8_t blend{};
    std::array<Layer,mode17_slots> layers{};
    std::uint32_t mode{17}, subtype{};
};
using HorizontalWaveInput = WaveInput;
using Mode17Input = WaveInput;

namespace detail {
namespace fp = ps2::fp;
template<class T> inline T le(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    std::uint64_t value{};
    for (unsigned i=0; i<sizeof(T); ++i) value|=std::uint64_t(bytes[offset+i])<<(8*i);
    if constexpr (sizeof(T)==1) return std::bit_cast<T>(static_cast<std::uint8_t>(value));
    if constexpr (sizeof(T)==2) return std::bit_cast<T>(static_cast<std::uint16_t>(value));
    if constexpr (sizeof(T)==4) return std::bit_cast<T>(static_cast<std::uint32_t>(value));
    if constexpr (sizeof(T)==8) return std::bit_cast<T>(value);
}
constexpr bool bit(std::uint64_t value, unsigned n) noexcept { return (value>>n)&1; }
inline float scaled(float a, float b) noexcept {
    std::uint32_t fcr{};
    return std::bit_cast<float>(fp::ee::mul(fcr,std::bit_cast<std::uint32_t>(a),std::bit_cast<std::uint32_t>(b)));
}
}

// The binding owner has already read and validated the source pointer A+8;
// actor_bytes is the owned snapshot of that 160-byte HSE template. It must
// not be a pointer into a deferred packet, nor a copy seized from an AOT stack.
namespace detail {
inline std::optional<WaveInput> read_wave(std::span<const std::uint8_t> effect_bytes,
                                          std::span<const std::uint8_t> actor_bytes,
                                          std::uint32_t expected_mode,
                                          bool bounded_layers=true) noexcept {
    using detail::le;
    if (effect_bytes.size()<264 || actor_bytes.size()<160 || !le<std::uint32_t>(effect_bytes,8) ||
        le<std::uint32_t>(effect_bytes,20)!=expected_mode ||
        !detail::bit(le<std::uint64_t>(effect_bytes,256),8)) return {};
    WaveInput in;
    in.mode=le<std::uint32_t>(effect_bytes,20);
    in.subtype=le<std::uint32_t>(effect_bytes,24);
    in.count=le<std::int8_t>(effect_bytes,44);
    if (bounded_layers && in.count>static_cast<int>(mode17_slots)) return {};
    in.flags=le<std::uint64_t>(effect_bytes,256);
    in.blend=le<std::uint8_t>(effect_bytes,40);
    auto &a=in.actor;
    a.animation_table=le<std::uint32_t>(actor_bytes,8);
    a.x=le<std::int16_t>(actor_bytes,12);
    a.y=le<std::int16_t>(actor_bytes,14);
    a.z=le<std::int32_t>(actor_bytes,16);
    for (unsigned i=0; i<a.image_slots.size(); ++i) a.image_slots[i]=le<std::int16_t>(actor_bytes,52+2*i);
    for (unsigned i=0; i<4; ++i) a.material.rgba[i]=le<std::uint8_t>(actor_bytes,116+i);
    a.color_mask=le<std::uint8_t>(actor_bytes,122);
    a.animation=le<std::int16_t>(actor_bytes,124);
    a.cel=le<std::int16_t>(actor_bytes,126);
    a.material.alpha_test=le<std::uint8_t>(actor_bytes,130);
    a.material.blend=le<std::uint8_t>(actor_bytes,131);
    a.rotation=le<std::int16_t>(actor_bytes,132);
    a.pivot_x=le<std::int16_t>(actor_bytes,134);
    a.pivot_y=le<std::int16_t>(actor_bytes,136);
    a.sx=le<float>(actor_bytes,140);
    a.sy=le<float>(actor_bytes,144);
    a.flags=le<std::uint32_t>(actor_bytes,148);
    for (unsigned i=0; i<in.layers.size(); ++i) {
        in.layers[i]={le<std::int32_t>(effect_bytes,88+4*i),le<std::int32_t>(effect_bytes,56+4*i),
            le<float>(effect_bytes,120+4*i),le<float>(effect_bytes,152+4*i),le<std::uint8_t>(effect_bytes,45+i)};
    }
    return in;
}
} // namespace detail

inline std::optional<WaveInput> read_wave(std::span<const std::uint8_t> effect_bytes,
                                         std::span<const std::uint8_t> actor_bytes) noexcept {
    if (effect_bytes.size()<28) return {};
    const auto mode=detail::le<std::uint32_t>(effect_bytes,20);
    if (!wave_mode(mode,detail::le<std::uint32_t>(effect_bytes,24))) return {};
    return detail::read_wave(effect_bytes,actor_bytes,mode);
}

inline std::optional<HorizontalWaveInput> read_horizontal_wave(std::span<const std::uint8_t> effect_bytes,
                                                               std::span<const std::uint8_t> actor_bytes) noexcept {
    auto input=read_wave(effect_bytes,actor_bytes);
    return input && horizontal_wave_mode(input->mode,input->subtype) ? input : std::nullopt;
}

// Retain the established single-mode entry for existing diagnostics.
inline std::optional<Mode17Input> read_mode17(std::span<const std::uint8_t> effect_bytes,
                                           std::span<const std::uint8_t> actor_bytes) noexcept {
    return detail::read_wave(effect_bytes,actor_bytes,17);
}

struct LayerWave {
    Actor actor;
    std::int32_t phase{}, amplitude{};
    static constexpr std::int32_t half_period=32;
    effect_wave::Axis axis{effect_wave::Axis::horizontal_bands};
};
using HorizontalWave = LayerWave;
struct Generation {
    std::optional<Actor> paint; // present iff this call clears its own surface
    std::vector<LayerWave> waves; // same surface, in holder order
};
struct WaveRecipe {
    Generation leading, middle, trailing;
    enum class SurfaceLayout { full, half_scale } layout{};
    // Ordered writes to the live effect object, NOT its HSE template.
    // 0x17e848 then 0x17e84c: +88 u32=0, +56 u32=0, before middle call.
    bool reset_first_wave{};
    // 0x17e8b8: +256 u8 only, after middle return even on alpha=0.
    std::optional<std::uint8_t> publish_middle_alpha;
    // The dispatcher has separate 0x17f128/0x17f28c packet/state calls.
    bool dispatcher_bracket{};
};
using HorizontalWaveRecipe = WaveRecipe;
using Mode17Recipe = WaveRecipe;

// scene_output is the caller's byte gp-26616; the normal 0x1db8e0 route
// sets it before dispatch. It gates the middle consumer, not wrapper strips.
inline std::optional<WaveRecipe> plan_wave(const WaveInput &in, bool scene_output) {
    using detail::bit;
    if (!wave_mode(in.mode,in.subtype) || !bit(in.flags,8) ||
        in.count>static_cast<int>(mode17_slots)) return {};
    WaveRecipe out;
    const auto axis=vertical_wave_mode(in.mode) ? effect_wave::Axis::vertical_bands : effect_wave::Axis::horizontal_bands;
    out.layout=bit(in.flags,9) ? WaveRecipe::SurfaceLayout::half_scale : WaveRecipe::SurfaceLayout::full;
    out.dispatcher_bracket=bit(in.flags,14);
    const auto paint=[&](Actor a) {
        const bool half=out.layout==WaveRecipe::SurfaceLayout::half_scale;
        a.x=320; a.y=half ? 224 : 320; // 192 + 256/2 in full layout
        a.sx=a.sy=half ? 0.5f : 1.f;
        a.material.rgba={128,128,128,128};
        a.material.blend=1;
        return a;
    };
    const auto wrapper=[&](Generation &gen, bool trailing) {
        if (bit(in.flags,12) || in.count<=0) return true;
        for (int i=0; i<in.count; ++i) {
            auto a=in.actor;
            const auto &layer=in.layers[i];
            a.material.rgba[3]=static_cast<std::uint8_t>(trailing ? layer.alpha>>1 : layer.alpha);
            a.material.blend=in.blend;
            a.sx=detail::scaled(a.sx,layer.sx);
            a.sy=detail::scaled(a.sy,layer.sy);
            const int cel=int(a.cel)-i;
            a.cel=static_cast<std::int16_t>(std::max(cel,0));
            if (i==0) gen.paint=paint(a); // paint even when every wave alpha is zero
            if (!a.material.rgba[3]) continue;
            if (!std::isfinite(a.sx) || !std::isfinite(a.sy)) return false;
            gen.waves.push_back({a,layer.phase,layer.amplitude,axis});
        }
        return true;
    };
    if (!wrapper(out.leading,false)) return {};
    if (bit(in.flags,10)) {
        auto a=in.actor;
        if (bit(in.flags,11) || bit(in.flags,13)) a.material.rgba[3]=128;
        out.reset_first_wave=in.count==0;
        out.publish_middle_alpha=a.material.rgba[3];
        if (a.material.rgba[3]) {
            out.middle.paint=paint(a);
            if (scene_output) {
                if (!std::isfinite(a.sx) || !std::isfinite(a.sy)) return {};
                out.middle.waves.push_back({a,out.reset_first_wave ? 0 : in.layers[0].phase,
                    out.reset_first_wave ? 0 : in.layers[0].amplitude,axis});
            }
        }
    }
    if (!wrapper(out.trailing,true)) return {};
    return out;
}

inline std::optional<HorizontalWaveRecipe> plan_horizontal_wave(const HorizontalWaveInput &in, bool scene_output) {
    return horizontal_wave_mode(in.mode,in.subtype) ? plan_wave(in,scene_output) : std::nullopt;
}

inline std::optional<Mode17Recipe> plan_mode17(const Mode17Input &in, bool scene_output) {
    return in.mode==17 ? plan_horizontal_wave(in,scene_output) : std::nullopt;
}

struct Source {
    model::ClipTransform scene;
    bool scene_output{};
    std::optional<model::Scissor> scissor; // effective authored box, incl. inherited scene state
    std::optional<effect_projection::Matrix> projection; // VF20..23, not fitted from the output
    // Resolve game resources by the typed HSE animation table, animation/cel
    // and image slots. The returned geometry/images are owned independently
    // of the live resource table. No GIF-/GS-derived resource lookup.
    void *resources{};
    std::optional<hse_source::Pose> (*pose)(void *, const Actor &){};
    std::shared_ptr<const hse_source::IndexedImage> (*image)(void *, std::uint16_t){};
    struct HseProjection {
        effect_projection::Matrix matrix; // source context +208, before per-actor scale
        bool sprites{}; // context +1156 selects two-corner axis parts
    };
    std::optional<HseProjection> hse_projection{};
    std::optional<model::Scissor> inherited_scissor{}; // direct HSE bypasses the helper's scissor setup
    bool linear{}; // authenticated source sampler shadow at the author boundary
    model::Surface::Encoding scene_encoding = model::Surface::Encoding::rgba8;
    model::Material::DestinationAlpha destination_alpha = model::Material::DestinationAlpha::always;
};

using effect_projection::ProjectionBatch;

namespace detail {
inline std::optional<model::SurfaceDraw> projected_wave(const LayerWave &wave, bool half,
        const Source &source, model::SurfaceId surface, ProjectionBatch *batch) {
    const auto &a=wave.actor;
    // 0x17bb2c/0x17bf44. Keep the original axis, strip count and integer UV
    // phase. Host sine replaces the retail libm only; EE multiplication,
    // division, quantization and the normal source projector are retained.
    std::uint32_t fcr{};
    const auto word=[](float x){return std::bit_cast<std::uint32_t>(x);};
    const auto integer=[](std::int32_t x){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(x));};
    const auto trunc=[](std::uint32_t x){return std::bit_cast<std::int32_t>(fp::cvt_w_s(x));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    constexpr int extent=256;
    const int w=trunc(mul(integer(extent),word(a.sx))), h=trunc(mul(integer(extent),word(a.sy)));
    model::SurfaceDraw draw;
    draw.source=surface;
    draw.scissor=source.scissor;
    const bool horizontal=wave.axis==effect_wave::Axis::horizontal_bands;
    if ((horizontal ? h : w)<=0) return draw;
    const auto material=a.material.resolve();
    if (!material) return {};
    draw.material=*material;
    if (w<=0 || h<=0 || w>4096 || h>4096) return {};
    auto projector=effect_projection::Projector::prepare({a.flags,source.projection});
    if (!projector) return {};
    const int width=half ? w*2 : w, height=half ? h*2 : h;
    const int count=horizontal ? height : width;
    const int x0=-width/2;
    const int y0=half ? -height/2 : trunc(add(integer(-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    const int half_period=trunc(mul(integer(wave.half_period),word(horizontal ? a.sy : a.sx)));
    if (half_period<=0) return {};
    const int amplitude=trunc(mul(integer(wave.amplitude),word(horizontal ? a.sx : a.sy)));
    constexpr auto pi=3.141592025756836f, degrees=0.017453288659453392f;
    const auto phase=mul(integer(wave.phase),word(degrees));
    const auto step=fp::ee::div(fcr,word(pi),integer(half_period));
    draw.wave=model::SurfaceDraw::Wave{wave.axis,wave.phase,wave.half_period,
        wave.amplitude,a.x,a.y,a.z,a.sx,a.sy,true};
    draw.sprites.reserve(count);
    std::vector<effect_projection::StripState> *states=nullptr;
    constexpr std::size_t max_retained_strips=8192;
    if (batch && std::size_t(count)<=max_retained_strips-batch->retained_strips) {
        batch->retained_strips+=count;
        states=&batch->waves.emplace_back();
        states->reserve(count);
    }
    for (int i=0; i<count; ++i) {
        auto angle=add(phase,mul(integer(i-extent/2),step));
        if (fp::key(angle)>=fp::key(word(pi))) angle=sub(angle,word(2*pi));
        else if (fp::key(angle)<fp::key(word(-pi))) angle=add(angle,word(2*pi));
        const auto offset=trunc(mul(integer(amplitude),word(std::sin(std::bit_cast<float>(angle)))));
        if (offset < -65536 || offset > 65536) return {};
        const auto local=horizontal
            ? std::array<effect_projection::Corner,2>{{{x0+offset,y0+i,a.z},{x0+offset+width,y0+i+1,a.z}}}
            : std::array<effect_projection::Corner,2>{{{x0+i,y0+offset,a.z},{x0+i+1,y0+offset+height,a.z}}};
        const auto projected=projector->project(local,states ? &states->emplace_back() : nullptr);
        if (!projected) return {};
        const auto &p=projected->diagonal;
        const auto uv16=i*extent/count*16+8;
        draw.sprites.push_back({{{{p[0].x16,p[0].y16,p[0].z,horizontal ? 8 : uv16,horizontal ? uv16 : 8},
                                 {p[1].x16,p[1].y16,p[1].z,horizontal ? extent*16+8 : uv16+16,
                                     horizontal ? uv16+16 : extent*16+8}}},projected->culled});
    }
    return draw;
}
}

// Materialize the projected branch before the original writer. This is a
// value-owned Group, not a skip/commit receipt. Nonprojected horizontal
// depth, absent source state and unowned resources cannot be guessed.
inline std::optional<model::Group> compile_wave(const WaveInput &in, const Source &source,
                                                ProjectionBatch *replay=nullptr) {
    if (!source.scene_output || !source.scene.width || !source.scene.height) return {};
    const auto recipe=plan_wave(in,source.scene_output);
    if (!recipe) return {};
    ProjectionBatch batch{};
    if (replay && source.projection) batch.matrix=*source.projection;
    model::Group result;
    result.surfaces.push_back({source.scene});
    for (const auto *gen:{&recipe->leading,&recipe->middle,&recipe->trailing}) {
        if (!gen->paint) continue;
        const auto id=static_cast<model::SurfaceId>(result.surfaces.size());
        result.surfaces.push_back({{1920*16,1920*16,256,256}});
        result.passes.emplace_back(model::Clear{id,{}});
        const auto &p=*gen->paint;
        if (p.animation>=0) {
            const auto material=p.material.resolve();
            if (p.cel<0 || !material || !source.pose || !source.image) return {};
            auto pose=source.pose(source.resources,p);
            if (!pose) return {};
            for (const auto &part:pose->parts) {
                if (std::ranges::find(result.images,part.image,&model::Image::ordinal)!=result.images.end()) continue;
                auto image=source.image(source.resources,part.image);
                if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height) return {};
                result.images.push_back({part.image,std::move(image)});
            }
            const auto origin=detail::bit(p.flags,4) ? hse_geometry::Origin{p.x,p.y} : hse_geometry::origin_2d(p.x,p.y);
            result.passes.emplace_back(model::HseDraw{id,std::move(*pose),
                {origin,p.sx,p.sy,p.rotation,detail::bit(p.flags,1),detail::bit(p.flags,2)},
                p.z,*material,p.color_mask,{}});
        }
        for (const auto &wave:gen->waves) {
            auto draw=detail::projected_wave(wave,recipe->layout==WaveRecipe::SurfaceLayout::half_scale,source,id,
                                             replay ? &batch : nullptr);
            if (!draw) return {};
            if (!draw->sprites.empty()) result.passes.emplace_back(std::move(*draw));
        }
    }
    if (replay) *replay=std::move(batch);
    return result;
}

inline std::optional<model::Group> compile_horizontal_wave(const HorizontalWaveInput &in, const Source &source,
                                                       ProjectionBatch *replay=nullptr) {
    return horizontal_wave_mode(in.mode,in.subtype) ? compile_wave(in,source,replay) : std::nullopt;
}

inline std::optional<model::Group> compile_mode17(const Mode17Input &in, const Source &source,
                                              ProjectionBatch *replay=nullptr) {
    return in.mode==17 ? compile_horizontal_wave(in,source,replay) : std::nullopt;
}

} // namespace at1::effect_recipe
