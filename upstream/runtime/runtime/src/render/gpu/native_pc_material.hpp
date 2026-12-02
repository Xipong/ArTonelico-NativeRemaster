#pragma once

// The source adapter resolves a material once. Rendering consumes its color,
// coverage and depth intentions; ordinary scene materials have no destination
// texture or integer-depth dependency. Values that really inspect destination
// data remain named effects instead of silently changing their appearance.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace ps2::renderer::gpu::hw::pc_material {

struct AlphaRange {
    std::uint32_t minimum{}, maximum{255};
    bool known{};
    static constexpr AlphaRange constant(unsigned value) { return {value,value,true}; }
    static constexpr AlphaRange bytes() { return {0,255,true}; }
    constexpr bool operator==(const AlphaRange &) const = default;
};

// Call while admitting immutable decoded texels, never while recording a draw.
inline AlphaRange alpha_range(std::span<const std::uint32_t> rgba) {
    if (rgba.empty()) return {};
    AlphaRange result{255,0,true};
    for (const auto pixel:rgba) {
        const auto alpha=pixel>>24;
        result.minimum=std::min(result.minimum,alpha);
        result.maximum=std::max(result.maximum,alpha);
    }
    return result;
}
constexpr AlphaRange unite(AlphaRange a,AlphaRange b) {
    if (!a.known || !b.known) return {};
    return {std::min(a.minimum,b.minimum),std::max(a.maximum,b.maximum),true};
}

// Model lighting preserves source opacity except for a material multiplier
// or the gloss material's constant. These are asset/instance bounds, not a
// second evaluation of the vertex program. A byte wrap or unproved interval
// retains the full packed range instead of assuming ordinary transparency.
inline AlphaRange model_alpha(float minimum,float maximum,float multiplier=1.f) {
    const auto a=minimum*multiplier,b=maximum*multiplier;
    if (!std::isfinite(a) || !std::isfinite(b) || minimum>maximum) return AlphaRange::bytes();
    const auto lo=std::min(a,b),hi=std::max(a,b);
    if (lo<0.f || hi>=256.f) return AlphaRange::bytes();
    return {static_cast<unsigned>(lo),static_cast<unsigned>(hi),true};
}

// Vertex alpha is bounded once with the mesh. Tint is the instance's authored
// byte /128 multiplier. Texture bounds cover every accessible mip level and
// palette revision. Unknown model-generated colors must stay unknown.
constexpr AlphaRange shaded_alpha(const std::uint32_t *raster,AlphaRange texture,
                                  AlphaRange vertex,unsigned tint) {
    if (tint>255 || (vertex.known && vertex.minimum>vertex.maximum)) return {};
    AlphaRange result;
    if (!tint) result=AlphaRange::constant(0);
    else if (vertex.known) {
        auto lo=std::uint64_t(vertex.minimum)*tint/128;
        auto hi=std::uint64_t(vertex.maximum)*tint/128;
        // A varying raster channel may round across an integral threshold.
        // Keep the conservative byte guard from the old opacity proof;
        // exact flat byte/tint products can still specialize without slack.
        if (vertex.minimum!=vertex.maximum) {
            if (lo) --lo;
            ++hi;
        }
        if (hi>std::numeric_limits<std::uint32_t>::max()) return {};
        result={unsigned(lo),unsigned(hi),true};
    }
    if ((raster[0]&(2u|8192u))!=(2u|8192u)) return result;
    switch ((raster[7]>>20)&3u) {
    case 0: // MODULATE: source opacity multiplied by the vertex fade.
        if (!texture.known || !result.known) return {};
        return {unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.minimum)*result.minimum/128)),
                unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.maximum)*result.maximum/128)),true};
    case 2: // HIGHLIGHT adds opacity before the byte clamp.
        if (!texture.known || !result.known) return {};
        return {unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.minimum)+result.minimum)),
                unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.maximum)+result.maximum)),true};
    default: // DECAL and HIGHLIGHT2 keep the sampled opacity.
        return texture;
    }
}

enum class RgbRange : std::uint8_t { unknown,bytes,nonnegative };

// Texturing clamps/replaces RGB before fog. Untextured instance tint can
// instead retain a source above 255 until blending. Convex fog preserves the
// source range; an unproved fog interval may also introduce negative values.
constexpr RgbRange shaded_rgb(const std::uint32_t *raster,unsigned vertex_max,
                             std::uint32_t tint,bool bounded_fog) {
    if ((raster[0]&4u) && !bounded_fog) return RgbRange::unknown;
    if (raster[0]&2u) return RgbRange::bytes;
    const auto gain=std::max({tint&255u,(tint>>8)&255u,(tint>>16)&255u});
    return std::uint64_t(vertex_max)*gain/128<=255 ? RgbRange::bytes : RgbRange::nonnegative;
}

