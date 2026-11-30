#pragma once

#include "rgb24_title_layer.hpp"
#include <at1/hal.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

namespace at1::wgpu_scene {


// Half-open physical projection of the complete 640x448 pair: either the
// full target or the centered 3/4-width PC aperture. Edges are in eighths.
struct RGB24SceneProjection {
    std::uint32_t width{}, height{}, left8{}, top8{}, right8{}, bottom8{};
};

// A unit-rate source rectangle on the exact scene lattice, not interpolated
// between rounded physical edges. The owner attests the uncropped viewport.
struct RGB24SceneBand {
    std::uint32_t width{}, height{}, logical_width{}, logical_height{}, left{}, top{};
    std::uint32_t viewport_x{}, viewport_width{}; // zero width selects the full target
    bool owning_cell{};
};

class RGB24Compositor {
    static constexpr char shader_[] = R"WGSL(
@group(0) @binding(0) var<storage,read> source: array<u32>;
@group(0) @binding(1) var<storage,read_write> output_words: array<u32>;
@group(0) @binding(2) var<storage,read> address: array<u32>;
@group(0) @binding(3) var<storage,read> job: array<u32>;
fn rgb(w: u32) -> vec3<i32> {
    return vec3<i32>(i32(w & 255u), i32(w >> 8u & 255u), i32(w >> 16u & 255u));
}
fn test_alpha(comparison: u32, a: u32, reference: u32) -> bool {
    switch comparison {
        case 0u: { return false; }
        case 1u: { return true; }
        case 2u: { return a < reference; }
        case 3u: { return a <= reference; }
        case 4u: { return a == reference; }
        case 5u: { return a >= reference; }
        case 6u: { return a > reference; }
        default: { return a != reference; }
    }
}
fn pick(k: u32, s: vec3<i32>, d: vec3<i32>) -> vec3<i32> {
    return select(select(vec3<i32>(0), d, k == 1u), s, k == 0u);
}
fn layer(pixel: u32, dst: u32, mat: u32) -> u32 {
    let tint = job[mat];
    let blend = job[mat + 1u];
    let test = job[mat + 2u];
    let mask = job[mat + 3u] | 0xff000000u;
    let flags = job[mat + 4u];
    if ((test & 0x4000u) != 0u) { return dst; } // DATE rejects CT24
    let ta = select(flags & 255u, 0u, (flags & 256u) != 0u && pixel == 0u);
    let a = min(255u, (ta * (tint >> 24u)) >> 7u);
    if ((test & 1u) != 0u && !test_alpha(test >> 1u & 7u, a, test >> 4u & 255u)) {
        let fail = test >> 12u & 3u;
        if (fail == 0u || fail == 2u) { return dst; }
    }
    var s = min(vec3<i32>(255), (rgb(pixel) * rgb(tint)) >> vec3<u32>(7u));
    if ((flags & 1024u) == 0u || (a & 128u) != 0u) {
        let d = rgb(dst);
        // The effective CT24 frame reader supplies a constant destination
        // alpha of 128, independent of the physically preserved high byte.
        let factor = blend >> 4u & 3u;
        let c = i32(select(select(blend >> 24u, 128u, factor == 1u), a, factor == 0u));
        s = ((pick(blend & 3u, s, d) - pick(blend >> 2u & 3u, s, d)) * c >> vec3<u32>(7u))
            + pick(blend >> 6u & 3u, s, d);
    }
    if ((flags & 512u) != 0u) { s = clamp(s, vec3<i32>(0), vec3<i32>(255)); }
    let p = vec3<u32>(s & vec3<i32>(255));
    return (dst & mask) | ((p.x | p.y << 8u | p.z << 16u) & ~mask);
}
@compute @workgroup_size(8, 8)
fn composite(@builtin(global_invocation_id) id: vec3<u32>) {
    let w = job[0];
    let h = job[1];
    if (id.x >= w || id.y >= job[3]) { return; }
    let n = w * (id.y + job[2]) + id.x;
    let at = address[n];
    let coats = job[4];
    var dst = output_words[at];
    if (coats == 4u) { // Certified neutral CT24 overwrite; preserve the physical high byte.
        output_words[at] = (dst & 0xff000000u) | source[n];
        return;
    }
    if ((coats & 1u) != 0u) { dst = layer(source[n], dst, 6u); }
    if ((coats & 2u) != 0u) { dst = layer(source[w * h + n], dst, 11u); }
    output_words[at] = dst;
}
@vertex
fn scene_vertex(@builtin(vertex_index) vertex: u32) -> @builtin(position) vec4<f32> {
    return vec4<f32>(f32(vertex & 1u) * 4.0 - 1.0, f32(vertex >> 1u) * 4.0 - 1.0, 0.0, 1.0);
}
@fragment
fn scene_fragment(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let dims = vec2<u32>(job[0], job[1]);
    let origin = vec2<u32>(job[16], job[17]);
    // The same rational centre everywhere on the scene lattice, even
    // when a band edge is not representable in eighths of a pixel.
    let physical = vec2<u32>(job[20], job[21]);
    let logical = vec2<u32>(job[18], job[19]);
    let chart = job[22];
    let at = vec2<u32>(pos.xy) - vec2<u32>(chart & 0x7fffffffu, 0u);
    let bias = select(physical, vec2<u32>(0u), (chart & 0x80000000u) != 0u);
    let uv = ((at * 2u + 1u) * logical + bias) / (2u * physical) - origin;
    let tap = min(uv, dims - 1u);
    let n = tap.y * dims.x + tap.x;
    // prepare_scene_band admits only a neutral, unconditional RGB overwrite.
    return vec4<f32>(vec3<f32>(rgb(source[n])) / 255.0, 0.0); // pipeline writes RGB only
}

struct PairVertex {
    @builtin(position) pos: vec4<f32>,
    @location(1) st: vec3<f32>,
    @location(3) @interpolate(flat) strip: u32,
}
@vertex
fn pair_vertex(@builtin(vertex_index) vertex: u32, @builtin(instance_index) strip: u32) -> PairVertex {
    // Preserve the original triangles and local FST endpoints, including
    // the interpolation origin on each 32-row strip. One big quad (or a
    // global integer texel calculation) changes seam and exact-tie taps.
    let right = vertex == 1u || vertex == 3u || vertex == 4u;
    let bottom = vertex == 2u || vertex == 4u || vertex == 5u;
    let x = f32(select(job[16], job[17], right));
    let y = f32((strip / 2u + u32(bottom)) * 32u);
    let p = vec2<f32>(x, y) / vec2<f32>(f32(job[0]), f32(job[1]));
    return PairVertex(vec4<f32>(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0),
                      vec3<f32>(f32(select(8u, job[0] * 16u + 8u, right)),
                                select(8.0, 520.0, bottom), 1.0), strip);
}
@fragment
fn pair_fragment(in: PairVertex) -> @location(0) vec4<f32> {
    let w = job[0];
    let coat = in.strip & 1u;
    let tint = job[6u + coat * 5u];
    // Match the PC painter's clamped unit-rate CT24 point sampler. The last
    // half-texel belongs to this strip, not the next strip in the linear image.
    let uv = clamp(in.st.xy / 16.0, vec2<f32>(0.5), vec2<f32>(f32(w) - 0.5, 31.5));
    let tap = vec2<u32>(floor(uv));
    let addr = (coat * job[1] + in.strip / 2u * 32u + tap.y) * w + tap.x;
    var levels = vec3<f32>(min(vec3<i32>(255), (rgb(source[addr]) * rgb(tint)) >> vec3<u32>(7u)));
    let a = f32(min(tint >> 24u, 128u)); // CT24 TEXA=128, MODULATE/RGBA
    // PC source-over (hwdraw.wgsl BMODE=1), NOT the packed GS equation:
    // compensate the RGBA8 blender's rounding before fixed-function blend.
    let fq = floor(a * 255.0 / 128.0 + 0.5) / 255.0;
    if (fq > 0.0) {
        levels = clamp(floor(levels - 0.496 / fq + 0.5), vec3<f32>(0.0), vec3<f32>(255.0));
    }
    return vec4<f32>(levels / 255.0, a / 128.0);
}

struct WholeVertex {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}
@vertex
fn whole_vertex(@builtin(vertex_index) vertex: u32) -> WholeVertex {
    let right = vertex == 1u || vertex == 3u || vertex == 4u;
    let bottom = vertex == 2u || vertex == 4u || vertex == 5u;
    let p = vec2<f32>(f32(u32(right)), f32(u32(bottom)));
    return WholeVertex(vec4<f32>(2.0 * p.x - 1.0, 1.0 - 2.0 * p.y, 0.0, 1.0),
                       p * vec2<f32>(f32(job[0]), f32(job[1])) + vec2<f32>(0.5));
}
fn whole_tap(plane: u32, xy: vec2<i32>) -> vec3<i32> {
    let size = vec2<u32>(job[0], job[1]);
    let at = vec2<u32>(clamp(xy, vec2<i32>(0), vec2<i32>(size) - 1));
    return rgb(source[(plane * size.y + at.y) * size.x + at.x]);
}
@fragment
fn whole_fragment(in: WholeVertex) -> @location(0) vec4<f32> {
    let old = whole_tap(0u, vec2<i32>(floor(in.uv)));
    let tint = job[11];
    let current = min((whole_tap(1u, vec2<i32>(floor(in.uv))) * rgb(tint)) >> vec3<u32>(7u), vec3<i32>(255));
    // CT24 BMODE4: apply the authored 1/128 modulation to the live layer,
    // not to the output of an earlier tick. The first coat is an overwrite.
    let output_rgb = old + (((current - old) * i32(tint >> 24u)) >> vec3<u32>(7u));
    return vec4<f32>(vec3<f32>(output_rgb) / 255.0, 0.0);
})WGSL";
public:
    class Source {
        friend class RGB24Compositor;
        Source() = default;
        std::weak_ptr<const bool> epoch_;
        At1HalBuffer images_{};
        std::uint32_t width_{}, height_{}, planes_{};
    public:
        Source(const Source &) = delete;
        Source &operator=(const Source &) = delete;
        ~Source() { if (images_) at1HalBufferRelease(images_); }
    };
    // Author-owned two-image backdrop. Owners must capture these immutable
    // planes at the existing draw's position, never from scene scanout.
    // Same Source means both ordered planes are the same allocations;
    // same continuity includes the exact author, UV phase and projection.
    struct WholeFade {
        std::shared_ptr<const Source> images;
        std::array<RGB24Coat,2> coats;
        std::uint64_t tick{}, continuity{}, layout{};
        std::uint32_t width{}, height{};
        bool linear{};
    };
    class Recording {
        friend class RGB24Compositor;
        Recording() = default;
        std::weak_ptr<const bool> epoch_;
        At1HalBuffer parameters_{};
        At1HalBindGroup bindings_{};
        std::uint32_t width_{}, rows_{};
        bool recorded_{};
    public:
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
        ~Recording() {
            if (bindings_) at1HalBindGroupRelease(bindings_);
            if (parameters_) at1HalBufferRelease(parameters_);
        }
    };
    class SceneRecording {
        friend class RGB24Compositor;
        SceneRecording() = default;
        std::weak_ptr<const bool> epoch_;
        At1HalBuffer parameters_{};
        At1HalBindGroup bindings_{};
        At1HalTextureView target_{};
        At1HalRenderPipeline pipeline_{};
        std::array<std::uint32_t,4> scissor_{};
        unsigned vertices_{}, instances_{};
        mutable bool recorded_{};
    public:
        SceneRecording(const SceneRecording &) = delete;
        SceneRecording &operator=(const SceneRecording &) = delete;
        ~SceneRecording() {
            if (pipeline_) at1HalRenderPipelineRelease(pipeline_);
            if (target_) at1HalTextureViewRelease(target_);
            if (bindings_) at1HalBindGroupRelease(bindings_);
            if (parameters_) at1HalBufferRelease(parameters_);
        }
    };
    // The render owner admits just one work item for both destinations.
    // It retains the exact pipelines and views until ordered recording.
    class BandPublication {
        friend class RGB24Compositor;
        BandPublication() = default;
        std::unique_ptr<Recording> packed_;
        std::unique_ptr<SceneRecording> scene_;
        At1HalBuffer packed_target_{}; // retained by packed_'s bind group
        At1HalComputePipeline packed_pipeline_{};
    public:
        BandPublication(const BandPublication &) = delete;
        BandPublication &operator=(const BandPublication &) = delete;
        ~BandPublication() {
            if (packed_pipeline_) at1HalComputePipelineRelease(packed_pipeline_);
        }
    };
    RGB24Compositor() = default;
    RGB24Compositor(const RGB24Compositor &) = delete;
    RGB24Compositor &operator=(const RGB24Compositor &) = delete;
    ~RGB24Compositor() { reset(); }
    bool band_pipelines_ready(At1HalDevice device) const noexcept {
        return device && device_==device && pipeline_ && scene_pipeline_ && epoch_;
    }
    bool pair_pipelines_ready(At1HalDevice device) const noexcept {
        return device && device_==device && pipeline_ && pair_pipeline_ && epoch_;
    }
    void reset() noexcept {
        epoch_.reset();
        whole_images_.reset();
        whole_pixels_={};
        if (scene_pipeline_) at1HalRenderPipelineRelease(scene_pipeline_);
        scene_pipeline_ = nullptr;
        if (pair_pipeline_) at1HalRenderPipelineRelease(pair_pipeline_);
        pair_pipeline_ = nullptr;
        if (whole_pipeline_) at1HalRenderPipelineRelease(whole_pipeline_);
        whole_pipeline_ = nullptr;
        if (pipeline_) at1HalComputePipelineRelease(pipeline_);
        pipeline_ = nullptr;
        device_ = nullptr;
    }
    bool init(At1HalDevice device) {
        if (pipeline_ && device_ == device) return true;
        reset();
        if (!device) return false;
        auto md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {shader_, sizeof shader_ - 1};
        const auto module = at1HalCompileShader(device, &md);
        if (!module) return false;
        auto pd = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pd.compute.module = module;
        pd.compute.entryPoint = {"composite", 9};
        pipeline_ = at1HalDeviceCreateComputePipeline(device, &pd);
        at1HalShaderModuleRelease(module);
        if (!pipeline_) return false;
        device_ = device;
        epoch_ = std::make_shared<const bool>(true);
        return true;
    }
    // Snapshot each image once, shared by every ordered dispatch derived
    // from this source. Material and row range belong to the dispatch.
    std::unique_ptr<Source> prepare_source(std::array<std::span<const std::uint8_t>, 2> images,
        std::uint32_t w, std::uint32_t h) const try {
        return prepare_source_bands(images,w,h);
    } catch (const std::bad_alloc &) { return {}; }

