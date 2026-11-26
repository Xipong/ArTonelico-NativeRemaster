#include "at1/wgpu_scene.hpp"
#include "at1/wgpu_hse.hpp"
#include "at1/wgpu_wave.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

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
fn image_tap(position: vec2i, repeat: bool, binary: bool) -> vec4f {
    let size = vec2i(textureDimensions(image));
    var pixel = clamp(position, vec2i(0), size - vec2i(1));
    if (repeat) { pixel = ((position % size) + size) % size; }
    let texel = textureLoad(image, pixel, 0);
    if (!binary) { return texel; }
    return vec4f(texel.rgb, select(0.0, 1.0, any(texel != vec4f(0.0))));
}
fn sampled_image(in: VertexOut, binary: bool) -> vec4f {
    let flags = in.alpha_test >> 11u;
    let repeat = (flags & 256u) != 0u;
    let position = in.uv * vec2f(textureDimensions(image));
    if ((flags & 128u) == 0u) { return image_tap(vec2i(floor(position)), repeat, binary); }
    // Derive the mask per source texel, before bilinear filtering. Testing
    // the interpolated color instead would make every edge fully covered.
    let base = floor(position - vec2f(0.5));
    let fraction = position - vec2f(0.5) - base;
    let pixel = vec2i(base);
    return mix(mix(image_tap(pixel, repeat, binary), image_tap(pixel + vec2i(1,0), repeat, binary), fraction.x),
               mix(image_tap(pixel + vec2i(0,1), repeat, binary), image_tap(pixel + vec2i(1,1), repeat, binary), fraction.x), fraction.y);
}
fn covered_surface(in: VertexOut) -> vec4f {
    return sampled_image(in, true);
}
@fragment fn fs_surface(in: VertexOut) -> @location(0) vec4f {
    let texel = covered_surface(in);
    let coverage = texel.a;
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
    let flags = in.alpha_test >> 11u;
    let test = (flags >> 2u) & 3u;
    let high_alpha = previous.a >= 0.5;
    if ((test == 1u && high_alpha) || (test == 2u && !high_alpha)) { discard; }
    let destination = round(previous.rgb * 255.0);
    let source = round(clamp(in.tint.rgb, vec3f(0.0), vec3f(1.0)) * 255.0);
    // Keep the signed product until its final clamp. Factors above one can
    // darken one channel while brightening another; ordinary UNORM blend
    // factors cannot express that operation without losing information.
    var rgb = clamp(floor((source - destination) * f32(alpha) / 128.0) + destination,
                    vec3f(0.0), vec3f(255.0));
    if ((flags & 16u) != 0u) { rgb = floor(rgb / 8.0) * 8.0; }
    return vec4f(rgb / 255.0, previous.a);
}
@fragment fn fs_coverage_source_over_rgb(in: VertexOut) -> @location(0) vec4f {
    // The ordinary surface contract carries coverage in its alpha channel.
    return compose_coverage(in, textureSample(image, scene_sampler, in.uv).a);
}
@fragment fn fs_nonzero_source_over_rgb(in: VertexOut) -> @location(0) vec4f {
    // An alpha-replacing producer retains blended color history. A transparent
    // draw can erase covered black, while nonzero retained RGB stays covered.
    return compose_coverage(in, covered_surface(in).a);
}
fn compose_ordered(in: VertexOut, source: vec3f, coverage: f32, raw_alpha: bool) -> vec4f {
    let flags = in.alpha_test >> 11u;
    let blend = flags & 3u;
    let test = (flags >> 2u) & 3u;
    let compact = (flags & 16u) != 0u;
    let previous = textureLoad(backdrop_image, vec2i(in.position.xy), 0);
    let high_alpha = previous.a >= 0.5;
    if ((test == 1u && high_alpha) || (test == 2u && !high_alpha)) { discard; }
    // Materials use an authored alpha byte with 128 as unity. Preserve the
    // signed product through the blend; only the completed write is packed.
    let texture_alpha = floor(coverage * 128.0 + 0.5001);
    let a = clamp(floor(texture_alpha * in.tint.a + 0.0001), 0.0, 255.0);
    if (!passes_alpha(in.alpha_test, a / 128.0)) { discard; }
    let texture_rgb = floor(source * 255.0 + vec3f(0.5001));
    let s = clamp(floor(texture_rgb * in.tint.rgb + vec3f(0.0001)), vec3f(0.0), vec3f(255.0));
    let d = round(previous.rgb * 255.0);
    var rgb = floor((s - d) * a / 128.0) + d;
    if ((blend & 1u) != 0u) { rgb = floor(s * a / 128.0) + d; }
    rgb = clamp(rgb, vec3f(0.0), vec3f(255.0));
    var alpha = a / 128.0;
    if ((blend & 2u) == 0u) { alpha += previous.a * select(1.0, 255.0 / 128.0, raw_alpha) * (1.0 - alpha); }
    if (compact) {
        rgb = floor(rgb / 8.0) * 8.0;
        alpha = select(0.0, 1.0, alpha >= 1.0);
    }
    return vec4f(rgb / 255.0, clamp(alpha * select(1.0, 128.0 / 255.0, raw_alpha), 0.0, 1.0));
}
fn ordered_image_color(in: VertexOut, raw_alpha: bool) -> vec4f {
    let texel = sampled_image(in, false);
    let straight = ((in.alpha_test >> 11u) & 64u) != 0u;
    let color = select(texel.rgb / max(texel.a, 0.000001), texel.rgb, straight);
    return compose_ordered(in, color, texel.a, raw_alpha);
}
fn ordered_surface_color(in: VertexOut, raw_alpha: bool) -> vec4f {
    let binary = ((in.alpha_test >> 11u) & 32u) != 0u;
    let texel = sampled_image(in, binary);
    let coverage = texel.a;
    let color = select(texel.rgb / max(texel.a, 0.000001), texel.rgb, binary);
    return compose_ordered(in, color, coverage, raw_alpha);
}
@fragment fn fs_ordered_image(in: VertexOut) -> @location(0) vec4f {
    return ordered_image_color(in, false);
}
@fragment fn fs_ordered_surface(in: VertexOut) -> @location(0) vec4f {
    return ordered_surface_color(in, false);
}
@fragment fn fs_ordered_image_alpha128(in: VertexOut) -> @location(0) vec4f {
    return ordered_image_color(in, true);
}
@fragment fn fs_ordered_surface_alpha128(in: VertexOut) -> @location(0) vec4f {
    return ordered_surface_color(in, true);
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
constexpr unsigned fraction_shift = 20; // low 11 bits: alpha test; next 9 bits: RGB weight
constexpr unsigned fraction_scale = 1u << (32 - fraction_shift);
constexpr WGPUStringView name(std::string_view value) { return {value.data(), value.size()}; }
constexpr WGPUBlendComponent blend(WGPUBlendFactor src, WGPUBlendFactor dst) {
    return {WGPUBlendOperation_Add, src, dst};
}

constexpr unsigned triangles[]{0,1,2,1,3,2};

bool valid_tint_depth(const PlaneTransform &plane, std::array<float,4> tint) noexcept {
    return plane.depth>=0 && plane.depth<=1 && tint[3]<=1 &&
        std::ranges::all_of(tint,[](float v){ return v>=0 && v<=4; });
}

Vertex project(const PlaneTransform &plane, std::array<float,4> tint,
               float x, float y, float u, float v) noexcept {
    return {plane.x+x*plane.xx+y*plane.yx,plane.y+x*plane.xy+y*plane.yy,
        plane.depth,u,v,tint[0],tint[1],tint[2],tint[3]};
}

bool finite_atlas(const Vertex &v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && v.u>=0 && v.u<=1 && v.v>=0 && v.v<=1;
}

WGPURenderPipeline pipeline(WGPUDevice device, WGPUShaderModule module,
                            WGPUPipelineLayout layout, Paint paint, NearDepth near_depth, bool depth_write,
                            bool interpolate,DepthCompare comparison) {
    const bool solid = paint == Paint::solid;
    const bool coverage = paint==Paint::coverage_source_over_rgb || paint==Paint::nonzero_source_over_rgb;
    const bool ordered = ordered_composition(paint);
    const bool rgb_only = samples_straight(paint) || coverage ||
        paint==Paint::ordered_image_rgb || paint==Paint::ordered_surface_rgb;
    const bool subtractive = paint == Paint::subtractive_rgb;
    constexpr auto one = WGPUBlendFactor_One;
    constexpr auto inverse = WGPUBlendFactor_OneMinusSrcAlpha;
    const WGPUBlendState alpha{subtractive ? WGPUBlendComponent{WGPUBlendOperation_ReverseSubtract,one,one} :
        blend(one, (paint==Paint::additive || paint==Paint::surface_additive ||
                    paint==Paint::additive_replace_alpha || paint==Paint::surface_additive_replace_alpha || rgb_only) ? one : inverse),
        blend(one,(paint==Paint::source_over_replace_alpha || paint==Paint::additive_replace_alpha ||
                   paint==Paint::surface_source_over_replace_alpha || paint==Paint::surface_additive_replace_alpha) ?
                   WGPUBlendFactor_Zero : inverse)};
    auto color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = Painter::color_format;
    color.blend = solid || coverage || ordered ? nullptr : &alpha;
    if (rgb_only) color.writeMask = WGPUColorWriteMask_Red | WGPUColorWriteMask_Green | WGPUColorWriteMask_Blue;
    auto depth = WGPU_DEPTH_STENCIL_STATE_INIT;
    depth.format = Painter::depth_format;
    depth.depthCompare = comparison==DepthCompare::always ? WGPUCompareFunction_Always :
        comparison==DepthCompare::never ? WGPUCompareFunction_Never :
        comparison==DepthCompare::near ?
            (near_depth==NearDepth::large ? WGPUCompareFunction_Greater : WGPUCompareFunction_Less) :
            (near_depth==NearDepth::large ? WGPUCompareFunction_GreaterEqual : WGPUCompareFunction_LessEqual);
    depth.depthWriteEnabled = depth_write ? WGPUOptionalBool_True : WGPUOptionalBool_False;

    auto fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = name(paint==Paint::ordered_image_alpha128 ? "fs_ordered_image_alpha128" :
                              paint==Paint::ordered_surface_alpha128 ? "fs_ordered_surface_alpha128" :
                              paint==Paint::ordered_image || paint==Paint::ordered_image_rgb ? "fs_ordered_image" :
                              paint==Paint::ordered_surface || paint==Paint::ordered_surface_rgb ? "fs_ordered_surface" :
                              paint==Paint::surface_source_over || paint==Paint::surface_additive ||
                              paint==Paint::surface_source_over_replace_alpha || paint==Paint::surface_additive_replace_alpha ? "fs_surface" :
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

Painter::~Painter() { reset(); }

void Painter::reset() {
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

bool Painter::init(WGPUDevice device, NearDepth depth, Interpolation interpolation) {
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
        sampler.magFilter = sampler.minFilter = (i&1u) ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
        sampler.addressModeU = sampler.addressModeV = (i&2u) ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
        samplers_[i] = wgpuDeviceCreateSampler(device, &sampler);
        if (!samplers_[i]) { reset(); return false; }
    }
    auto layout_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    const WGPUBindGroupLayout groups[]{materials_,materials_};
    layout_desc.bindGroupLayoutCount = 1;
    layout_desc.bindGroupLayouts = groups;
    const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_desc);
    if (!layout) { reset(); return false; }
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
                                       paint, depth_, (write&1u)!=0, interpolate,static_cast<DepthCompare>(write>>1u));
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

WGPUBindGroup Painter::create_material(WGPUDevice device,WGPUTextureView texture,bool linear,bool repeat) const {
    if (!materials_ || !device || !texture) return nullptr;
    WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].textureView = texture;
    entries[1].binding = 1;
    entries[1].sampler = samplers_[unsigned(linear)+2u*unsigned(repeat)];
    auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = materials_;
    desc.entryCount = 2;
    desc.entries = entries;
    return wgpuDeviceCreateBindGroup(device, &desc);
}

ImageMaterial::~ImageMaterial() {
    if (group_) wgpuBindGroupRelease(group_);
    if (texture_) wgpuTextureRelease(texture_);
}

bool ImageMaterial::upload(const Painter &painter, WGPUDevice device, WGPUQueue queue,
                           std::uint32_t width, std::uint32_t height,
                           std::span<const std::byte> rgba, bool linear,Encoding encoding,bool repeat) {
    if (texture_ || !device || !queue || !width || !height ||
        (encoding!=Encoding::premultiply && encoding!=Encoding::preserve_straight && encoding!=Encoding::preserve_coverage)) return false;
    auto limits=WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(device,&limits)!=WGPUStatus_Success ||
        width>limits.maxTextureDimension2D || height>limits.maxTextureDimension2D ||
        width>UINT32_MAX/4 || rgba.size()!=std::uint64_t(width)*4*height) return false;

    std::vector<std::byte> prepared;
    for (std::size_t i=0;encoding==Encoding::premultiply && i<rgba.size();i+=4) {
        const unsigned alpha=std::to_integer<unsigned>(rgba[i+3]);
        if (alpha==255 || (rgba[i]|rgba[i+1]|rgba[i+2])==std::byte{}) continue;
        if (prepared.empty()) prepared.assign(rgba.begin(),rgba.end());
        for (unsigned channel=0;channel<3;++channel) {
            const unsigned v=std::to_integer<unsigned>(rgba[i+channel]);
            prepared[i+channel]=static_cast<std::byte>((v*alpha+127)/255);
        }
    }
    if (!prepared.empty()) rgba=prepared;

    auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size={width,height,1};
    desc.format=Painter::color_format;
    desc.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto texture=wgpuDeviceCreateTexture(device,&desc);
    if (!texture) return false;
    const auto view=wgpuTextureCreateView(texture,nullptr);
    const auto group=painter.create_material(device,view,linear,repeat);
    if (view) wgpuTextureViewRelease(view);
    if (!group) { wgpuTextureRelease(texture); return false; }

    auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture=texture;
    auto layout=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow=width*4;
    layout.rowsPerImage=height;
    wgpuQueueWriteTexture(queue,&dst,rgba.data(),rgba.size(),&layout,&desc.size);
    texture_=texture;
    group_=group;
    encoding_=encoding;
    return true;
}