enum class Intent : std::uint8_t {
    opaque, cutout, source_over, reverse_source_over, additive, subtractive,
    difference, scaled, preserve, zero, destination_effect
};
enum class Effect : std::uint8_t {
    none, extrapolated_blend, destination_alpha, channel_bits, color_wrap,
    packed_color, per_pixel_blend, destination_test, scanline_mask,
    nonstandard_blend, invalid_material, extended_difference, unbounded_color
};
enum class Factor : std::uint8_t { zero,one,source_alpha,inverse_source_alpha,constant,inverse_constant };
enum class Operation : std::uint8_t { add,subtract,reverse_subtract };
enum class Premultiply : std::uint8_t { none,weight,inverse_weight };
enum class DepthCompare : std::uint8_t { always,greater_equal,greater };
enum class AlphaCompare : std::uint8_t { never,always,less,less_equal,equal,greater_equal,greater,not_equal };
enum class Gate : std::uint8_t { all,passed,failed,color_or_depth,all_filtered };

struct CoveragePass {
    Gate gate{Gate::all};
    std::uint8_t color_mask{};
    bool depth_write{};
    bool alpha_only{}; // raw opacity output; no RGB blend and no depth write
    bool dual_source{}; // raw opacity and RGB weight are separate outputs
    constexpr bool operator==(const CoveragePass &) const = default;
};

struct Material {
    Intent intent{Intent::opaque};
    Effect effect{Effect::none};
    Factor source{Factor::one},destination{Factor::zero};
    Operation operation{Operation::add};
    DepthCompare depth{DepthCompare::always};
    AlphaCompare alpha{AlphaCompare::always};
    std::uint8_t reference{},fixed{128};
    bool source_weight{}; // weight comes from shaded alpha, otherwise fixed/128
    Premultiply premultiply{}; // source contribution before attachment normalization
    std::array<CoveragePass,4> passes{};
    unsigned pass_count{};
    constexpr bool operator==(const Material &) const = default;
    constexpr bool hardware() const { return effect==Effect::none; }
    constexpr bool uses_depth() const {
        if (depth!=DepthCompare::always) return true;
        for (unsigned i=0;i<pass_count;++i) if (passes[i].depth_write) return true;
        return false;
    }
    constexpr bool uses_alpha_factor() const {
        return source==Factor::source_alpha || source==Factor::inverse_source_alpha ||
            destination==Factor::source_alpha || destination==Factor::inverse_source_alpha;
    }
    constexpr bool blended() const {
        return source!=Factor::one || destination!=Factor::zero || operation!=Operation::add;
    }
};
struct Inputs {
    AlphaRange source_alpha{};
    bool dual_source{};
    RgbRange source_rgb{RgbRange::unknown};
};

constexpr bool passes_alpha(AlphaCompare comparison,unsigned value,unsigned reference) {
    switch (comparison) {
    case AlphaCompare::never:return false;
    case AlphaCompare::always:return true;
    case AlphaCompare::less:return value<reference;
    case AlphaCompare::less_equal:return value<=reference;
    case AlphaCompare::equal:return value==reference;
    case AlphaCompare::greater_equal:return value>=reference;
    case AlphaCompare::greater:return value>reference;
    case AlphaCompare::not_equal:return value!=reference;
    }
    return false;
}

// -1: mixed/unknown coverage; 0: all samples fail; 1: all samples pass.
constexpr int coverage(AlphaCompare comparison,unsigned reference,AlphaRange range) {
    if (comparison==AlphaCompare::never) return 0;
    if (comparison==AlphaCompare::always) return 1;
    if (!range.known || range.minimum>range.maximum) return -1;
    const auto lo=range.minimum,hi=range.maximum;
    if (comparison==AlphaCompare::equal || comparison==AlphaCompare::not_equal) {
        const bool equal=comparison==AlphaCompare::equal;
        if (reference<lo || reference>hi) return !equal;
        if (lo==hi) return equal;
        return -1;
    }
    const bool a=passes_alpha(comparison,lo,reference),b=passes_alpha(comparison,hi,reference);
    return a==b ? int(a) : -1;
}