    // Complete row bands, alternating old/current. Read directly from the
    // caller's sealed upload sources into the immutable GPU allocation.
    std::unique_ptr<Source> prepare_source_bands(std::span<const std::span<const std::uint8_t>> bands,
        std::uint32_t w,std::uint32_t h) const {
        return upload(bands,w,h,2);
    }
    std::unique_ptr<Source> prepare_band_source(std::span<const std::uint8_t> rgb,
        std::uint32_t w,std::uint32_t h) const {
        return upload(std::span(&rgb,1),w,h,1);
    }
    std::shared_ptr<const Source> whole_source(std::array<RGB24WholePixels,2> pixels) try {
        constexpr std::size_t count=640u*448u;
        if (!whole_pipeline_) return {};
        bool recent=bool(whole_images_);
        for (unsigned i=0;i<2;++i) {
            if (!pixels[i].data || pixels[i].size!=count) return {};
            const auto &next=pixels[i].data;
            const auto &cached=whole_pixels_[i].data;
            recent &= next==cached && !next.owner_before(cached) && !cached.owner_before(next);
        }
        if (recent) return whole_images_;
        auto source=std::shared_ptr<Source>(new Source);
        auto db=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        db.size=2*count*sizeof(std::uint32_t);
        db.usage=At1HalBufferUsage_Storage;
        db.mappedAtCreation=true;
        source->images_=at1HalDeviceCreateBuffer(device_,&db);
        if (!source->images_) return {};
        auto *dst=static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(source->images_,0,db.size));
        if (!dst) return {};
        for (unsigned i=0;i<2;++i) std::memcpy(dst+i*count,pixels[i].data.get(),count*sizeof(std::uint32_t));
        at1HalBufferUnmap(source->images_);
        source->width_=640; source->height_=448; source->planes_=2; source->epoch_=epoch_;
        whole_pixels_=std::move(pixels);
        whole_images_=std::move(source);
        return whole_images_;
    } catch (const std::bad_alloc &) { return {}; }
