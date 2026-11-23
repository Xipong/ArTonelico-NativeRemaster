#pragma once

#include <webgpu/webgpu.h>
#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace at1::wgpu_scene {

// Point, aligned RGB24 image layers; arithmetic matches the 7-bit fixed point
// legacy material. Coordinates of a partial dispatch are in the source grid.
// Destination layout is independent of source ownership and palette state.
struct RGB24Coat {
    std::uint32_t rgba{}, alpha{}, test{}, mask{};
    std::uint8_t texture_alpha{128};
    bool alpha_nonzero{}, color_clamp{true}, per_pixel_blend{};
    bool supported() const noexcept {
        // With the depth lane out of scope, ZTE=ALWAYS is admitted only by
        // the caller's masked-depth proof. Other depth tests stay original.
        return !(test & ~0x7ffffu) && (!(test & (1u<<16)) || (test >> 17) == 1u) &&
               !(alpha & ~0xff0000ffu);
    }
};

// Half-open physical projection of two coincident unit-rate images. Edges
// are in eighths of a target pixel, including any centered aspect inset.
struct RGB24SceneProjection {
    std::uint32_t width{}, height{}, left8{}, top8{}, right8{}, bottom8{};
};

// A unit-rate source rectangle on the exact scene lattice, not interpolated
// between rounded physical edges. The owner attests the uncropped viewport.
struct RGB24SceneBand {
    std::uint32_t width{}, height{}, logical_width{}, logical_height{}, left{}, top{};
    std::uint32_t viewport_x{}, viewport_width{}; // zero width selects the full target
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
    let p8 = vec2<u32>(pos.xy) * 8u + 4u;
    var uv: vec2<u32>;
    if (job[5] != 0u) {
        // The same rational centre everywhere on the scene lattice, even
        // when a band edge is not representable in eighths of a pixel.
        let physical = vec2<u32>(job[20], job[21]);
        let logical = vec2<u32>(job[18], job[19]);
        let at = vec2<u32>(pos.xy) - vec2<u32>(job[22], 0u);
        uv = ((at * 2u + 1u) * logical + physical) / (2u * physical) - origin;
    } else {
        let extent = vec2<u32>(job[18], job[19]);
        // Point UVs use the authored half-texel phase across the image.
        uv = ((p8 - origin) * dims + extent / 2u) / extent;
    }
    let tap = min(uv, dims - 1u);
    let n = tap.y * dims.x + tap.x;
    let old = layer(source[n], 0u, 6u); // CPU admits only a complete RGB overwrite
    var result = old;
    if ((job[4] & 2u) != 0u) { result = layer(source[dims.x * dims.y + n], old, 11u); }
    return vec4<f32>(vec3<f32>(rgb(result)) / 255.0, 0.0); // pipeline writes RGB only
})WGSL";
public:
    class Source {
        friend class RGB24Compositor;
        Source() = default;
        std::weak_ptr<const bool> epoch_;
        WGPUBuffer images_{};
        std::uint32_t width_{}, height_{};
    public:
        Source(const Source &) = delete;
        Source &operator=(const Source &) = delete;
        ~Source() { if (images_) wgpuBufferRelease(images_); }
    };
    class Recording {
        friend class RGB24Compositor;
        Recording() = default;
        std::weak_ptr<const bool> epoch_;
        WGPUBuffer parameters_{};
        WGPUBindGroup bindings_{};
        std::uint32_t width_{}, rows_{};
        bool recorded_{};
    public:
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
        ~Recording() {
            if (bindings_) wgpuBindGroupRelease(bindings_);
            if (parameters_) wgpuBufferRelease(parameters_);
        }
    };
    class SceneRecording {
        friend class RGB24Compositor;
        SceneRecording() = default;
        std::weak_ptr<const bool> epoch_;
        WGPUBuffer parameters_{};
        WGPUBindGroup bindings_{};
        WGPUTextureView target_{};
        std::array<std::uint32_t,4> scissor_{};
        bool recorded_{};
    public:
        SceneRecording(const SceneRecording &) = delete;
        SceneRecording &operator=(const SceneRecording &) = delete;
        ~SceneRecording() {
            if (target_) wgpuTextureViewRelease(target_);
            if (bindings_) wgpuBindGroupRelease(bindings_);
            if (parameters_) wgpuBufferRelease(parameters_);
        }
    };
    // The render owner admits just one work item for both destinations.
    // It retains the exact pipelines and views until ordered recording.
    class BandPublication {
        friend class RGB24Compositor;
        BandPublication() = default;
        std::unique_ptr<Recording> packed_;
        std::unique_ptr<SceneRecording> scene_;
        WGPUBuffer packed_target_{}; // retained by packed_'s bind group
        WGPUComputePipeline packed_pipeline_{};
        WGPURenderPipeline scene_pipeline_{};
    public:
        BandPublication(const BandPublication &) = delete;
        BandPublication &operator=(const BandPublication &) = delete;
        ~BandPublication() {
            if (scene_pipeline_) wgpuRenderPipelineRelease(scene_pipeline_);
            if (packed_pipeline_) wgpuComputePipelineRelease(packed_pipeline_);
        }
    };
    RGB24Compositor() = default;
    RGB24Compositor(const RGB24Compositor &) = delete;
    RGB24Compositor &operator=(const RGB24Compositor &) = delete;
    ~RGB24Compositor() { reset(); }
    bool band_pipelines_ready(WGPUDevice device) const noexcept {
        return device && device_==device && pipeline_ && scene_pipeline_ && epoch_;
    }
    void reset() noexcept {
        epoch_.reset();
        if (scene_pipeline_) wgpuRenderPipelineRelease(scene_pipeline_);
        scene_pipeline_ = nullptr;
        if (pipeline_) wgpuComputePipelineRelease(pipeline_);
        pipeline_ = nullptr;
        device_ = nullptr;
    }
    bool init(WGPUDevice device) {
        if (pipeline_ && device_ == device) return true;
        reset();
        if (!device) return false;
        auto text = WGPU_SHADER_SOURCE_WGSL_INIT;
        text.code = {shader_, sizeof shader_ - 1};
        auto md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &text.chain;
        const auto module = wgpuDeviceCreateShaderModule(device, &md);
        if (!module) return false;
        auto pd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pd.compute.module = module;
        pd.compute.entryPoint = {"composite", 9};
        pipeline_ = wgpuDeviceCreateComputePipeline(device, &pd);
        wgpuShaderModuleRelease(module);
        if (!pipeline_) return false;
        device_ = device;
        epoch_ = std::make_shared<const bool>(true);
        return true;
    }
    // Snapshot each image once, shared by every ordered dispatch derived
    // from this source. Material and row range belong to the dispatch.
    std::unique_ptr<Source> prepare_source(std::array<std::span<const std::uint8_t>, 2> images,
        std::uint32_t w, std::uint32_t h) const try {
        if (!pipeline_ || !w || !h || w>2048 || h>2048) return {};
        const std::size_t pixels=std::size_t(w)*h;
        if (images[0].size()!=3*pixels || images[1].size()!=3*pixels) return {};
        std::unique_ptr<Source> source(new Source);
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.usage=WGPUBufferUsage_Storage;
        bd.size=2*pixels*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        source->images_=wgpuDeviceCreateBuffer(device_, &bd);
        if (!source->images_) return {};
        auto *p=static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(source->images_,0,bd.size));
        if (!p) return {};
        for (unsigned i=0; i<2; ++i) {
            auto *dst=p+i*pixels;
            for (std::size_t n=0; n<pixels; ++n) {
                const auto *rgb=images[i].data()+3*n;
                dst[n]=rgb[0]|(unsigned(rgb[1])<<8)|(unsigned(rgb[2])<<16);
            }
        }
        wgpuBufferUnmap(source->images_);
        source->width_=w; source->height_=h; source->epoch_=epoch_;
        return source;
    } catch (const std::bad_alloc &) { return {}; }

    // layout must be an immutable, injective u32 destination-word map of
    // width*height in-bounds elements, certified by the attachment owner.
    std::unique_ptr<Recording> prepare(const Source &source, std::array<RGB24Coat, 2> material,
        WGPUBuffer target, WGPUBuffer layout, unsigned first, unsigned rows, unsigned layers = 3) const try {
        const auto w=source.width_, h=source.height_;
        if (!pipeline_ || source.epoch_.lock()!=epoch_ || !target || !layout || target==layout ||
            !rows || first>=h || rows>h-first || !layers || layers>3 ||
            !material[0].supported() || !material[1].supported()) return {};
        const std::size_t pixels=std::size_t(w)*h;
        if (wgpuBufferGetSize(layout)<pixels*sizeof(std::uint32_t)) return {};
        std::unique_ptr<Recording> r(new Recording);
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.usage=WGPUBufferUsage_Storage;
        bd.size=16*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        r->parameters_=wgpuDeviceCreateBuffer(device_,&bd);
        if (!r->parameters_) return {};
        auto *p=static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(r->parameters_,0,bd.size));
        if (!p) return {};
        p[0]=w; p[1]=h; p[2]=first; p[3]=rows; p[4]=layers; p[5]=0;
        for (unsigned i=0; i<2; ++i) {
            const auto &m=material[i];
            auto *row=p+6+i*5;
            row[0]=m.rgba; row[1]=m.alpha; row[2]=m.test; row[3]=m.mask;
            row[4]=m.texture_alpha|(unsigned(m.alpha_nonzero)<<8)|(unsigned(m.color_clamp)<<9)|(unsigned(m.per_pixel_blend)<<10);
        }
        wgpuBufferUnmap(r->parameters_);
        WGPUBindGroupEntry e[4]{};
        for (auto &entry:e) entry=WGPU_BIND_GROUP_ENTRY_INIT;
        // The bind group keeps the immutable images alive for recorded work.
        const auto layout_bytes=pixels*sizeof(std::uint32_t);
        e[0].buffer=source.images_; e[0].size=2*layout_bytes;
        e[1].binding=1; e[1].buffer=target; e[1].size=WGPU_WHOLE_SIZE;
        e[2].binding=2; e[2].buffer=layout; e[2].size=layout_bytes;
        e[3].binding=3; e[3].buffer=r->parameters_; e[3].size=bd.size;
        auto d=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout=wgpuComputePipelineGetBindGroupLayout(pipeline_,0);
        if (!d.layout) return {};
        d.entryCount=4; d.entries=e;
        r->bindings_=wgpuDeviceCreateBindGroup(device_,&d);
        wgpuBindGroupLayoutRelease(d.layout);
        if (!r->bindings_) return {};
        r->width_=w; r->rows_=rows; r->epoch_=epoch_;
        return r;
    } catch (const std::bad_alloc &) { return {}; }

    // A compositor job is an ordered dispatch, not a submit. A mixed
    // encoder can place it between existing compute consumers and continue
    // their pass, rebinding the next consumer's pipeline and bind groups.
    bool record_in_pass(WGPUComputePassEncoder pass, Recording &r) const {
        if (!pass || !ready(r)) return false;
        encode_packed(pass,pipeline_,r);
        return true;
    }
    bool record(WGPUCommandEncoder encoder, Recording &r) const {
        if (!encoder || !ready(r)) return false;
        auto pass=wgpuCommandEncoderBeginComputePass(encoder,nullptr);
        if (!pass) return false;
        const bool recorded=record_in_pass(pass,r);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        return recorded;
    }

    // Optional renderer startup, separate from packed-only compositor users.
    // The owner may prewarm this pipeline before a latency-sensitive frame.
    bool init_scene_pipeline() {
        if (scene_pipeline_) return true;
        if (!device_) return false;
        auto wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code={shader_, sizeof shader_-1};
        auto sd=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        sd.nextInChain=&wgsl.chain;
        const auto module=wgpuDeviceCreateShaderModule(device_,&sd);
        if (!module) return false;
        auto color=WGPU_COLOR_TARGET_STATE_INIT;
        color.format=WGPUTextureFormat_RGBA8Unorm;
        color.writeMask=WGPUColorWriteMask_Red|WGPUColorWriteMask_Green|WGPUColorWriteMask_Blue;
        auto frag=WGPU_FRAGMENT_STATE_INIT;
        frag.module=module; frag.entryPoint={"scene_fragment",14};
        frag.targetCount=1; frag.targets=&color;
        auto pd=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pd.vertex.module=module; pd.vertex.entryPoint={"scene_vertex",12};
        pd.fragment=&frag;
        scene_pipeline_=wgpuDeviceCreateRenderPipeline(device_,&pd);
        wgpuShaderModuleRelease(module);
        return bool(scene_pipeline_);
    }

    // A color-only publication to the owner's matching single-sample RGBA8
    // view. The caller still owns the proof that neither coat reads/writes
    // depth and that no observer sees an intermediate coat.
    // Reject a base that can preserve prior RGB; this route never samples it.
    std::unique_ptr<SceneRecording> prepare_scene(const Source &source, std::array<RGB24Coat,2> material,
        WGPUTextureView target, RGB24SceneProjection p) const try {
        if (!scene_pipeline_ || source.epoch_.lock()!=epoch_ || !target || !p.width || !p.height ||
            p.width>16384 || p.height>16384 || p.left8>=p.right8 || p.top8>=p.bottom8 ||
            p.right8>8*p.width || p.bottom8>8*p.height || !opaque_old(material[0]) || !material[1].supported()) return {};
        const auto edge=[](std::uint32_t e8) { return (e8+3u)/8u; };
        const auto x=edge(p.left8), y=edge(p.top8), right=edge(p.right8), bottom=edge(p.bottom8);
        return prepare_scene_work(source, material, target, {x,y,right-x,bottom-y},
            {p.left8,p.top8,p.right8-p.left8,p.bottom8-p.top8,0,0}, false);
    } catch (const std::bad_alloc &) { return {}; }

    // Only an unconditional, depth-free RGB overwrite can publish this band
    // without reading destination color. The target owner still has to
    // verify attachment generation, aliasing and original command order.
    std::unique_ptr<SceneRecording> prepare_scene_band(const Source &source, RGB24Coat material,
        WGPUTextureView target, RGB24SceneBand p) const try {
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
            {p.left,p.top,p.logical_width,p.logical_height,viewport,p.height,p.viewport_x}, true);
    } catch (const std::bad_alloc &) { return {}; }

    std::unique_ptr<BandPublication> prepare_band_publication(const Source &source, RGB24Coat material,
        WGPUBuffer packed, WGPUBuffer layout, WGPUTextureView color, RGB24SceneBand projection) const try {
        auto raw=prepare(source,{material,{}},packed,layout,0,source.height_,1);
        if (!raw) return {};
        auto scene=prepare_scene_band(source,material,color,projection);
        if (!scene) return {};
        std::unique_ptr<BandPublication> work(new BandPublication);
        work->packed_=std::move(raw);
        work->scene_=std::move(scene);
        work->packed_target_=packed;
        wgpuComputePipelineAddRef(pipeline_);
        work->packed_pipeline_=pipeline_;
        wgpuRenderPipelineAddRef(scene_pipeline_);
        work->scene_pipeline_=scene_pipeline_;
        return work;
    } catch (const std::bad_alloc &) { return {}; }

    bool band_ready(const BandPublication &work,WGPUBuffer packed,WGPUTextureView color) const noexcept {
        return work.packed_target_==packed && work.scene_->target_==color && ready(*work.packed_) &&
            scene_pipeline_ && work.scene_->epoch_.lock()==epoch_ && !work.scene_->recorded_;
    }

    static bool record_committed_band(WGPUCommandEncoder encoder,const BandPublication &work) noexcept {
        if (!encoder || work.packed_->recorded_ || work.scene_->recorded_) return false;
        // The scene tape has ended its open pass. Both writes must happen
        // before any later scene or GS operation at this same command index.
        const auto pass=wgpuCommandEncoderBeginComputePass(encoder,nullptr);
        if (!pass) return false;
        encode_packed(pass,work.packed_pipeline_,*work.packed_);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        return encode_scene(encoder,work.scene_pipeline_,*work.scene_);
    }