// The compiler only consumes these material decisions, not the numerical
// opacity interval itself. Keep this proof shared with the resident PSO key:
// varying fades inside the same decision domain must not invalidate pipelines.
struct Proof {
    int coverage_outcome{};
    bool bounded_source_weight{},dual_source{};
    RgbRange source_rgb{};
    constexpr bool operator==(const Proof &) const = default;
};

constexpr Proof prove(const std::uint32_t *s,Inputs inputs={}) {
    const auto alpha=(s[0]&64u) ? AlphaCompare(s[7]&7u) : AlphaCompare::always;
    const auto reference=std::uint8_t(s[8]);
    const auto fail=(s[7]>>4)&3u;
    // KEEP and ZB_ONLY need the source weight only for accepted RGB.
    // The discrete alpha test runs before that blend and can bound it even
    // when the mesh or texture contains overbright rejected opacity.
    const bool bounded_on_pass=(fail==0 || fail==2) &&
        ((alpha==AlphaCompare::less && reference<=129) ||
         ((alpha==AlphaCompare::less_equal || alpha==AlphaCompare::equal) && reference<=128));
    return {coverage(alpha,reference,inputs.source_alpha),
            bounded_on_pass || (inputs.source_alpha.known && inputs.source_alpha.maximum<=128),
            inputs.dual_source,inputs.source_rgb};
}