private:
    std::unique_ptr<Source> upload(std::span<const std::span<const std::uint8_t>> bands,
        std::uint32_t w,std::uint32_t h,unsigned planes) const try {
        if (!pipeline_ || !w || !h || w>2048 || h>2048 || bands.empty() || bands.size()%planes || h%(bands.size()/planes)) return {};
        const std::size_t pixels=std::size_t(w)*h, band_pixels=pixels/(bands.size()/planes);
        for (const auto band:bands) if (band.size()!=3*band_pixels) return {};
        std::unique_ptr<Source> source(new Source);
        auto bd=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.usage=At1HalBufferUsage_Storage;
        bd.size=planes*pixels*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        source->images_=at1HalDeviceCreateBuffer(device_, &bd);
        if (!source->images_) return {};
        auto *p=static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(source->images_,0,bd.size));
        if (!p) return {};
        for (std::size_t i=0; i<bands.size(); ++i) {
            auto *dst=p+(i%planes)*pixels+(i/planes)*band_pixels;
            for (std::size_t n=0; n<band_pixels; ++n) {
                const auto *rgb=bands[i].data()+3*n;
                dst[n]=rgb[0]|(unsigned(rgb[1])<<8)|(unsigned(rgb[2])<<16);
            }
        }
        at1HalBufferUnmap(source->images_);
        source->width_=w; source->height_=h; source->planes_=planes; source->epoch_=epoch_;
        return source;
    } catch (const std::bad_alloc &) { return {}; }

