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
inline AlphaRange alpha_range(std::span<const std::uint32_t> rgba,bool *binary=nullptr) {
    if (binary)*binary=false;
    if (rgba.empty()) return {};
    AlphaRange result{255,0,true};
    unsigned alpha_bits=0;
    for (const auto pixel:rgba) {
        const auto alpha=pixel>>24;
        alpha_bits|=alpha;
        result.minimum=std::min(result.minimum,alpha);
        result.maximum=std::max(result.maximum,alpha);
    }
    if (binary)*binary=(alpha_bits&127u)==0;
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
enum class Premultiply : std::uint8_t { none,weight,inverse_weight,floor_product,ceil_product };
enum class DepthCompare : std::uint8_t { always,greater_equal,greater };
enum class AlphaCompare : std::uint8_t { never,always,less,less_equal,equal,greater_equal,greater,not_equal };
enum class Gate : std::uint8_t { all,passed,failed,color_or_depth };

enum class TextureOpacity : std::uint8_t { vertex,modulate,replace,highlight };

// Decode the resolved source material once. Only opacity bounds and the
// source color range can depend on the sampled pose after admission.
struct AuthoredRaster {
    std::uint32_t flags{},color_format{},depth_format{};
    std::uint8_t color_mask{},partial_mask{},depth_test{},alpha_fail{};
    std::uint8_t blend_a{},blend_b{},blend_c{},blend_d{},reference{},fixed{};
    AlphaCompare alpha{AlphaCompare::always};
    TextureOpacity texture_opacity{};
    bool scanline_mask{};

    constexpr bool tests_opacity() const { return alpha>AlphaCompare::always; }
    constexpr bool blends_rgb() const {
        return (flags&8u) && (color_mask&7u) && blend_a<3u && blend_b<3u && blend_c<3u &&
            blend_d<3u && blend_a!=blend_b && (blend_c!=2u || fixed);
    }
    constexpr bool needs_opacity() const { return tests_opacity() || (blends_rgb() && !blend_c); }
    constexpr bool needs_rgb() const { return blends_rgb(); }
    constexpr bool pose_dependent() const { return tests_opacity() || blends_rgb(); }
};

constexpr AuthoredRaster decode(const std::uint32_t *s) {
    AuthoredRaster raster;
    const auto flags=s[0],modes=s[7];
    raster.flags=flags;
    raster.color_format=s[3];raster.depth_format=s[6];
    for (unsigned i=0;i<(raster.color_format==1 ? 3u : 4u);++i) {
        const auto mask=(s[4]>>(8*i))&255u;
        if (mask!=255) raster.color_mask|=1u<<i;
        if (mask!=0 && mask!=255) raster.partial_mask|=1u<<i;
    }
    raster.depth_test=(modes>>8)&3u;
    raster.alpha_fail=(modes>>4)&3u;
    raster.blend_a=(modes>>12)&3u;raster.blend_b=(modes>>14)&3u;
    raster.blend_c=(modes>>16)&3u;raster.blend_d=(modes>>18)&3u;
    raster.reference=std::uint8_t(s[8]);raster.fixed=std::uint8_t(s[9]);
    raster.alpha=(flags&64u) ? AlphaCompare(modes&7u) : AlphaCompare::always;
    raster.scanline_mask=((modes>>28)&3u)>=2u;
    if ((flags&(2u|8192u))==(2u|8192u)) {
        const auto function=(modes>>20)&3u;
        raster.texture_opacity=function==0 ? TextureOpacity::modulate :
            function==2 ? TextureOpacity::highlight : TextureOpacity::replace;
    }
    return raster;
}

// Vertex alpha is bounded once with the mesh. Tint is the instance's authored
// byte /128 multiplier. Texture bounds cover every accessible mip level and
// palette revision. Unknown model-generated colors must stay unknown.
constexpr AlphaRange shaded_alpha(const AuthoredRaster &raster,AlphaRange texture,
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
    switch (raster.texture_opacity) {
    case TextureOpacity::vertex:
        return result;
    case TextureOpacity::modulate: // MODULATE: source opacity multiplied by the vertex fade.
        if (!texture.known || !result.known) return {};
        return {unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.minimum)*result.minimum/128)),
                unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.maximum)*result.maximum/128)),true};
    case TextureOpacity::highlight: // HIGHLIGHT adds opacity before the byte clamp.
        if (!texture.known || !result.known) return {};
        return {unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.minimum)+result.minimum)),
                unsigned(std::min<std::uint64_t>(255,std::uint64_t(texture.maximum)+result.maximum)),true};
    case TextureOpacity::replace: // DECAL and HIGHLIGHT2 keep the sampled opacity.
        return texture;
    }
    return {};
}

