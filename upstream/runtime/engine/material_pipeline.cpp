#include "at1/material_pipeline.hpp"
#include "at1/vulkan_scene.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace at1::vulkan_scene {
namespace {
constexpr std::string_view shader = R"(
struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    @location(1) tint: vec4f,
    @location(2) @interpolate(flat) alpha_test: u32,
}
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var scene_sampler: sampler;
@group(1) @binding(0) var backdrop_image: texture_2d<f32>;
@vertex fn vs(@location(0) xyz: vec3f, @location(1) uv: vec2f,
              @location(2) tint: vec4f, @location(3) w: f32,
              @builtin(instance_index) alpha_test: u32) -> VertexOut {
    return VertexOut(vec4f(xyz, w), uv, tint, alpha_test);
}
fn passes_alpha(test: u32, alpha: f32) -> bool {
    let comparison = (test >> 8u) & 7u;
    if (comparison == 0u) { return true; }
    let reference = test & 255u;
    let value = u32(floor(clamp(alpha, 0.0, 1.0) * 255.0 + 0.5));
    switch comparison {
        case 2u: { return value < reference; }
        case 3u: { return value <= reference; }
        case 4u: { return value == reference; }
        case 5u: { return value >= reference; }
        case 6u: { return value > reference; }
        case 7u: { return value != reference; }
        default: { return false; }
    }
}
fn source_color(in: VertexOut) -> vec4f {
    let texel = textureSample(image, scene_sampler, in.uv);
    let alpha = texel.a * in.tint.a;
    if (!passes_alpha(in.alpha_test, alpha)) { discard; }
    return vec4f(texel.rgb * in.tint.rgb * in.tint.a, alpha);
}
@fragment fn fs(in: VertexOut) -> @location(0) vec4f {
    return source_color(in);
}
struct PairedDepthOut {
    @location(0) color: vec4f,
    @location(1) exact: u32,
}
@fragment fn fs_paired_depth(in: VertexOut) -> PairedDepthOut {
    // The attachment depth test and this fragment use the same rasterized Z.
    // The scene owner admits only destinations where preserving an equal old
    // value is equivalent to rounding it onto this grid.
    let exact = u32(clamp(round(in.position.z * 16777216.0), 0.0, 16777215.0));
    return PairedDepthOut(source_color(in), exact);
}
@fragment fn fs_surface(in: VertexOut) -> @location(0) vec4f {
    let texel = textureSample(image, scene_sampler, in.uv);
    let coverage = select(0.0, 1.0, any(texel != vec4f(0.0)));
    let alpha = coverage * in.tint.a;
    if (!passes_alpha(in.alpha_test, alpha)) { discard; }
    // This producer keeps straight RGB history, even after a transparent
    // sample replaces its alpha. Resolve its mask before premultiplication.
    return vec4f(clamp(texel.rgb * in.tint.rgb, vec3f(0.0), vec3f(1.0)) * alpha, alpha);
}
fn straight_modulated(in: VertexOut) -> vec4u {
    // Filter straight color and opacity separately. Target alpha is masked out.
    let texel = textureSample(image, scene_sampler, in.uv);
    let sample_bytes = vec4u(round(texel * 255.0));
    let tint_bytes = vec4u(clamp(round(in.tint * 128.0), vec4f(0.0), vec4f(255.0)));
    return min((sample_bytes * tint_bytes) >> vec4u(7u), vec4u(255u));
}
@fragment fn fs_modulated_add_rgb(in: VertexOut) -> @location(0) vec4f {
    let c = straight_modulated(in);
    if (!passes_alpha(in.alpha_test, f32(c.a) / 255.0)) { discard; }
    let weight = in.alpha_test >> 11u;
    let rgb = ((c.rgb * weight) >> vec3u(8u)) * c.a >> vec3u(7u);
    return vec4f(vec3f(rgb) / 255.0, 0.0);
}
@fragment fn fs_subtractive_rgb(in: VertexOut) -> @location(0) vec4f {
    let c = straight_modulated(in);
    if (!passes_alpha(in.alpha_test, f32(c.a) / 255.0)) { discard; }
    let weight = in.alpha_test >> 11u;
    return vec4f(vec3f((c.rgb * weight) >> vec3u(8u)) / 255.0, 0.0);
}
fn compose_coverage(in: VertexOut, coverage: f32) -> vec4f {
    let alpha = u32(clamp(round(coverage * in.tint.a * 128.0), 0.0, 255.0));
    if (!passes_alpha(in.alpha_test, f32(alpha) / 255.0)) { discard; }
    let previous = textureLoad(backdrop_image, vec2i(in.position.xy), 0);
    let destination = round(previous.rgb * 255.0);
    let source = round(clamp(in.tint.rgb, vec3f(0.0), vec3f(1.0)) * 255.0);
    // Keep the signed product until its final clamp. Factors above one can
    // darken one channel while brightening another; ordinary UNORM blend
    // factors cannot express that operation without losing information.
    let rgb = clamp(floor((source - destination) * f32(alpha) / 128.0) + destination,
                    vec3f(0.0), vec3f(255.0));
    return vec4f(rgb / 255.0, previous.a);
}
@fragment fn fs_coverage_source_over_rgb(in: VertexOut) -> @location(0) vec4f {
    // The ordinary surface contract carries coverage in its alpha channel.
    return compose_coverage(in, textureSample(image, scene_sampler, in.uv).a);
}
@fragment fn fs_nonzero_source_over_rgb(in: VertexOut) -> @location(0) vec4f {
    // An alpha-replacing producer retains blended color history. A transparent
    // draw can erase covered black, while nonzero retained RGB stays covered.
    let texel = textureSample(image, scene_sampler, in.uv);
    return compose_coverage(in, select(0.0, 1.0, any(texel != vec4f(0.0))));
}
)";
// Opt-in vertex entry point only. Share the unchanged material shaders and
// strip the motion bits before they see the packed alpha/weight policy.
constexpr std::string_view motion_vertex = R"(
fn interpolate_axis(a: f32, b: f32, t: f32) -> f32 {
    // Avoid overflowing the subtraction for wide, opposite-signed endpoints.
    if ((a < 0.0) != (b < 0.0)) {
        return a * (1.0 - t) + b * t;
    }
    return clamp(fma(b - a, t, a), min(a, b), max(a, b));
}
@vertex fn vs_interpolated(@location(0) xyz: vec3f, @location(1) uv: vec2f,
                           @location(2) tint: vec4f, @location(3) w: f32,
                           @location(4) previous: vec3f, @location(5) previous_w: f32,
                           @builtin(instance_index) packed: u32) -> VertexOut {
    let t = f32(packed >> 20u) / 4096.0;
    let position = vec3f(interpolate_axis(previous.x, xyz.x, t),
                         interpolate_axis(previous.y, xyz.y, t),
                         interpolate_axis(previous.z, xyz.z, t));
    return VertexOut(vec4f(position, interpolate_axis(previous_w, w, t)), uv, tint, packed & 0xfffffu);
}
)";
// A single immutable unit quad serves every HSE instance. Only these source
// coefficients change. Integer alignment and EE truncating additions preserve
// the authored half-pixel/atlas conventions before the target chart is applied.
constexpr std::string_view sprite_vertex = R"(
struct SpriteState {
    x: vec4f, y: vec4f, uv: vec4f, tint: vec4f, chart: vec4f, params: vec4f,
    axis: vec4i, model: mat4x4f, view: mat4x4f, projection: mat4x4f,
    wave: vec4f, box: vec4f, clip: mat4x4f,
}
@group(2) @binding(0) var<uniform> sprite: SpriteState;
fn ee_add(a: f32,b: f32) -> f32 {
    var wa=bitcast<u32>(a);var wb=bitcast<u32>(b);
    var ea=i32((wa>>23u)&255u);var eb=i32((wb>>23u)&255u);
    var ma=select(0u,(wa&0x7fffffu)|0x800000u,ea!=0);
    var mb=select(0u,(wb&0x7fffffu)|0x800000u,eb!=0);
    if(mb==0u) { return select(bitcast<f32>((wa&wb)&0x80000000u),a,ma!=0u); }
    if(ma==0u) { return b; }
    if(eb>ea || (eb==ea && mb>ma)) {
        let tw=wa;wa=wb;wb=tw;let te=ea;ea=eb;eb=te;let tm=ma;ma=mb;mb=tm;
    }
    let difference=ea-eb;
    ma=ma<<1u;
    mb=select((mb<<1u)>>u32(min(difference,31)),0u,difference>25);
    if(((wa^wb)&0x80000000u)!=0u) {
        ma=ma-mb;if(ma==0u) { return 0.0; }
        let shift=countLeadingZeros(ma)-7u;ma=ma<<shift;ea=ea-i32(shift);
    } else {
        ma=ma+mb;if((ma&0x2000000u)!=0u) { ma=ma>>1u;ea=ea+1; }
    }
    let sign=wa&0x80000000u;
    if(ea<=0) { return bitcast<f32>(sign); }
    if(ea>255) { return bitcast<f32>(sign|0x7fffffffu); }
    return bitcast<f32>(sign|(u32(ea)<<23u)|((ma>>1u)&0x7fffffu));
}
// EE multiplication truncates a 24-bit mantissa product and retains the
// source multiplier's Booth correction; ordinary IEEE multiplication cannot
// reproduce integer wave offsets near a truncation boundary.
fn source_mul(a: f32,b: f32,booth: bool) -> f32 {
    let wa=bitcast<u32>(a);let wb=bitcast<u32>(b);
    let ea=(wa>>23u)&255u;let eb=(wb>>23u)&255u;
    let sign=(wa^wb)&0x80000000u;
    if(ea==0u || eb==0u) { return bitcast<f32>(sign); }
    let ma=(wa&0x7fffffu)|0x800000u;let mb=(wb&0x7fffffu)|0x800000u;
    let low=(ma&65535u)*(mb&65535u);
    let middle=(ma>>16u)*(mb&65535u)+(ma&65535u)*(mb>>16u);
    var lo=low+(middle<<16u);
    var hi=(ma>>16u)*(mb>>16u)+(middle>>16u)+select(0u,1u,lo<low);
    let correction=select(0u,(mb>>1u)&1u,booth);hi-=select(0u,1u,lo<correction);lo-=correction;
    let large=(hi&0x8000u)!=0u;let shift=select(23u,24u,large);
    let mantissa=(lo>>shift)|(hi<<(32u-shift));
    let exponent=i32(ea)+i32(eb)-127+select(0,1,large);
    if(exponent<=0) { return bitcast<f32>(sign); }
    if(exponent>255) { return bitcast<f32>(sign|0x7fffffffu); }
    return bitcast<f32>(sign|(u32(exponent)<<23u)|(mantissa&0x7fffffu));
}
fn ee_mul(a: f32,b: f32) -> f32 { return source_mul(a,b,true); }
fn vu_mul(a: f32,b: f32) -> f32 { return source_mul(a,b,false); }
fn vu_product(a: mat4x4f,b: vec4f) -> vec4f {
    var out=vec4f(0.0);
    for(var row=0u;row<4u;row++) {
        var value=vu_mul(a[0][row],b.x);
        value=ee_add(value,vu_mul(a[1][row],b.y));
        value=ee_add(value,vu_mul(a[2][row],b.z));
        out[row]=ee_add(value,vu_mul(a[3][row],b.w));
    }
    return out;
}
fn vu_reciprocal(value: f32) -> f32 {
    let raw=bitcast<u32>(value);let sign=raw&0x80000000u;let exponent=(raw>>23u)&255u;
    if(exponent==0u) { return bitcast<f32>(sign|0x7fffffffu); }
    let divisor=(raw&0x7fffffu)|0x800000u;
    if(divisor==0x800000u) { return bitcast<f32>(sign|((254u-exponent)<<23u)); }
    // 2^47 / a 24-bit mantissa, with exact truncation. The integer remainder
    // remains below 2^25, so the source reciprocal needs no f64 extension.
    var remainder=0x800000u;var quotient=0u;
    for(var i=0u;i<24u;i++) {
        remainder=remainder<<1u;quotient=quotient<<1u;
        if(remainder>=divisor) { remainder-=divisor;quotient|=1u; }
    }
    let e=253-i32(exponent);
    if(e<=0) { return bitcast<f32>(sign); }
    return bitcast<f32>(sign|(u32(e)<<23u)|(quotient&0x7fffffu));
}
fn sprite_screen(point: vec4f) -> vec3f {
    let q=vu_reciprocal(point.w);
    return trunc(vec3f(vu_mul(point.x,q)*16.0,vu_mul(point.y,q)*16.0,vu_mul(point.z,q)));
}
fn signed_coefficient(value: f32,positive: bool) -> f32 {
    return bitcast<f32>(bitcast<u32>(value)^select(0x80000000u,0u,positive));
}
fn sprite_local(corner: vec2f) -> vec2f {
    if(sprite.params.w==0.0) {
        let signs=select(vec2i(-1),vec2i(1),corner>vec2f(0.0));
        return vec2f(sprite.axis.xy+sprite.axis.zw*signs);
    }
    let x=ee_add(ee_add(sprite.x.x,signed_coefficient(sprite.x.y,corner.x>0.0)),
        signed_coefficient(sprite.x.z,corner.y>0.0));
    let y=ee_add(ee_add(sprite.y.x,signed_coefficient(sprite.y.y,corner.x>0.0)),
        signed_coefficient(sprite.y.z,corner.y>0.0));
    return select(vec2f(x,y),trunc(vec2f(x,y)),sprite.params.w==1.0 || sprite.y.w==1.0);
}
fn sprite_clip(point: vec2f) -> vec4f {
    return vu_product(sprite.clip,vec4f(point,sprite.x.w,1.0));
}
fn wave_diagonal(band: u32) -> vec4f {
    var angle=ee_add(sprite.wave.x,ee_mul(f32(i32(band)-128),sprite.wave.y));
    let pi=3.141592025756836;
    if(angle>=pi) { angle=ee_add(angle,-2.0*pi); }
    else if(angle< -pi) { angle=ee_add(angle,2.0*pi); }
    let offset=trunc(ee_mul(sprite.wave.z,sin(angle)));
    let horizontal=sprite.params.w==7.0 || sprite.params.w==9.0;
    let a=sprite.box.xy+select(vec2f(f32(band),offset),vec2f(offset,f32(band)),horizontal);
    let b=a+select(vec2f(1.0,sprite.box.w),vec2f(sprite.box.z,1.0),horizontal);
    return vec4f(a,b);
}
@vertex fn vs_sprite(@location(0) xyz: vec3f,@location(1) uv: vec2f,
                     @location(2) unused_tint: vec4f,@location(3) unused_w: f32,
                     @builtin(instance_index) instance: u32) -> VertexOut {
    if(sprite.params.w==10.0) {
        return VertexOut(vec4f(xyz.x,-xyz.y,0.0,1.0),uv,sprite.tint,instance);
    }
    let wave=sprite.params.w>=6.0;
    var point=sprite_local(xyz.xy);
    var texcoord=sprite.uv.xy+uv*sprite.uv.zw;
    var alpha_test=instance;
    var diagonal=vec4f(0.0);
    if(wave) {
        diagonal=wave_diagonal(instance);
        point=select(diagonal.xy,diagonal.zw,xyz.xy>vec2f(0.0));
        let horizontal=sprite.params.w==7.0 || sprite.params.w==9.0;
        let start=f32(instance*256u/u32(sprite.wave.w))/256.0+0.001953125;
        texcoord=select(vec2f(start+uv.x/256.0,uv.y+0.001953125),
            vec2f(uv.x+0.001953125,start+uv.y/256.0),horizontal);
        alpha_test=u32(sprite.axis.x);
    }
    var position=vec4f((point.x-sprite.chart.x-sprite.chart.z)*sprite.params.x/sprite.chart.z,
        (sprite.chart.w-(point.y-sprite.chart.y))/sprite.chart.w,sprite.params.z,1.0);
    if(sprite.params.w>=2.0) {
        var visible=true;
        var screen=vec3f(0.0);
        if(wave || sprite.params.w==3.0 || sprite.params.w==5.0) {
            var a=sprite_local(vec2f(-1.0));var b=sprite_local(vec2f(1.0));
            if(wave) { a=diagonal.xy;b=diagonal.zw; }
            let pa=sprite_clip(a);let pb=sprite_clip(b);
            let sa=sprite_screen(pa);let sb=sprite_screen(pb);
            screen=vec3f(select(sa.x,sb.x,xyz.x>0.0),select(sa.y,sb.y,xyz.y>0.0),sb.z);
            visible=pa.w>0.0 && pb.w>0.0;
        } else {
            let source=sprite_clip(point);
            visible=source.w>0.0;screen=sprite_screen(source);
        }
        position=vec4f((screen.x-sprite.chart.x-sprite.chart.z)*sprite.params.x/sprite.chart.z,
            (sprite.chart.w-(screen.y-sprite.chart.y))/sprite.chart.w,screen.z*sprite.params.y,1.0);
        if(!visible) { position=vec4f(2.0,2.0,2.0,1.0); }
    }
    return VertexOut(position,texcoord,sprite.tint,alpha_test);
}

)";
constexpr At1HalStringView name(std::string_view value) { return {value.data(), value.size()}; }
constexpr At1HalBlendComponent blend(At1HalBlendFactor src, At1HalBlendFactor dst) {
    return {At1HalBlendOperation_Add, src, dst};
}

