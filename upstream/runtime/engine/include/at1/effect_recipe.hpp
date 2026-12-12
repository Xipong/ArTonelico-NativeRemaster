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
constexpr unsigned wave_slots = 8; // four eight-word arrays in the callee frame

// Source slot and phase survive alpha/phase filtering and a direct HSE
// draw can reuse exactly the same part in more than one of these layers.
enum class LayerPhase : unsigned {
    plain_leading, plain_middle, plain_trailing,
    wave_leading, wave_middle, wave_trailing,
    mode5_leading, mode5_trailing, mode5_middle, mode5_tail
};
constexpr unsigned layer_id(LayerPhase phase,unsigned slot=0) noexcept {
    return 1+static_cast<unsigned>(phase)*wave_slots+slot;
}

struct SourceMaterial {
    std::array<std::uint8_t,4> rgba{};
    std::uint8_t blend{}, alpha_test{}; // original actor selectors
    bool operator==(const SourceMaterial &) const = default;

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
    unsigned motion_layer{}; // planner output, zero for shared surface paint
    bool operator==(const Actor &) const = default;
};
struct Layer {
    std::int32_t phase{}, amplitude{};
    float sx{}, sy{};
    std::uint8_t alpha{};
};
struct Input {
    Author author{};
    Actor actor;
    std::int8_t count{};
    std::uint64_t flags{};
    // The surface selector tests the full word. Actor +131 takes only its low byte.
    std::uint32_t blend_word{};
    std::array<std::uint8_t,3> rgb{};
    std::int32_t stage{}, rotation_phase{};
    std::array<Layer,wave_slots> layers{};
    std::uint32_t mode{17}, subtype{};
};