enum class RgbRange : std::uint8_t { unknown,bytes,nonnegative };

// Texturing clamps/replaces RGB before fog. Untextured instance tint can
// instead retain a source above 255 until blending. Convex fog preserves the
// source range; an unproved fog interval may also introduce negative values.
constexpr RgbRange shaded_rgb(const AuthoredRaster &raster,unsigned vertex_max,
                             std::uint32_t tint,bool bounded_fog) {
    if ((raster.flags&4u) && !bounded_fog) return RgbRange::unknown;
    if (raster.flags&2u) return RgbRange::bytes;
    const auto gain=std::max({tint&255u,(tint>>8)&255u,(tint>>16)&255u});
    return std::uint64_t(vertex_max)*gain/128<=255 ? RgbRange::bytes : RgbRange::nonnegative;
}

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
    bool exact_texel_filter{};
    std::array<CoveragePass,4> passes{};
    unsigned pass_count{};
    constexpr bool operator==(const Material &) const = default;
    constexpr bool hardware() const { return effect==Effect::none; }
    // FB_ONLY writes identical RGB on both outcomes. The accepted fragments
    // alone replace depth, in primitive order.
    constexpr bool framebuffer_coverage() const {
        return pass_count==2 && depth!=DepthCompare::always &&
            passes[0]==CoveragePass{Gate::passed,7,true} && passes[1]==CoveragePass{Gate::failed,7,false};
    }
    constexpr bool interlock_source_over() const {
        return depth==DepthCompare::greater_equal && intent==Intent::source_over && source_weight &&
            source==Factor::one && destination==Factor::inverse_source_alpha &&
            operation==Operation::add && premultiply==Premultiply::weight;
    }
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
    bool exact_texel_filter{};
    bool zero_source_weight{};
    bool unit_source_weight{},zero_only_failure{},unit_only_pass{};
    constexpr bool operator==(const Proof &) const = default;
};

constexpr Proof prove(const AuthoredRaster &raster,Inputs inputs={}) {
    const auto alpha=raster.alpha;
    const auto reference=raster.reference;
    const auto fail=raster.alpha_fail;
    // KEEP and ZB_ONLY need the source weight only for accepted RGB.
    // The discrete alpha test runs before that blend and can bound it even
    // when the mesh or texture contains overbright rejected opacity.
    const bool bounded_on_pass=(fail==0 || fail==2) &&
        ((alpha==AlphaCompare::less && reference<=129) ||
         ((alpha==AlphaCompare::less_equal || alpha==AlphaCompare::equal) && reference<=128));
    return {coverage(alpha,reference,inputs.source_alpha),
            bounded_on_pass || (inputs.source_alpha.known && inputs.source_alpha.maximum<=128),
            inputs.dual_source,inputs.source_rgb,false,
            raster.blends_rgb() && !raster.blend_c && inputs.source_alpha.known && !inputs.source_alpha.maximum,
            inputs.source_alpha==AlphaRange::constant(128)};
}