At1HalRenderPipeline pipeline(At1HalDevice device, At1HalShaderModule module,
                            At1HalPipelineLayout layout, Paint paint, NearDepth near_depth, bool depth_write,
                            bool interpolate,bool sprite=false,bool paired_depth=false) {
    const bool solid = paint == Paint::solid;
    const bool coverage = reads_backdrop(paint);
    const bool rgb_only = samples_straight(paint) || coverage;
    const bool subtractive = paint == Paint::subtractive_rgb;
    constexpr auto one = At1HalBlendFactor_One;
    constexpr auto inverse = At1HalBlendFactor_OneMinusSrcAlpha;
    const At1HalBlendState alpha{subtractive ? At1HalBlendComponent{At1HalBlendOperation_ReverseSubtract,one,one} :
        blend(one, (paint==Paint::additive || paint==Paint::surface_additive || rgb_only) ? one : inverse),
        blend(one,paint==Paint::source_over_replace_alpha ? At1HalBlendFactor_Zero : inverse)};
    At1HalColorTargetState colors[]{AT1_HAL_COLOR_TARGET_STATE_INIT,AT1_HAL_COLOR_TARGET_STATE_INIT};
    colors[0].format = MaterialPipeline::color_format;
    colors[0].blend = solid || coverage ? nullptr : &alpha;
    if (rgb_only) colors[0].writeMask = At1HalColorWriteMask_Red | At1HalColorWriteMask_Green | At1HalColorWriteMask_Blue;
    colors[1].format = At1HalTextureFormat_R32Uint;
    colors[1].writeMask = depth_write ? At1HalColorWriteMask_Red : At1HalColorWriteMask_None;
    auto depth = AT1_HAL_DEPTH_STENCIL_STATE_INIT;
    depth.format = MaterialPipeline::depth_format;
    depth.depthCompare = near_depth==NearDepth::large ? At1HalCompareFunction_GreaterEqual : At1HalCompareFunction_LessEqual;
    depth.depthWriteEnabled = depth_write ? At1HalOptionalBool_True : At1HalOptionalBool_False;

    auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = name(paired_depth ? "fs_paired_depth" : paint==Paint::surface_source_over || paint==Paint::surface_additive ? "fs_surface" :
                              paint==Paint::nonzero_source_over_rgb ? "fs_nonzero_source_over_rgb" :
                              coverage ? "fs_coverage_source_over_rgb" : subtractive ? "fs_subtractive_rgb" :
                              rgb_only ? "fs_modulated_add_rgb" : "fs");
    fragment.targetCount = paired_depth ? 2 : 1;
    fragment.targets = colors;

    const std::array formats{At1HalVertexFormat_Float32x3, At1HalVertexFormat_Float32x2,
                             At1HalVertexFormat_Float32x4, At1HalVertexFormat_Float32};
    const std::array offsets{offsetof(Vertex,x), offsetof(Vertex,u), offsetof(Vertex,r), offsetof(Vertex,w)};
    At1HalVertexAttribute attributes[4];
    for (unsigned i = 0; i < formats.size(); ++i) {
        attributes[i] = AT1_HAL_VERTEX_ATTRIBUTE_INIT;
        attributes[i].format = formats[i];
        attributes[i].offset = offsets[i];
        attributes[i].shaderLocation = i;
    }
    At1HalVertexBufferLayout vertices[]{AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT,AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT};
    vertices[0].stepMode = At1HalVertexStepMode_Vertex;
    vertices[0].arrayStride = sizeof(Vertex);
    vertices[0].attributeCount = formats.size();
    vertices[0].attributes = attributes;
    At1HalVertexAttribute endpoint[]{attributes[0], attributes[3]};
    if (interpolate) {
        // Same immutable layout; only clip position is read from the previous pose.
        endpoint[0].shaderLocation = 4;
        endpoint[1].shaderLocation = 5;
        vertices[1] = vertices[0];
        vertices[1].attributeCount = 2;
        vertices[1].attributes = endpoint;
    }
    auto desc = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.vertex.module = module;
    desc.vertex.entryPoint = name(sprite ? "vs_sprite" : interpolate ? "vs_interpolated" : "vs");
    desc.vertex.bufferCount = interpolate ? 2 : 1;
    desc.vertex.buffers = vertices;
    desc.primitive.topology = At1HalPrimitiveTopology_TriangleList;
    desc.primitive.cullMode = At1HalCullMode_None;
    desc.depthStencil = &depth;
    desc.fragment = &fragment;
    return at1HalDeviceCreateRenderPipeline(device, &desc);
}
} // namespace