public:
    // layout must be an immutable, injective u32 destination-word map of
    // width*height in-bounds elements, certified by the attachment owner.
    std::unique_ptr<Recording> prepare(const Source &source, std::array<RGB24Coat, 2> material,
        At1HalBuffer target, At1HalBuffer layout, unsigned first, unsigned rows, unsigned layers = 3) const try {
        const auto w=source.width_, h=source.height_;
        if (!pipeline_ || source.epoch_.lock()!=epoch_ || !target || !layout || target==layout ||
            !rows || first>=h || rows>h-first || !layers || layers>3 || ((layers&2u) && source.planes_<2) ||
            !material[0].supported() || !material[1].supported()) return {};
        const std::size_t pixels=std::size_t(w)*h;
        if (at1HalBufferGetSize(layout)<pixels*sizeof(std::uint32_t)) return {};
        std::unique_ptr<Recording> r(new Recording);
        auto bd=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.usage=At1HalBufferUsage_Storage;
        bd.size=16*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        r->parameters_=at1HalDeviceCreateBuffer(device_,&bd);
        if (!r->parameters_) return {};
        auto *p=static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(r->parameters_,0,bd.size));
        if (!p) return {};
        p[0]=w; p[1]=h; p[2]=first; p[3]=rows; p[4]=layers==1 && opaque_old(material[0]) ? 4u : layers; p[5]=0;
        for (unsigned i=0; i<2; ++i) {
            const auto &m=material[i];
            auto *row=p+6+i*5;
            row[0]=m.rgba; row[1]=m.alpha; row[2]=m.test; row[3]=m.mask;
            row[4]=m.texture_alpha|(unsigned(m.alpha_nonzero)<<8)|(unsigned(m.color_clamp)<<9)|(unsigned(m.per_pixel_blend)<<10);
        }
        at1HalBufferUnmap(r->parameters_);
        At1HalBindGroupEntry e[4]{};
        for (auto &entry:e) entry=AT1_HAL_BIND_GROUP_ENTRY_INIT;
        // The bind group keeps the immutable images alive for recorded work.
        const auto layout_bytes=pixels*sizeof(std::uint32_t);
        e[0].buffer=source.images_; e[0].size=source.planes_*layout_bytes;
        e[1].binding=1; e[1].buffer=target; e[1].size=AT1_HAL_WHOLE_SIZE;
        e[2].binding=2; e[2].buffer=layout; e[2].size=layout_bytes;
        e[3].binding=3; e[3].buffer=r->parameters_; e[3].size=bd.size;
        auto d=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout=at1HalComputePipelineGetBindGroupLayout(pipeline_,0);
        if (!d.layout) return {};
        d.entryCount=4; d.entries=e;
        r->bindings_=at1HalDeviceCreateBindGroup(device_,&d);
        at1HalBindGroupLayoutRelease(d.layout);
        if (!r->bindings_) return {};
        r->width_=w; r->rows_=rows; r->epoch_=epoch_;
        return r;
    } catch (const std::bad_alloc &) { return {}; }

    // A compositor job is an ordered dispatch, not a submit. A mixed
    // encoder can place it between existing compute consumers and continue
    // their pass, rebinding the next consumer's pipeline and bind groups.
    bool record_in_pass(At1HalComputePass pass, Recording &r) const {
        if (!pass || !ready(r)) return false;
        encode_packed(pass,pipeline_,r);
        return true;
    }
    bool record(At1HalEncoder encoder, Recording &r) const {
        if (!encoder || !ready(r)) return false;
        auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        if (!pass) return false;
        const bool recorded=record_in_pass(pass,r);
        at1HalComputePassEnd(pass);
        at1HalComputePassRelease(pass);
        return recorded;
    }

    // Optional renderer startup, separate from packed-only compositor users.
    // The owner may prewarm this pipeline before a latency-sensitive frame.
    bool init_scene_pipeline() {
        return init_color_pipeline(scene_pipeline_, "scene_vertex", "scene_fragment", false);
    }
    bool init_whole_fade_pipeline() {
        return init_color_pipeline(whole_pipeline_, "whole_vertex", "whole_fragment", false);
    }
    bool init_scene_pair_pipeline() {
        return init_color_pipeline(pair_pipeline_, "pair_vertex", "pair_fragment", true);
    }

