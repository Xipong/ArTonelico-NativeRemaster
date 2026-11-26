#include "at1/material_pipeline.hpp"
#include "at1/wgpu_scene.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace at1::wgpu_scene {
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
@fragment fn fs(in: VertexOut) -> @location(0) vec4f {
    let texel = textureSample(image, scene_sampler, in.uv);
    let alpha = texel.a * in.tint.a;
    if (!passes_alpha(in.alpha_test, alpha)) { discard; }
    return vec4f(texel.rgb * in.tint.rgb * in.tint.a, alpha);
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
constexpr WGPUStringView name(std::string_view value) { return {value.data(), value.size()}; }
constexpr WGPUBlendComponent blend(WGPUBlendFactor src, WGPUBlendFactor dst) {
    return {WGPUBlendOperation_Add, src, dst};
}

WGPURenderPipeline pipeline(WGPUDevice device, WGPUShaderModule module,
                            WGPUPipelineLayout layout, Paint paint, NearDepth near_depth, bool depth_write,
                            bool interpolate) {
    const bool solid = paint == Paint::solid;
    const bool coverage = reads_backdrop(paint);
    const bool rgb_only = samples_straight(paint) || coverage;
    const bool subtractive = paint == Paint::subtractive_rgb;
    constexpr auto one = WGPUBlendFactor_One;
    constexpr auto inverse = WGPUBlendFactor_OneMinusSrcAlpha;
    const WGPUBlendState alpha{subtractive ? WGPUBlendComponent{WGPUBlendOperation_ReverseSubtract,one,one} :
        blend(one, (paint==Paint::additive || paint==Paint::surface_additive || rgb_only) ? one : inverse),
        blend(one,paint==Paint::source_over_replace_alpha ? WGPUBlendFactor_Zero : inverse)};
    auto color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = MaterialPipeline::color_format;
    color.blend = solid || coverage ? nullptr : &alpha;
    if (rgb_only) color.writeMask = WGPUColorWriteMask_Red | WGPUColorWriteMask_Green | WGPUColorWriteMask_Blue;
    auto depth = WGPU_DEPTH_STENCIL_STATE_INIT;
    depth.format = MaterialPipeline::depth_format;
    depth.depthCompare = near_depth==NearDepth::large ? WGPUCompareFunction_GreaterEqual : WGPUCompareFunction_LessEqual;
    depth.depthWriteEnabled = depth_write ? WGPUOptionalBool_True : WGPUOptionalBool_False;

    auto fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = name(paint==Paint::surface_source_over || paint==Paint::surface_additive ? "fs_surface" :
                              paint==Paint::nonzero_source_over_rgb ? "fs_nonzero_source_over_rgb" :
                              coverage ? "fs_coverage_source_over_rgb" : subtractive ? "fs_subtractive_rgb" :
                              rgb_only ? "fs_modulated_add_rgb" : "fs");
    fragment.targetCount = 1;
    fragment.targets = &color;

    const std::array formats{WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x2,
                             WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32};
    const std::array offsets{offsetof(Vertex,x), offsetof(Vertex,u), offsetof(Vertex,r), offsetof(Vertex,w)};
    WGPUVertexAttribute attributes[4];
    for (unsigned i = 0; i < formats.size(); ++i) {
        attributes[i] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attributes[i].format = formats[i];
        attributes[i].offset = offsets[i];
        attributes[i].shaderLocation = i;
    }
    WGPUVertexBufferLayout vertices[]{WGPU_VERTEX_BUFFER_LAYOUT_INIT,WGPU_VERTEX_BUFFER_LAYOUT_INIT};
    vertices[0].stepMode = WGPUVertexStepMode_Vertex;
    vertices[0].arrayStride = sizeof(Vertex);
    vertices[0].attributeCount = formats.size();
    vertices[0].attributes = attributes;
    WGPUVertexAttribute endpoint[]{attributes[0], attributes[3]};
    if (interpolate) {
        // Same immutable layout; only clip position is read from the previous pose.
        endpoint[0].shaderLocation = 4;
        endpoint[1].shaderLocation = 5;
        vertices[1] = vertices[0];
        vertices[1].attributeCount = 2;
        vertices[1].attributes = endpoint;
    }
    auto desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.vertex.module = module;
    desc.vertex.entryPoint = name(interpolate ? "vs_interpolated" : "vs");
    desc.vertex.bufferCount = interpolate ? 2 : 1;
    desc.vertex.buffers = vertices;
    desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    desc.primitive.cullMode = WGPUCullMode_None;
    desc.depthStencil = &depth;
    desc.fragment = &fragment;
    return wgpuDeviceCreateRenderPipeline(device, &desc);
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
    for (auto *set : {&pipelines_, &interpolated_}) for (auto &variants : *set) for (auto &p : variants) {
        if (p) wgpuRenderPipelineRelease(p);
        p = nullptr;
    }
    for (auto &s : samplers_) {
        if (s) wgpuSamplerRelease(s);
        s = nullptr;
    }
    if (materials_) wgpuBindGroupLayoutRelease(materials_);
    materials_ = nullptr;
}

bool MaterialPipeline::init(WGPUDevice device, NearDepth depth, Interpolation interpolation) {
    reset();
    if (!device || (depth!=NearDepth::small && depth!=NearDepth::large) ||
        (interpolation!=Interpolation::disabled && interpolation!=Interpolation::enabled)) return false;
    depth_ = depth;
    WGPUBindGroupLayoutEntry entries[] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    entries[0].visibility = entries[1].visibility = WGPUShaderStage_Fragment;
    entries[0].texture.sampleType = WGPUTextureSampleType_Float;
    entries[0].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[1].binding = 1;
    entries[1].sampler.type = WGPUSamplerBindingType_Filtering;
    auto material_desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    material_desc.entryCount = 2;
    material_desc.entries = entries;
    materials_ = wgpuDeviceCreateBindGroupLayout(device, &material_desc);
    if (!materials_) return false;
    for (unsigned i = 0; i < samplers_.size(); ++i) {
        auto sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sampler.magFilter = sampler.minFilter = i ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
        samplers_[i] = wgpuDeviceCreateSampler(device, &sampler);
        if (!samplers_[i]) { reset(); return false; }
    }
    auto layout_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = 1;
    layout_desc.bindGroupLayouts = &materials_;
    const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_desc);
    if (!layout) { reset(); return false; }
    const WGPUBindGroupLayout groups[]{materials_,materials_};
    layout_desc.bindGroupLayouts = groups;
    layout_desc.bindGroupLayoutCount = 2;
    const auto coverage_layout=wgpuDeviceCreatePipelineLayout(device,&layout_desc);
    if (!coverage_layout) { wgpuPipelineLayoutRelease(layout); reset(); return false; }
    const auto create = [&](Pipelines &set, std::string_view code, bool interpolate) {
        auto wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = name(code);
        auto module_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.nextInChain = &wgsl.chain;
        const auto module = wgpuDeviceCreateShaderModule(device, &module_desc);
        bool ready = module != nullptr;
        if (module) {
            for (unsigned i = 0; ready && i < set.size(); ++i) {
                for (unsigned write = 0; ready && write < set[i].size(); ++write) {
                    auto &variant = set[i][write];
                    const auto paint=static_cast<Paint>(i);
                    variant = pipeline(device, module, reads_backdrop(paint) ? coverage_layout : layout,
                                       paint, depth_, write != 0, interpolate);
                    ready = variant != nullptr;
                }
            }
            wgpuShaderModuleRelease(module);
        }
        return ready;
    };
    bool ready = create(pipelines_, shader, false);
    if (ready && interpolation == Interpolation::enabled) {
        std::string motion(shader);
        motion.append(motion_vertex);
        ready = create(interpolated_, motion, true);
    }
    wgpuPipelineLayoutRelease(layout);
    wgpuPipelineLayoutRelease(coverage_layout);
    if (!ready) reset();
    return ready;
}

WGPUBindGroup MaterialPipeline::create_material(WGPUDevice device,WGPUTextureView texture,bool linear) const {
    if (!materials_ || !device || !texture) return nullptr;
    WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].textureView = texture;
    entries[1].binding = 1;
    entries[1].sampler = samplers_[linear];
    auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = materials_;
    desc.entryCount = 2;
    desc.entries = entries;
    return wgpuDeviceCreateBindGroup(device, &desc);
}

WGPURenderPipeline MaterialPipeline::select(Paint paint, const MaterialPolicy &policy,
                                            bool interpolated) const noexcept {
    if (paint >= Paint::count || !policy.valid()) return nullptr;
    const auto write = policy.depth_write;
    const bool depth_write = write == DepthWrite::enabled ||
        (write == DepthWrite::paint_default && paint == Paint::solid);
    const auto &set = interpolated ? interpolated_ : pipelines_;
    return set[static_cast<unsigned>(paint)][depth_write];
}

} // namespace at1::wgpu_scene