std::optional<ResolvedMaterial> resolve_material(const effect_author::Material &m) noexcept {
    if (!m.valid()) return {};
    constexpr std::array comparisons{AlphaCompare::always,AlphaCompare::never,AlphaCompare::less,
        AlphaCompare::less_equal,AlphaCompare::equal,AlphaCompare::greater_equal,
        AlphaCompare::greater,AlphaCompare::not_equal};
    constexpr std::array paints{Paint::source_over,Paint::additive,Paint::modulated_add_rgb,Paint::subtractive_rgb,
                                Paint::coverage_source_over_rgb,Paint::source_over_replace_alpha};
    auto paint=paints[static_cast<unsigned>(m.blend)];
    if (m.coverage==effect_author::Material::Coverage::nonzero_color_or_alpha) {
        if (m.uses_surface_coverage()) paint=Paint::nonzero_source_over_rgb;
        else paint=m.blend==effect_author::Material::Blend::additive ? Paint::surface_additive : Paint::surface_source_over;
    }
    return ResolvedMaterial{paint,
        {{comparisons[static_cast<unsigned>(m.alpha.compare)],m.alpha.reference},
         m.depth_write ? DepthWrite::enabled : DepthWrite::disabled,m.rgb_weight}};
}

MaterialPipeline::~MaterialPipeline() { reset(); }