private:
    bool init_color_pipeline(At1HalRenderPipeline &pipeline, const char *vs, const char *fs, bool blend) {
        if (pipeline) return true;
        if (!device_) return false;
        auto sd=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        sd.code = {shader_, sizeof shader_-1};
        const auto module=at1HalCompileShader(device_,&sd);
        if (!module) return false;
        auto color=AT1_HAL_COLOR_TARGET_STATE_INIT;
        color.format=At1HalTextureFormat_RGBA8Unorm;
        color.writeMask=At1HalColorWriteMask_Red|At1HalColorWriteMask_Green|At1HalColorWriteMask_Blue;
        auto source_over=AT1_HAL_BLEND_STATE_INIT;
        source_over.color.operation=At1HalBlendOperation_Add;
        source_over.color.srcFactor=At1HalBlendFactor_SrcAlpha;
        source_over.color.dstFactor=At1HalBlendFactor_OneMinusSrcAlpha;
        source_over.alpha.operation=At1HalBlendOperation_Add;
        source_over.alpha.srcFactor=At1HalBlendFactor_One;
        source_over.alpha.dstFactor=At1HalBlendFactor_Zero;
        if (blend) color.blend=&source_over;
        auto frag=AT1_HAL_FRAGMENT_STATE_INIT;
        frag.module=module; frag.entryPoint={fs,AT1_HAL_STRLEN};
        frag.targetCount=1; frag.targets=&color;
        auto pd=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pd.vertex.module=module; pd.vertex.entryPoint={vs,AT1_HAL_STRLEN};
        pd.fragment=&frag;
        pipeline=at1HalDeviceCreateRenderPipeline(device_,&pd);
        at1HalShaderModuleRelease(module);
        return bool(pipeline);
    }