constexpr Material compile_proven(const AuthoredRaster &raster,Proof proof) {
    Material result;
    const auto flags=raster.flags;
    result.alpha=raster.alpha;
    result.reference=raster.reference;
    result.fixed=raster.fixed;
    result.exact_texel_filter=proof.exact_texel_filter;
    const auto effect=[&](Effect why) {
        result.intent=Intent::destination_effect;
        result.effect=why;
        return result;
    };
    const bool depth_enabled=(flags&512u)!=0;
    const auto depth_test=raster.depth_test;
    if (depth_enabled && !depth_test) return result;
    if (depth_enabled)
        result.depth=depth_test==2 ? DepthCompare::greater_equal :
            depth_test==3 ? DepthCompare::greater : DepthCompare::always;
    const bool write_depth=depth_enabled && !(flags&32u);
    const auto color_mask=raster.color_mask;
    const auto outcome=proof.coverage_outcome;
    const auto fail=raster.alpha_fail;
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
    if (raster.color_format>1) return effect(Effect::packed_color);
    if (depth_enabled && raster.depth_format!=0x30 && raster.depth_format!=0x31 && raster.depth_format!=0x32 && raster.depth_format!=0x3a)
        return effect(Effect::invalid_material);
    // A proven depth-only ZB_ONLY draw has no blend or FRAME mask to
    // evaluate. Destination tests can still gate its depth writes.
    const auto writable=coverage_passes[0].color_mask | (count==2 ? coverage_passes[1].color_mask : 0u);
    if (raster.partial_mask&writable) return effect(Effect::channel_bits);
    if (flags&128u) return effect(Effect::destination_test);
    if (raster.scanline_mask) return effect(Effect::scanline_mask);
    if ((flags&(8u|1024u))==(8u|1024u)) {
        // PABE selects the RGB equation only. ZB_ONLY and raw alpha
        // writes have no destination color dependency. Keep the original
        // discrete texture taps if sampled opacity reaches the framebuffer.
        if (writable&7u) return effect(Effect::per_pixel_blend);
        if ((writable&8u) && raster.texture_opacity!=TextureOpacity::vertex)
            result.exact_texel_filter=true;
    }
    if (!(flags&2048u) && (writable&7u)) return effect(Effect::color_wrap);

    if ((flags&8u) && (writable&7u)) {
        const auto a=raster.blend_a,b=raster.blend_b,c=raster.blend_c,d=raster.blend_d;
        if (a==3 || b==3 || c==3 || d==3) return effect(Effect::invalid_material);
        // A cancelled term never needs the destination alpha or its factor.
        if (a==b || (c==2 && !result.fixed)) {
            if (d==1) result.intent=Intent::preserve,result.source=Factor::zero,result.destination=Factor::one;
            else if (d==2) result.intent=Intent::zero,result.source=Factor::zero;
        } else {
            if (c==1 && raster.color_format!=1) return effect(Effect::destination_alpha);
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
                result.destination=d==1 ? Factor::one : Factor::zero;result.premultiply=Premultiply::floor_product;
            } else if (a==2 && b==0 && d==1) {
                result.intent=Intent::subtractive;result.destination=Factor::one;
                result.operation=Operation::reverse_subtract;result.premultiply=Premultiply::ceil_product;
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
    // A zero source weight contributes no RGB to these equations. If only
    // zero can fail, FB_ONLY/RGB_ONLY has no attachment effect on failure:
    // keep the accepted color/Z draw and its original filtered alpha test.
    const bool fails_only_zero=proof.zero_only_failure ||
        (raster.alpha==AlphaCompare::greater_equal && raster.reference==1) ||
        ((raster.alpha==AlphaCompare::greater || raster.alpha==AlphaCompare::not_equal) && !raster.reference);
    const bool zero_keeps_rgb=result.source_weight && (result.intent==Intent::source_over ||
        result.intent==Intent::additive || result.intent==Intent::subtractive);
    if (fails_only_zero && zero_keeps_rgb && (fail==3 || (fail==1 && !(color_mask&8u)))) {
        if (outcome==0) return result;
        if (count==2) count=1;
    }
    // Fully faded models and particles can remain in the scene while their
    // author continues animating them. A color-only RGB pass with zero
    // contribution leaves both the framebuffer and the depth buffer intact.
    if (proof.zero_source_weight && zero_keeps_rgb && count==1 &&
        !coverage_passes[0].depth_write && !(coverage_passes[0].color_mask&8u)) return result;
    // When every writable source-over sample has unit weight, RGB and alpha
    // share the ordinary replacement pass. This also applies to the ink in
    // a cutout once its zero-weight outcome has been removed.
    if ((proof.unit_source_weight ||
         (proof.unit_only_pass && count==1 && coverage_passes[0].gate==Gate::passed)) &&
        result.intent==Intent::source_over && result.source_weight) {
        result.intent=Intent::opaque;
        result.source_weight=false;
        result.destination=Factor::zero;
        result.premultiply=Premultiply::none;
    }
    if (result.intent==Intent::opaque && count==1 && coverage_passes[0].gate==Gate::passed)
        result.intent=Intent::cutout;
    // A rejected ZB_ONLY fragment still writes depth. Zero shader color
    // and weight preserve RGB for source-over, additive and subtractive
    // blending when the attachment does not write physical alpha.
    const bool preserves_rgb_at_zero=(result.intent==Intent::source_over && result.source_weight) ||
        result.intent==Intent::additive || result.intent==Intent::subtractive;
    if (count==2 && fail==2 && !(color_mask&8u) && preserves_rgb_at_zero) {
        coverage_passes[0].gate=Gate::color_or_depth;
        count=1;
    }
    // With read-only depth, stored alpha can keep the author's gate while
    // both RGB_ONLY outcomes share one ordered RGB draw. Keep the same
    // exact texture filtering used by the original gated shader.
    if (count==2 && fail==3 && !write_depth && !proof.dual_source && result.uses_alpha_factor() && (color_mask&8u)) {
        result.passes[0]={Gate::passed,8,false,true};
        result.passes[1]={Gate::all,coverage_passes[1].color_mask};
        result.exact_texel_filter=true;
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

constexpr Material compile(const AuthoredRaster &raster,Inputs inputs={}) {
    return compile_proven(raster,prove(raster,inputs));
}

constexpr Material compile(const std::uint32_t *s,Inputs inputs={}) {
    return compile(decode(s),inputs);
}

} // namespace ps2::renderer::gpu::hw::pc_material