namespace detail {
namespace fp = ps2::fp;
inline Actor surface_paint(Actor actor,bool half) noexcept {
    actor.x=320;
    actor.y=half ? 224 : 320;
    actor.sx=actor.sy=half ? .5f : 1.f;
    actor.material.rgba={128,128,128,128};
    actor.material.blend=1;
    actor.motion_layer=0;
    return actor;
}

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

// The synchronous binding supplies two stable RAM spans. No live pointer
// escapes this decoder and no deferred lookup can read a different actor.
inline std::optional<Input> read_input(Author author, std::span<const std::uint8_t> effect_bytes,
                                       std::span<const std::uint8_t> actor_bytes) noexcept {
    using detail::le;
    if (effect_bytes.size()<264 || actor_bytes.size()<160 || !le<std::uint32_t>(effect_bytes,8)) return {};
    Input in;
    in.author=author;
    in.mode=le<std::uint32_t>(effect_bytes,20);
    in.subtype=le<std::uint32_t>(effect_bytes,24);
    in.flags=le<std::uint64_t>(effect_bytes,256);
    in.count=le<std::int8_t>(effect_bytes,44);
    if (!detail::bit(in.flags,8) || (author!=Author::plain && in.count>int(wave_slots))) return {};
    switch (author) {
    case Author::wave:
        if (!wave_mode(in.mode,in.subtype)) return {};
        break;
    case Author::mode5:
        if (in.mode!=5) return {};
        break;
    case Author::plain:
        if (!plain_mode(in.mode)) return {};
        in.rotation_phase=le<std::int32_t>(effect_bytes,36);
        break;
    case Author::layered:
        if (!layered_mode(in.mode,in.subtype)) return {};
        in.stage=le<std::int32_t>(effect_bytes,28);
        break;
    }
    in.blend_word=le<std::uint32_t>(effect_bytes,40);
    if (author==Author::layered || author==Author::mode5)
        std::copy_n(effect_bytes.data()+(author==Author::mode5 ? 188 : 184),3,in.rgb.begin());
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
    if (author==Author::plain) return in;
    // The middle wave still consumes slot zero for a negative count.
    const int slots=std::max(int(in.count),author==Author::wave ? 1 : 0);
    for (int i=0; i<slots; ++i) {
        in.layers[i]={le<std::int32_t>(effect_bytes,88+4*i),le<std::int32_t>(effect_bytes,56+4*i),
            le<float>(effect_bytes,120+4*i),le<float>(effect_bytes,152+4*i),effect_bytes[45+i]};
    }
    return in;
}

// One ordered program. A paint starts a fresh scratch surface, while a
// direct part consumes the camera left by the preceding draw. Neither
// transparent layers nor skipped wrappers renumber motion channels.
enum class Op { paint, direct, plain, coverage, wave };
struct Draw {
    Op op;
    Actor actor;
    std::int32_t phase{}, amplitude{}, half_period{};
    effect_wave::Axis axis{};
};
using Plan=std::vector<Draw>;

namespace detail {
inline void mode5(const Input &in,Plan &out,bool half,bool layers) {
    const auto offset=[](Actor &a,int delta) {
        a.y=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(int(a.y)+delta));
    };
    // Leading and trailing waves paint the same neutral actor. The first
    // paint happens even if every consumer is transparent.
    if (layers || bit(in.flags,10)) out.push_back({Op::paint,surface_paint(in.actor,half)});
    if (layers) for (bool trailing:{false,true}) {
        for (int i=0;i<in.count;++i) {
            const auto &layer=in.layers[i];
            auto a=in.actor;
            a.material.blend=3;
            a.material.rgba=trailing ? std::array<std::uint8_t,4>{255,255,255,layer.alpha} :
                std::array<std::uint8_t,4>{in.rgb[0],in.rgb[1],in.rgb[2],std::uint8_t(layer.alpha*2)};
            if (!a.material.rgba[3]) continue;
            a.sx=scaled(a.sx,layer.sx);
            a.sy=scaled(scaled(a.sy,layer.sy),trailing ? 0.94f : 0.98f);
            offset(a,-i-8);
            const int divisor=trailing ? (half ? 28 : 18) : (half ? 32 : 20);
            const int phase=layer.phase/divisor;
            a.motion_layer=layer_id(trailing ? LayerPhase::mode5_trailing : LayerPhase::mode5_leading,i);
            out.push_back({Op::wave,a,i&1 ? 360-phase : phase,layer.amplitude,
                           half ? (trailing ? 32 : 42) : 16,effect_wave::Axis::vertical_bands});
        }
    }
    const auto sprite=[&](Actor a,LayerPhase phase) {
        if (!a.material.rgba[3]) return;
        a.motion_layer=layer_id(phase);
        out.push_back({a.material.rgba[3]==128 ? Op::direct : Op::plain,a});
    };
    if (bit(in.flags,10)) {
        auto a=in.actor;
        if (bit(in.flags,13)) a.material.rgba[3]=128;
        sprite(a,LayerPhase::mode5_middle);
    }
    if (layers) {
        auto a=in.actor;
        a.material.blend=3;
        a.material.rgba[3]=in.layers[0].alpha;
        a.sx=scaled(a.sx,in.layers[0].sx);
        a.sy=0.95f;
        offset(a,-4);
        sprite(a,LayerPhase::mode5_tail);
    }
}

inline std::uint8_t middle_alpha(const Input &in) noexcept {
    if (in.mode!=0 && bit(in.flags,13)) return 128;
    if (bit(in.flags,11)) {
        if (in.author==Author::wave) return 128;
        if (in.author==Author::layered) {
            const auto stage=std::bit_cast<std::uint32_t>(in.stage);
            if (in.subtype==13 || in.subtype==14)
                return static_cast<std::uint8_t>(std::bit_cast<std::int32_t>(stage-1u)/2+128);
            if (in.subtype==15 || in.subtype==16) {
                const auto alpha=std::bit_cast<std::int32_t>(in.stage<64 ? stage+128u : 256u-stage);
                return static_cast<std::uint8_t>(std::max(alpha,128));
            }
        }
    }
    return in.actor.material.rgba[3];
}
} // namespace detail