public:
    // Record the very same native prefix at an original tick. The owner has
    // already attested the complete, consecutive RGB-only title transaction.
    std::unique_ptr<SceneRecording> prepare_whole_endpoint(const WholeFade &entry, At1HalTextureView target) const try {
        if (!whole_pipeline_ || !target || entry.linear || !entry.images || !entry.tick || !entry.continuity || !entry.layout ||
            !entry.width || !entry.height || entry.width>16384 || entry.height>16384) return {};
        const auto &source=*entry.images;
        const auto alpha=entry.coats[1].rgba>>24u;
        if (source.epoch_.lock()!=epoch_ || source.planes_!=2 || source.width_!=640 || source.height_!=448 ||
            !opaque_old(entry.coats[0]) || !pc_source_over(entry.coats[0]) || !pc_source_over(entry.coats[1]) || alpha>=128) return {};
        return prepare_scene_work(source,entry.coats,target,{0,0,entry.width,entry.height},
                                  {},whole_pipeline_,6,1);
    } catch (const std::bad_alloc &) { return {}; }

    // Assign this prefix only to a separately initialized attachment. This
    // draw does not attest completeness, initialize depth or touch alpha.
    // Texture identity, state and placement must match at both endpoints;
    // only current-coat alpha may change, in the original 1/128 domain.
    std::unique_ptr<SceneRecording> prepare_whole_fade(const WholeFade &a, const WholeFade &b,
            double fraction, At1HalTextureView target) const try {
        if (!whole_pipeline_ || !target || !(fraction>0.0 && fraction<1.0) ||
            !a.images || a.images!=b.images || a.images.owner_before(b.images) || b.images.owner_before(a.images) ||
            !a.continuity || a.continuity!=b.continuity || !a.layout || a.layout!=b.layout ||
            !a.tick || b.tick<=a.tick || b.tick-a.tick!=1 || a.linear!=b.linear ||
            !a.width || !a.height || a.width>16384 || a.height>16384 || a.width!=b.width || a.height!=b.height) return {};
        const unsigned begin=a.coats[1].rgba>>24u, end=b.coats[1].rgba>>24u;
        auto same=b.coats[1];
        same.rgba=(same.rgba&0xffffffu) | (begin<<24u);
        if (a.coats[0]!=b.coats[0] || same!=a.coats[1] || begin>=128 || end>=128 || end!=begin+4) return {};
        auto midpoint=a;
        const auto alpha=static_cast<std::uint32_t>(std::lround(begin+(end-begin)*fraction));
        midpoint.coats[1].rgba=(midpoint.coats[1].rgba&0xffffffu) | (alpha<<24u);
        return prepare_whole_endpoint(midpoint,target);
    } catch (const std::bad_alloc &) { return {}; }

    // Publish the authenticated 14-band pair to the owner's matching RGBA8
    // attachment. The caller must attest the original half-texel point UVs,
    // source-over CT24 MODULATE/RGBA setup, masked depth, and no intermediate
    // PC observer. This does not commit or move any packed VRAM writes.
    std::unique_ptr<SceneRecording> prepare_scene(const Source &source, std::array<RGB24Coat,2> material,
        At1HalTextureView target, RGB24SceneProjection p, unsigned strips=14) const try {
        constexpr unsigned width=640, height=448;
        if (!strips || strips>14 || !pair_pipeline_ || source.epoch_.lock()!=epoch_ || !target || source.planes_!=2 || source.width_!=width || source.height_!=height ||
            !p.width || !p.height || p.width>16384 || p.height>16384 || p.top8 || p.bottom8!=8*p.height ||
            !opaque_old(material[0]) || !pc_source_over(material[0]) || !pc_source_over(material[1])) return {};
        const bool wide=p.left8==p.width && p.right8==7*p.width;
        if (!wide && (p.left8 || p.right8!=8*p.width)) return {};
        // Both layers keep the original one-strip geometry, in alternating
        // primitive order, but share one draw, bind group and render pass.
        return prepare_scene_work(source, material, target, {0,0,p.width,p.height},
            {wide ? width/8 : 0u, wide ? 7*width/8 : width}, pair_pipeline_, 6, 2*strips);
    } catch (const std::bad_alloc &) { return {}; }

    // Only an unconditional, depth-free RGB overwrite can publish this band
    // without reading destination color. The target owner still has to
    // verify attachment generation, aliasing and original command order.
    std::unique_ptr<SceneRecording> prepare_scene_band(const Source &source, RGB24Coat material,
        At1HalTextureView target, RGB24SceneBand p) const try {
        if (!scene_pipeline_ || source.epoch_.lock()!=epoch_ || !target || !p.width || !p.height ||
            p.width>16384 || p.height>16384 || !p.logical_width || !p.logical_height ||
            p.logical_width>2048 || p.logical_height>2048 || p.left>=p.logical_width || p.top>=p.logical_height ||
            source.width_>p.logical_width-p.left || source.height_>p.logical_height-p.top || !opaque_old(material)) return {};
        const auto viewport = p.viewport_width ? p.viewport_width : p.width;
        if (p.viewport_x >= p.width || viewport > p.width - p.viewport_x) return {};
        const auto edge=[](std::uint32_t logical, std::uint32_t physical, std::uint32_t extent) {
            return (2u * logical * physical + extent - 1u) / (2u * extent);
        };
        const auto x=p.viewport_x+edge(p.left,viewport,p.logical_width), y=edge(p.top,p.height,p.logical_height);
        const auto right=p.viewport_x+edge(p.left+source.width_,viewport,p.logical_width), bottom=edge(p.top+source.height_,p.height,p.logical_height);
        return prepare_scene_work(source, {material,{}}, target, {x,y,right-x,bottom-y},
            {p.left,p.top,p.logical_width,p.logical_height,viewport,p.height,p.viewport_x | (std::uint32_t(p.owning_cell)<<31)}, scene_pipeline_, 3, 1);
    } catch (const std::bad_alloc &) { return {}; }

    std::unique_ptr<BandPublication> prepare_band_publication(const Source &source, RGB24Coat material,
        At1HalBuffer packed, At1HalBuffer layout, At1HalTextureView color, RGB24SceneBand projection) const try {
        auto raw=prepare(source,{material,{}},packed,layout,0,source.height_,1);
        if (!raw) return {};
        auto scene=prepare_scene_band(source,material,color,projection);
        if (!scene) return {};
        std::unique_ptr<BandPublication> work(new BandPublication);
        work->packed_=std::move(raw);
        work->scene_=std::move(scene);
        work->packed_target_=packed;
        at1HalComputePipelineAddRef(pipeline_);
        work->packed_pipeline_=pipeline_;
        return work;
    } catch (const std::bad_alloc &) { return {}; }

    bool band_ready(const BandPublication &work,At1HalBuffer packed,At1HalTextureView color) const noexcept {
        return work.packed_target_==packed && ready(*work.packed_) && scene_ready(*work.scene_,color);
    }

    static bool record_committed_band(At1HalEncoder encoder,const BandPublication &work) noexcept {
        if (!encoder || work.packed_->recorded_ || work.scene_->recorded_) return false;
        // The scene tape has ended its open pass. Both writes must happen
        // before any later scene or GS operation at this same command index.
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        if (!pass) return false;
        encode_packed(pass,work.packed_pipeline_,*work.packed_);
        at1HalComputePassEnd(pass);
        at1HalComputePassRelease(pass);
        return record_committed_scene(encoder,*work.scene_);
    }