constexpr Material compile_proven(const std::uint32_t *s,Proof proof) {
    Material result;
    const auto flags=s[0],modes=s[7];
    result.alpha=(flags&64u) ? AlphaCompare(modes&7u) : AlphaCompare::always;
    result.reference=std::uint8_t(s[8]);
    result.fixed=std::uint8_t(s[9]);
    const auto effect=[&](Effect why) {
        result.intent=Intent::destination_effect;
        result.effect=why;
        return result;
    };
    const bool depth_enabled=(flags&512u)!=0;
    const auto depth_test=(modes>>8)&3u;
    if (depth_enabled && !depth_test) return result;
    if (depth_enabled)
        result.depth=depth_test==2 ? DepthCompare::greater_equal :
            depth_test==3 ? DepthCompare::greater : DepthCompare::always;
    const bool write_depth=depth_enabled && !(flags&32u);
    unsigned color_mask=0,partial_mask=0;
    for (unsigned i=0;i<(s[3]==1 ? 3u : 4u);++i) {
        const auto byte=(s[4]>>(8*i))&255u;
        if (byte!=255) color_mask|=1u<<i;
        if (byte!=0 && byte!=255) partial_mask|=1u<<i;
    }
    const auto outcome=proof.coverage_outcome;
    const auto fail=(modes>>4)&3u;
    std::array<CoveragePass,2> coverage_passes{};
    unsigned count=0;
    const auto add_coverage=[&](Gate gate,unsigned mask,bool depth) {
        if (mask || depth) coverage_passes[count++]={gate,std::uint8_t(mask),depth};
    };
    if (outcome!=0) add_coverage(outcome==1 ? Gate::all : Gate::passed,color_mask,write_depth);
    if (outcome!=1) {
        const auto mask=fail==1 ? color_mask : fail==3 ? color_mask&7u : 0u;
        add_coverage(outcome==0 ? Gate::all : Gate::failed,mask,fail==2 && write_depth);
    }
    if (!count) return result;
    if (count==2 && coverage_passes[0].color_mask==coverage_passes[1].color_mask &&
        coverage_passes[0].depth_write==coverage_passes[1].depth_write) {
        coverage_passes[0].gate=Gate::all;count=1;
    }
    if (s[3]>1) return effect(Effect::packed_color);
    if (depth_enabled && s[6]!=0x30 && s[6]!=0x31 && s[6]!=0x32 && s[6]!=0x3a)
        return effect(Effect::invalid_material);
    // A proven depth-only ZB_ONLY draw has no blend or FRAME mask to
    // evaluate. Destination tests can still gate its depth writes.
    const auto writable=coverage_passes[0].color_mask | (count==2 ? coverage_passes[1].color_mask : 0u);
    if (partial_mask&writable) return effect(Effect::channel_bits);
    if (flags&128u) return effect(Effect::destination_test);
    if (((modes>>28)&3u)>=2u) return effect(Effect::scanline_mask);
    if ((flags&(8u|1024u))==(8u|1024u)) return effect(Effect::per_pixel_blend);
    if (!(flags&2048u) && (writable&7u)) return effect(Effect::color_wrap);

    if ((flags&8u) && (writable&7u)) {
        const auto a=(modes>>12)&3u,b=(modes>>14)&3u,c=(modes>>16)&3u,d=(modes>>18)&3u;
        if (a==3 || b==3 || c==3 || d==3) return effect(Effect::invalid_material);
        // A cancelled term never needs the destination alpha or its factor.
        if (a==b || (c==2 && !result.fixed)) {
            if (d==1) result.intent=Intent::preserve,result.source=Factor::zero,result.destination=Factor::one;
            else if (d==2) result.intent=Intent::zero,result.source=Factor::zero;
        } else {
            if (c==1 && s[3]!=1) return effect(Effect::destination_alpha);
            result.source_weight=c==0;
            if (c==1) result.fixed=128; // RGB24 has authored opaque destination alpha.
            const bool bounded=result.source_weight ? proof.bounded_source_weight : result.fixed<=128;
            const auto factor=result.source_weight ? Factor::source_alpha :
                result.fixed==128 ? Factor::one : Factor::constant;
            const auto inverse=result.source_weight ? Factor::inverse_source_alpha :
                result.fixed==128 ? Factor::zero : Factor::inverse_constant;
            if (a==0 && b==1 && d==1) {
                if (!bounded) return effect(Effect::extrapolated_blend);
                result.intent=Intent::source_over;result.destination=inverse;
                result.premultiply=Premultiply::weight;
            } else if (a==1 && b==0 && d==0) {
                if (!bounded) return effect(Effect::extrapolated_blend);
                result.intent=Intent::reverse_source_over;result.destination=factor;
                result.premultiply=Premultiply::inverse_weight;
            } else if (a==0 && b==2 && (d==1 || d==2)) {
                result.intent=d==1 ? Intent::additive : Intent::scaled;
                result.destination=d==1 ? Factor::one : Factor::zero;result.premultiply=Premultiply::weight;
            } else if (a==2 && b==0 && d==1) {
                result.intent=Intent::subtractive;result.destination=Factor::one;
                result.operation=Operation::reverse_subtract;result.premultiply=Premultiply::weight;
            } else if (a==0 && b==1 && d==2) {
                if (!bounded) return effect(Effect::extrapolated_blend);
                // Subtraction must see the extended source before saturation.
                // Even premultiplying cannot move that clamp before Cd*C.
                if (proof.source_rgb!=RgbRange::bytes) return effect(Effect::extended_difference);
                result.intent=Intent::difference;result.source=result.destination=factor;
                result.operation=Operation::subtract;
            } else return effect(Effect::nonstandard_blend);
            if (proof.source_rgb==RgbRange::unknown && result.intent!=Intent::scaled)
                return effect(Effect::unbounded_color);
        }
    }
    if (result.intent==Intent::opaque && count==1 && coverage_passes[0].gate==Gate::passed)
        result.intent=Intent::cutout;
    // With no writable alpha, a rejected ZB_ONLY fragment can preserve
    // RGB using the source-over blend identity and still write its depth.
    if (count==2 && fail==2 && !(color_mask&8u) && result.intent==Intent::source_over && result.source_weight) {
        coverage_passes[0].gate=Gate::color_or_depth;
        count=1;
    }
    // With read-only depth, stored alpha can keep the author's gate while
    // both RGB_ONLY outcomes share one ordered RGB draw. Keep the same
    // exact texture filtering used by the original gated shader.
    if (count==2 && fail==3 && !write_depth && !proof.dual_source && result.uses_alpha_factor() && (color_mask&8u)) {
        result.passes[0]={Gate::passed,8,false,true};
        result.passes[1]={Gate::all_filtered,coverage_passes[1].color_mask};
        result.pass_count=2;
        return result;
    }
    for (unsigned i=0;i<count;++i) {
        auto pass=coverage_passes[i];
        if ((pass.color_mask&8u) && result.uses_alpha_factor()) {
            if (proof.dual_source) pass.dual_source=true;
            else {
                const auto alpha=CoveragePass{pass.gate,8,false,true,false};
                pass.color_mask&=7u;
                // Alpha must see the same incoming depth as RGB. In
                // particular, a strict GREATER test would reject an alpha
                // pass placed after its own successful depth-writing color.
                result.passes[result.pass_count++]=alpha;
                if (pass.color_mask || pass.depth_write) result.passes[result.pass_count++]=pass;
                continue;
            }
        }
        result.passes[result.pass_count++]=pass;
    }
    return result;
}

constexpr Material compile(const std::uint32_t *s,Inputs inputs={}) {
    return compile_proven(s,prove(s,inputs));
}

} // namespace ps2::renderer::gpu::hw::pc_material