private:
    static bool opaque_old(const RGB24Coat &m) noexcept {
        return m.supported() && m.rgba==0x80808080u && (m.alpha&255u)==0x44u && !(m.test&0x4001u) &&
            !(m.mask&0xffffffu) && m.texture_alpha==128u && !m.alpha_nonzero;
    }
    std::unique_ptr<SceneRecording> prepare_scene_work(const Source &source, std::array<RGB24Coat,2> material,
        WGPUTextureView target, std::array<std::uint32_t,4> scissor, std::array<std::uint32_t,7> projection,
        bool exact_band) const {
        if (!scissor[2] || !scissor[3]) return {};
        std::unique_ptr<SceneRecording> r(new SceneRecording);
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.usage=WGPUBufferUsage_Storage;
        bd.size=23*sizeof(std::uint32_t);
        bd.mappedAtCreation=true;
        r->parameters_=wgpuDeviceCreateBuffer(device_,&bd);
        if (!r->parameters_) return {};
        auto *words=static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(r->parameters_,0,bd.size));
        if (!words) return {};
        words[0]=source.width_; words[1]=source.height_;
        words[4]=exact_band ? 1u : 3u;
        words[5]=exact_band;
        for (unsigned i=0; i<2; ++i) {
            const auto &m=material[i];
            auto *row=words+6+i*5;
            row[0]=m.rgba; row[1]=m.alpha; row[2]=m.test; row[3]=m.mask;
            row[4]=m.texture_alpha|(unsigned(m.alpha_nonzero)<<8)|(unsigned(m.color_clamp)<<9)|(unsigned(m.per_pixel_blend)<<10);
        }
        for (unsigned i=0; i<projection.size(); ++i) words[16+i]=projection[i];
        wgpuBufferUnmap(r->parameters_);
        WGPUBindGroupEntry entries[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].buffer=source.images_; entries[0].size=WGPU_WHOLE_SIZE;
        entries[1].binding=3; entries[1].buffer=r->parameters_; entries[1].size=bd.size;
        auto bind=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bind.layout=wgpuRenderPipelineGetBindGroupLayout(scene_pipeline_,0);
        if (!bind.layout) return {};
        bind.entryCount=2; bind.entries=entries;
        r->bindings_=wgpuDeviceCreateBindGroup(device_,&bind);
        wgpuBindGroupLayoutRelease(bind.layout);
        if (!r->bindings_) return {};
        wgpuTextureViewAddRef(target);
        r->target_=target;
        r->scissor_=scissor; r->epoch_=epoch_;
        return r;
    }