private:
    static bool opaque_old(const RGB24Coat &m) noexcept {
        return m.supported() && m.rgba==0x80808080u && (m.alpha&255u)==0x44u && !(m.test&0x4001u) &&
            !(m.mask&0xffffffu) && m.texture_alpha==128u && !m.alpha_nonzero;
    }
    static bool pc_source_over(const RGB24Coat &m) noexcept {
        return m.supported() && (m.alpha&255u)==0x44u && !(m.test&0x4001u) && !(m.mask&0xffffffu) &&
            m.texture_alpha==128u && !m.alpha_nonzero && m.color_clamp && !m.per_pixel_blend;
    }
    std::unique_ptr<SceneRecording> prepare_scene_work(const Source &source, std::array<RGB24Coat,2> material,
        At1HalTextureView target, std::array<std::uint32_t,4> scissor, std::array<std::uint32_t,7> projection,
        At1HalRenderPipeline pipeline, unsigned vertices, unsigned instances) const {
        if (!scissor[2] || !scissor[3]) return {};
        std::unique_ptr<SceneRecording> r(new SceneRecording);
        auto bd=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.usage=At1HalBufferUsage_Storage;
        bd.size=23*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        r->parameters_=at1HalDeviceCreateBuffer(device_,&bd);
        if (!r->parameters_) return {};
        auto *words=static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(r->parameters_,0,bd.size));
        if (!words) return {};
        words[0]=source.width_; words[1]=source.height_;
        for (unsigned i=0; i<2; ++i) {
            const auto &m=material[i];
            auto *row=words+6+i*5;
            row[0]=m.rgba; row[1]=m.alpha; row[2]=m.test; row[3]=m.mask;
            row[4]=m.texture_alpha|(unsigned(m.alpha_nonzero)<<8)|(unsigned(m.color_clamp)<<9)|(unsigned(m.per_pixel_blend)<<10);
        }
        for (unsigned i=0; i<projection.size(); ++i) words[16+i]=projection[i];
        at1HalBufferUnmap(r->parameters_);
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].buffer=source.images_; entries[0].size=AT1_HAL_WHOLE_SIZE;
        entries[1].binding=3; entries[1].buffer=r->parameters_; entries[1].size=bd.size;
        auto bind=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        bind.layout=at1HalRenderPipelineGetBindGroupLayout(pipeline,0);
        if (!bind.layout) return {};
        bind.entryCount=2; bind.entries=entries;
        r->bindings_=at1HalDeviceCreateBindGroup(device_,&bind);
        at1HalBindGroupLayoutRelease(bind.layout);
        if (!r->bindings_) return {};
        at1HalTextureViewAddRef(target);
        r->target_=target;
        at1HalRenderPipelineAddRef(pipeline);
        r->pipeline_=pipeline;
        r->vertices_=vertices; r->instances_=instances;
        r->scissor_=scissor; r->epoch_=epoch_;
        return r;
    }