bool Painter::encode(WGPUCommandEncoder encoder, const Pass &pass, WGPUBuffer vertices,
                     std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const {
    const ScenePass entry{pass,ordered_draws};
    return encode_ordered(encoder,vertices,vertex_count,std::span(&entry,1));
}

bool Painter::encode_ordered(WGPUCommandEncoder encoder, WGPUBuffer vertices,
                             std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    return encode_passes(encoder, {vertices}, vertex_count, passes);
}

bool Painter::encode_interpolated(WGPUCommandEncoder encoder, const Pass &pass, WGPUBuffer previous,
                                  WGPUBuffer current, std::uint32_t vertex_count, double fraction,
                                  std::span<const Draw> draws, std::span<const Clip> clips) const {
    if (!previous || !current || !(fraction > 0 && fraction < 1)) return false;
    // Twelve bits of unsigned Q0.12: ordinary roundoff <= 1/8192. Clamp
    // near the endpoints to strictly interior fractions; error < 1/4096.
    // Real endpoints always go through the unquantized single-stream path.
    const auto step = std::clamp(static_cast<unsigned>(fraction * fraction_scale + 0.5),
                                 1u, fraction_scale - 1);
    return encode_clipped(encoder,pass,{current,previous,step << fraction_shift},vertex_count,draws,clips);
}

bool Painter::encode_clipped(WGPUCommandEncoder encoder, const Pass &pass, Streams streams,
                             std::uint32_t vertex_count, std::span<const Draw> draws,
                             std::span<const Clip> clips) const {
    const ScenePass entry{pass,draws};
    if (clips.empty()) return encode_passes(encoder,streams,vertex_count,std::span(&entry,1));
    // Only trusted authored plans use this path: every rect has already been
    // resolved against the exact attachment extent, including the full rect.
    if (!encoder || !materials_ || clips.size()!=draws.size() ||
        !std::ranges::all_of(clips,[](const auto &rect) { return rect[2] && rect[3]; }) ||
        !valid_passes(streams,vertex_count,std::span(&entry,1))) return false;
    const auto render=begin_pass(encoder,pass);
    if (!render) return false;
    DrawState state;
    record_draws(render,streams,std::uint64_t{vertex_count}*sizeof(Vertex),draws,state,clips);
    wgpuRenderPassEncoderEnd(render);
    wgpuRenderPassEncoderRelease(render);
    return true;
}

bool Painter::encode_passes(WGPUCommandEncoder encoder, Streams streams,
                            std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    if (!encoder || !materials_ || !valid_passes(streams,vertex_count,passes)) return false;
    const auto size = std::uint64_t{vertex_count} * sizeof(Vertex);
    for (const auto &entry:passes) {
        const auto render=begin_pass(encoder,entry.target);
        if (!render) return false;
        DrawState state;
        record_draws(render,streams,size,entry.draws,state);
        wgpuRenderPassEncoderEnd(render);
        wgpuRenderPassEncoderRelease(render);
    }
    return true;
}

bool Painter::valid_passes(Streams streams, std::uint32_t vertex_count, std::span<const ScenePass> passes) const {
    if (passes.empty()) return false;
    const auto size = std::uint64_t{vertex_count} * sizeof(Vertex);
    const auto has_vertex_range = [size](WGPUBuffer buffer, std::uint64_t offset) {
        if (!buffer || offset%4) return false;
        const auto available = wgpuBufferGetSize(buffer);
        return offset<=available && size<=available-offset &&
            (wgpuBufferGetUsage(buffer)&WGPUBufferUsage_Vertex);
    };
    if (streams.previous && !has_vertex_range(streams.previous,0)) return false;
    bool has_draws=false;
    for (const auto &entry:passes) {
        const auto &target=entry.target;
        if (!target.color || !target.depth || !target.valid_scissor() ||
            (target.load!=WGPULoadOp_Clear && target.load!=WGPULoadOp_Load)) return false;
        has_draws |= !entry.draws.empty();
        for (const auto &draw:entry.draws) {
            if (!draw.material || !draw.count || draw.count%3 || draw.first>vertex_count ||
                draw.count>vertex_count-draw.first || static_cast<unsigned>(draw.paint)>=pipelines_.size() ||
                !draw.policy.valid() ||
                bool(draw.backdrop)!=reads_backdrop(draw.paint)) return false;
        }
    }
    return !has_draws || has_vertex_range(streams.vertices,streams.vertex_offset);
}

bool Painter::encode_recordings(WGPUCommandEncoder encoder, std::span<const RecordingView> ordered) const {
    if (!encoder || !materials_ || ordered.empty()) return false;
    for (const auto &r:ordered)
        if (!valid_passes(r.streams,r.vertex_count,r.passes)) return false;

    WGPURenderPassEncoder render{};
    DrawState state;
    const ScenePass *previous{};
    const auto close=[&] {
        if (!render) return;
        wgpuRenderPassEncoderEnd(render);
        wgpuRenderPassEncoderRelease(render);
        render=nullptr;
    };
    for (const auto &r:ordered) for (const auto &entry:r.passes) {
        const auto &target=entry.target;
        // Exact view identity fixes subresource, dimensions and usages. Do
        // not fold a clear, a produced-surface read or a scissor transition.
        const bool shares=previous && !previous->samples_surface && !entry.samples_surface &&
            previous->target.load==WGPULoadOp_Load && target.load==WGPULoadOp_Load &&
            previous->target.color==target.color && previous->target.depth==target.depth &&
            previous->target.scissor==target.scissor;
        if (!shares) {
            close();
            render=begin_pass(encoder,target);
            if (!render) return false;
            state={};
        }
        record_draws(render,r.streams,std::uint64_t{r.vertex_count}*sizeof(Vertex),entry.draws,state);
        previous=&entry;
    }
    close();
    return true;
}

WGPURenderPassEncoder Painter::begin_pass(WGPUCommandEncoder encoder, const Pass &pass) const {
    auto color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = pass.color;
    color.loadOp = pass.load;
    color.storeOp = WGPUStoreOp_Store;
    color.clearValue = pass.clear;
    auto depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view = pass.depth;
    depth.depthLoadOp = pass.load;
    depth.depthStoreOp = WGPUStoreOp_Store;
    depth.depthClearValue = depth_==NearDepth::large ? 0.f : 1.f;
    auto desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    desc.depthStencilAttachment = &depth;
    const auto render = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    const auto [x,y,w,h]=pass.scissor;
    if (render && w && h) wgpuRenderPassEncoderSetScissorRect(render,x,y,w,h);
    return render;
}

void Painter::record_draws(WGPURenderPassEncoder render, Streams streams, std::uint64_t size,
                           std::span<const Draw> ordered_draws, DrawState &state,
                           std::span<const Clip> clips) const {
    if (!ordered_draws.empty()) wgpuRenderPassEncoderSetVertexBuffer(render, 0, streams.vertices, streams.vertex_offset, size);
    if (streams.previous) wgpuRenderPassEncoderSetVertexBuffer(render, 1, streams.previous, 0, size);
    const auto &pipelines = streams.previous ? interpolated_ : pipelines_;
    Clip active{};
    for (std::size_t i=0;i<ordered_draws.size();++i) {
        const auto &draw=ordered_draws[i];
        if (!clips.empty() && clips[i]!=active) {
            active=clips[i];
            wgpuRenderPassEncoderSetScissorRect(render,active[0],active[1],active[2],active[3]);
        }
        const auto write = draw.policy.depth_write;
        const bool depth_write = write==DepthWrite::enabled || (write==DepthWrite::paint_default && draw.paint==Paint::solid);
        const auto p = pipelines[static_cast<unsigned>(draw.paint)][unsigned(depth_write)+2u*unsigned(draw.policy.depth_compare)];
        if (state.pipeline != p) wgpuRenderPassEncoderSetPipeline(render, state.pipeline = p);
        if (state.material != draw.material) wgpuRenderPassEncoderSetBindGroup(render, 0, state.material = draw.material, 0, nullptr);
        if (draw.backdrop && state.backdrop!=draw.backdrop)
            wgpuRenderPassEncoderSetBindGroup(render,1,state.backdrop=draw.backdrop,0,nullptr);
        // Each draw has one instance and no instance-rate buffers. Use its
        // firstInstance to carry the material policy and optional sample
        // fraction without uploads or device extensions.
        // Ordered compositors use the same nine material bits for their
        // explicit blend/encoding/test policy. Interpolation's upper bits
        // remain independent, and ordinary RGB weights retain their ABI.
        const auto policy = (ordered_composition(draw.paint) || surface_composition(draw.paint) ||
                             draw.paint==Paint::coverage_source_over_rgb || draw.paint==Paint::nonzero_source_over_rgb) ?
            std::uint32_t(draw.policy.composite_blend) |
            (std::uint32_t(draw.policy.destination_alpha)<<2u) |
            (std::uint32_t(draw.policy.encoding)<<4u) |
            (std::uint32_t(draw.policy.binary_coverage)<<5u) |
            (std::uint32_t(draw.policy.straight_coverage)<<6u) |
            (std::uint32_t(draw.policy.linear)<<7u) |
            (std::uint32_t(draw.policy.repeat)<<8u) : draw.policy.rgb_weight;
        const auto alpha_test = (policy<<11u) |
            (std::uint32_t(draw.policy.alpha.compare)<<8u) | draw.policy.alpha.reference;
        wgpuRenderPassEncoderDraw(render, draw.count, 1, draw.first, alpha_test | streams.fraction_bits);
    }
}

bool project_wave(std::span<const effect_wave::Strip> source, const PlaneTransform &plane,
                  std::array<float,4> tint, std::span<Vertex> output) noexcept {
    if (source.empty() || source.size() > 4096 || output.size() != source.size()*6 ||
        !valid_tint_depth(plane,tint)) return false;
    const auto corners = [&](const effect_wave::Strip &r) {
        return std::array{project(plane,tint,r.x0,r.y0,r.u0,r.v0),project(plane,tint,r.x1,r.y0,r.u1,r.v0),
                          project(plane,tint,r.x0,r.y1,r.u0,r.v1),project(plane,tint,r.x1,r.y1,r.u1,r.v1)};
    };
    for (const auto &band:source) {
        if (!(band.x0 < band.x1 && band.y0 < band.y1) ||
            !std::ranges::all_of(corners(band),finite_atlas)) return false;
    }
    std::size_t offset=0;
    for (const auto &band:source) {
        const auto v=corners(band);
        for (unsigned vertex:triangles) output[offset++]=v[vertex];
    }
    return true;
}

bool project_hse_quad(const hse_geometry::Quad &quad, const PlaneTransform &plane,
                      std::array<float,4> tint, std::span<Vertex,6> output) noexcept {
    if (!valid_tint_depth(plane,tint)) return false;
    constexpr auto units=16.f;
    constexpr auto u_scale=1.f/(units*hse_source::IndexedImage::width);
    constexpr auto v_scale=1.f/(units*hse_source::IndexedImage::height);
    auto corners=std::array<Vertex,4>{};
    for (unsigned i=0;i<corners.size();++i) {
        const auto &v=quad.vertices[i];
        corners[i]=project(plane,tint,v.x16/units,v.y16/units,v.u16*u_scale,v.v16*v_scale);
        if (!finite_atlas(corners[i])) return false;
    }
    for (unsigned i=0;i<output.size();++i) output[i]=corners[triangles[i]];
    return true;
}

} // namespace at1::wgpu_scene