void MaterialPipeline::reset() {
    for (auto *set : {&pipelines_, &interpolated_, &sprite_pipelines_}) for (auto &variants : *set) for (auto &p : variants) {
        if (p) at1HalRenderPipelineRelease(p);
        p = nullptr;
    }
    for (auto &variants : paired_source_over_) for (auto &p : variants) {
        if (p) at1HalRenderPipelineRelease(p);
        p = nullptr;
    }
    for (auto &s : samplers_) {
        if (s) at1HalSamplerRelease(s);
        s = nullptr;
    }
    if (materials_) at1HalDescriptorSetLayoutRelease(materials_);
    materials_ = nullptr;
    if(sprites_)at1HalDescriptorSetLayoutRelease(sprites_);
    sprites_=nullptr;
}

bool MaterialPipeline::init(At1HalDevice device, NearDepth depth, Interpolation interpolation) {
    reset();
    if (!device || (depth!=NearDepth::small && depth!=NearDepth::large) ||
        (interpolation!=Interpolation::disabled && interpolation!=Interpolation::enabled)) return false;
    depth_ = depth;
    At1HalDescriptorSetLayoutEntry entries[] = {AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    entries[0].visibility = entries[1].visibility = At1HalShaderStage_Fragment;
    entries[0].texture.sampleType = At1HalTextureSampleType_Float;
    entries[0].texture.viewDimension = At1HalTextureViewDimension_2D;
    entries[1].binding = 1;
    entries[1].sampler.type = At1HalSamplerBindingType_Filtering;
    auto material_desc = AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    material_desc.entryCount = 2;
    material_desc.entries = entries;
    materials_ = at1HalDeviceCreateDescriptorSetLayout(device, &material_desc);
    if (!materials_) return false;
    for (unsigned i = 0; i < samplers_.size(); ++i) {
        auto sampler = AT1_HAL_SAMPLER_DESCRIPTOR_INIT;
        sampler.magFilter = sampler.minFilter = i ? At1HalFilterMode_Linear : At1HalFilterMode_Nearest;
        samplers_[i] = at1HalDeviceCreateSampler(device, &sampler);
        if (!samplers_[i]) { reset(); return false; }
    }
    auto sprite_entry=AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    sprite_entry.visibility=At1HalShaderStage_Vertex;sprite_entry.buffer.type=At1HalBufferBindingType_Uniform;
    sprite_entry.buffer.hasDynamicOffset=true;sprite_entry.buffer.minBindingSize=sizeof(SpriteState);
    auto sprite_desc=AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    sprite_desc.entryCount=1;sprite_desc.entries=&sprite_entry;
    sprites_=at1HalDeviceCreateDescriptorSetLayout(device,&sprite_desc);
    auto empty_desc=AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    const auto empty=at1HalDeviceCreateDescriptorSetLayout(device,&empty_desc);
    if (!sprites_ || !empty) {
        if (empty) at1HalDescriptorSetLayoutRelease(empty);
        reset();
        return false;
    }
    const auto make_layout=[&](std::span<const At1HalDescriptorSetLayout> groups) {
        auto desc=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        desc.descriptorSetLayouts=groups.data();
        desc.descriptorSetLayoutCount=groups.size();
        return at1HalDeviceCreatePipelineLayout(device,&desc);
    };
    const auto layout=make_layout(std::array{materials_});
    const auto coverage_layout=make_layout(std::array{materials_,materials_});
    // The sprite uniform keeps its group 2 shader slot. Ordinary sprite
    // entry points do not read group 1 and need no descriptor set there.
    const auto sprite_layout=make_layout(std::array{materials_,empty,sprites_});
    const auto sprite_coverage_layout=make_layout(std::array{materials_,materials_,sprites_});
    at1HalDescriptorSetLayoutRelease(empty);
    const auto release_layouts=[&] {
        for (auto handle:{layout,coverage_layout,sprite_layout,sprite_coverage_layout})
            if (handle) at1HalPipelineLayoutRelease(handle);
    };
    if (!layout || !coverage_layout || !sprite_layout || !sprite_coverage_layout) {
        release_layouts();
        reset();
        return false;
    }
    const auto create = [&](Pipelines &set, std::string_view code, bool interpolate,bool sprite=false) {
        auto module_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.code = name(code);
        const auto module = at1HalCompileShader(device, &module_desc);
        bool ready = module != nullptr;
        if (module) {
            for (unsigned i = 0; ready && i < set.size(); ++i) {
                for (unsigned write = 0; ready && write < set[i].size(); ++write) {
                    auto &variant = set[i][write];
                    const auto paint=static_cast<Paint>(i);
                    const auto bindings=reads_backdrop(paint)
                        ? (sprite ? sprite_coverage_layout : coverage_layout) : (sprite ? sprite_layout : layout);
                    variant=pipeline(device,module,bindings,paint,depth_,write!=0,interpolate,sprite);
                    ready = variant != nullptr;
                }
            }
            if (ready && !interpolate && depth_==NearDepth::large) {
                for (unsigned write=0;ready && write<2;++write) {
                    auto &p=paired_source_over_[sprite][write];
                    p=pipeline(device,module,sprite ? sprite_layout : layout,Paint::source_over,depth_,
                        write!=0,false,sprite,true);
                    ready=p!=nullptr;
                }
            }
            at1HalShaderModuleRelease(module);
        }
        return ready;
    };
    bool ready = create(pipelines_, shader, false);
    if (ready && interpolation == Interpolation::enabled) {
        std::string motion(shader);
        motion.append(motion_vertex);
        ready = create(interpolated_, motion, true);
    }
    if(ready) { std::string code(shader);code.append(sprite_vertex);ready=create(sprite_pipelines_,code,false,true); }
    release_layouts();
    if (!ready) reset();
    return ready;
}

At1HalDescriptorSet MaterialPipeline::create_material(At1HalDevice device,At1HalTextureView texture,bool linear) const {
    if (!materials_ || !device || !texture) return nullptr;
    At1HalDescriptorSetEntry entries[] = {AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT, AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].textureView = texture;
    entries[1].binding = 1;
    entries[1].sampler = samplers_[linear];
    auto desc = AT1_HAL_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout = materials_;
    desc.entryCount = 2;
    desc.entries = entries;
    return at1HalDeviceCreateDescriptorSet(device, &desc);
}

At1HalDescriptorSet MaterialPipeline::create_sprite(At1HalDevice device,At1HalBuffer buffer,std::uint64_t bytes) const {
    if(!sprites_ || !device || !buffer || bytes!=sizeof(SpriteState))return nullptr;
    auto entry=AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT;entry.buffer=buffer;entry.size=bytes;
    auto desc=AT1_HAL_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=sprites_;desc.entryCount=1;desc.entries=&entry;
    return at1HalDeviceCreateDescriptorSet(device,&desc);
}

At1HalRenderPipeline MaterialPipeline::select(Paint paint, const MaterialPolicy &policy,
                                            bool interpolated,bool sprite,bool paired_depth) const noexcept {
    if (paint >= Paint::count || !policy.valid()) return nullptr;
    if (paired_depth) return !interpolated && paint==Paint::source_over ?
        paired_source_over_[sprite][policy.writes_depth(paint)] : nullptr;
    const auto &set = sprite ? sprite_pipelines_ : interpolated ? interpolated_ : pipelines_;
    return set[static_cast<unsigned>(paint)][policy.writes_depth(paint)];
}

} // namespace at1::vulkan_scene