public:
    // The attachment is already initialized at this command frontier. No
    // depth attachment, snapshot, copy or queue submit is needed here.
    bool scene_ready(const SceneRecording &r, At1HalTextureView target) const noexcept {
        return epoch_ && r.epoch_.lock()==epoch_ && r.target_==target && !r.recorded_;
    }
    bool record_scene(At1HalEncoder encoder, SceneRecording &r) const {
        return scene_ready(r,r.target_) && record_committed_scene(encoder,r);
    }
    // Only for the owner of a previously admitted ordered recording. Its
    // binding, pipeline and attachment outlive a painter reset.
    static bool record_committed_scene(At1HalEncoder encoder, const SceneRecording &r) noexcept {
        if (!encoder || r.recorded_) return false;
        return encode_scene(encoder,r);
    }
private:
    static void encode_packed(At1HalComputePass pass,At1HalComputePipeline pipeline,Recording &r) noexcept {
        at1HalComputePassSetPipeline(pass,pipeline);
        at1HalComputePassSetBindGroup(pass,0,r.bindings_,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(r.width_+7)/8,(r.rows_+7)/8,1);
        r.recorded_=true;
    }
    static bool encode_scene(At1HalEncoder encoder,const SceneRecording &r) noexcept {
        auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=r.target_; color.loadOp=At1HalLoadOp_Load; color.storeOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=1; desc.colorAttachments=&color;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
        if (!pass) return false;
        at1HalRenderPassSetPipeline(pass,r.pipeline_);
        at1HalRenderPassSetBindGroup(pass,0,r.bindings_,0,nullptr);
        const auto s=r.scissor_;
        at1HalRenderPassSetScissorRect(pass,s[0],s[1],s[2],s[3]);
        at1HalRenderPassDraw(pass,r.vertices_,r.instances_,0,0);
        at1HalRenderPassEnd(pass);
        at1HalRenderPassRelease(pass);
        r.recorded_=true;
        return true;
    }
    bool ready(const Recording &r) const noexcept {
        return pipeline_ && r.epoch_.lock()==epoch_ && !r.recorded_;
    }
    At1HalDevice device_{};
    At1HalComputePipeline pipeline_{};
    At1HalRenderPipeline scene_pipeline_{};
    At1HalRenderPipeline whole_pipeline_{};
    At1HalRenderPipeline pair_pipeline_{};
    std::shared_ptr<const bool> epoch_;
    std::array<RGB24WholePixels,2> whole_pixels_;
    std::shared_ptr<const Source> whole_images_;
};

} // namespace at1::wgpu_scene