public:
    // The attachment is already initialized at this command frontier. No
    // depth attachment, snapshot, copy or queue submit is needed here.
    bool record_scene(WGPUCommandEncoder encoder, SceneRecording &r) const {
        if (!encoder || !scene_pipeline_ || r.epoch_.lock()!=epoch_ || r.recorded_) return false;
        return encode_scene(encoder,scene_pipeline_,r);
    }
private:
    static void encode_packed(WGPUComputePassEncoder pass,WGPUComputePipeline pipeline,Recording &r) noexcept {
        wgpuComputePassEncoderSetPipeline(pass,pipeline);
        wgpuComputePassEncoderSetBindGroup(pass,0,r.bindings_,0,nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass,(r.width_+7)/8,(r.rows_+7)/8,1);
        r.recorded_=true;
    }
    static bool encode_scene(WGPUCommandEncoder encoder,WGPURenderPipeline pipeline,SceneRecording &r) noexcept {
        auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=r.target_; color.loadOp=WGPULoadOp_Load; color.storeOp=WGPUStoreOp_Store;
        auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=1; desc.colorAttachments=&color;
        const auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);
        if (!pass) return false;
        wgpuRenderPassEncoderSetPipeline(pass,pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass,0,r.bindings_,0,nullptr);
        const auto s=r.scissor_;
        wgpuRenderPassEncoderSetScissorRect(pass,s[0],s[1],s[2],s[3]);
        wgpuRenderPassEncoderDraw(pass,3,1,0,0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        r.recorded_=true;
        return true;
    }
    bool ready(const Recording &r) const noexcept {
        return pipeline_ && r.epoch_.lock()==epoch_ && !r.recorded_;
    }
    WGPUDevice device_{};
    WGPUComputePipeline pipeline_{};
    WGPURenderPipeline scene_pipeline_{};
    std::shared_ptr<const bool> epoch_;
};

} // namespace at1::wgpu_scene