inline Plan plan(const Input &in) {
    using detail::bit;
    const bool half=bit(in.flags,9);
    const bool layers=in.author!=Author::plain && !bit(in.flags,12) && in.count>0;
    Plan out;
    out.reserve(layers ? 2*in.count+4 : 2);
    if (in.author==Author::mode5) {
        detail::mode5(in,out,half,layers);
        return out;
    }
    const bool wave=in.author==Author::wave;
    const auto axis=horizontal_wave_mode(in.mode,in.subtype) ?
        effect_wave::Axis::horizontal_bands : effect_wave::Axis::vertical_bands;
    // Consecutive wave generations can share an immutable neutral cel.
    // Compare after the wrapper clamps negative cel numbers. Plain paints must stay distinct.
    std::optional<std::int16_t> painted;
    const auto paint=[&](const Actor &actor) {
        if (wave && painted==actor.cel) return;
        out.push_back({Op::paint,detail::surface_paint(actor,half)});
        painted=actor.cel;
    };
    const auto wrapper=[&](bool trailing) {
        if (!layers) return;
        bool first=true;
        for (int i=0;i<in.count;++i) {
            const auto &layer=in.layers[i];
            if (!wave && (in.subtype==15 || in.subtype==16) && layer.phase<0) continue;
            auto a=in.actor;
            a.cel=static_cast<std::int16_t>(std::max(int(a.cel)-i,0));
            if (first) paint(a);
            first=false;
            const auto alpha=static_cast<std::uint8_t>(trailing ? layer.alpha>>1 : layer.alpha);
            if (!alpha) continue;
            a.material.blend=static_cast<std::uint8_t>(in.blend_word);
            a.sx=detail::scaled(a.sx,layer.sx);
            a.sy=detail::scaled(a.sy,layer.sy);
            if (wave) {
                a.material.rgba[3]=alpha;
                a.motion_layer=layer_id(trailing ? LayerPhase::wave_trailing : LayerPhase::wave_leading,i);
                out.push_back({Op::wave,a,layer.phase,layer.amplitude,32,axis});
            } else {
                a.material.rgba={in.rgb[0],in.rgb[1],in.rgb[2],alpha};
                a.motion_layer=layer_id(trailing ? LayerPhase::plain_trailing : LayerPhase::plain_leading,i);
                out.push_back({in.blend_word!=3 ? Op::coverage : alpha==128 ? Op::direct : Op::plain,a});
            }
        }
    };
    wrapper(false);
    if (bit(in.flags,10)) {
        auto a=in.actor;
        const auto alpha=detail::middle_alpha(in);
        a.material.rgba[3]=alpha;
        if (wave && alpha) {
            paint(a);
            a.motion_layer=layer_id(LayerPhase::wave_middle);
            const auto &layer=in.layers[0];
            out.push_back({Op::wave,a,in.count ? layer.phase : 0,in.count ? layer.amplitude : 0,32,axis});
        } else if (alpha) {
            if (alpha!=128) out.push_back({Op::paint,detail::surface_paint(a,half)});
            a.motion_layer=layer_id(LayerPhase::plain_middle);
            out.push_back({alpha==128 ? Op::direct : Op::plain,a});
        }
    }
    wrapper(true);
    return out;
}

struct Source {
    model::ClipTransform scene;
    bool scene_output{};
    std::optional<model::Scissor> scissor; // effective authored box, incl. inherited scene state
    std::optional<effect_projection::Matrix> projection; // authored source chart, never fitted from output
    // Resolve game resources by the typed HSE animation table, animation/cel
    // and image slots. The returned geometry/images are owned independently
    // of the live resource table. No GIF-/GS-derived resource lookup.
    void *resources{};
    std::shared_ptr<const hse_source::Pose> (*pose)(void *, const Actor &){};
    struct Atlas { model::Image::Indexed pixels; std::uint64_t generation{}; };
    Atlas (*image)(void *, std::uint16_t){};
    struct HseProjection {
        effect_projection::Matrix matrix; // source context +208, before per-actor scale
        bool sprites{}; // context +1156 selects two-corner axis parts
        struct World {
            effect_projection::Matrix model{},view{},projection{};
            bool billboard{};
        };
    };
    std::optional<HseProjection> hse_projection{};
    std::optional<model::Scissor> inherited_scissor{}; // direct HSE bypasses the helper's scissor setup
    struct HseMotion {
        std::uint64_t lifetime{};
        std::uint16_t resource{};
        // Part records are word-aligned (including HSE padding), and the
        // retail limits of 127*127 records at 28 bytes fit below 512 KiB.
        std::uint64_t part_id(int animation,std::uint32_t offset) const noexcept {
            if (!lifetime || resource>=414 || animation<0 || animation>=49 ||
                offset<12 || (offset&3) || offset>=(1u<<19)) return 0;
            return (0x485345ull<<32) | (std::uint64_t(resource)<<23) |
                (std::uint64_t(animation)<<17) | (offset>>2);
        }
    };
    HseMotion hse_motion{};
    std::optional<HseProjection::World> world{};
};

namespace detail {
inline std::optional<model::ImageQuad::Source> surface_source(const Source &source,const Actor &actor) {
    if(!(actor.flags&32) || !source.projection)return {};
    model::ImageQuad::Source out;
    out.motion_layer=actor.motion_layer;
    out.rectangle=true;out.uv16={8,8,4104,4104};
    if(source.world) {
        out.model=source.world->model;out.view=source.world->view;out.projection=source.world->projection;
        out.billboard=source.world->billboard;
    } else {
        for(unsigned i=0;i<4;++i)out.model[i][i]=out.view[i][i]=1;
        out.projection=*source.projection;
    }
    return out;
}
}


} // namespace at1::effect_recipe
