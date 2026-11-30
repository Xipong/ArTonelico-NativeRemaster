// hwprobe: stand-alone measurements for the hardware drawing plan (rows 1 to 3 below).
// It does not use the runtime. It opens a direct HAL device by itself and prints one "[probe]" line per measured answer.
//
//   ps2hwprobe [--backend vulkan|dx12] [--rows 1,2,3] [--reps N] [--shapes N] [--side PIXELS] [--order up|random]
//
// Row 1: dual-source blending, primitive index, stencil formats, a vertex shader that reads a storage buffer: is it there and is the result right.
// Row 2: what ending a render pass and copying a box of the target costs (the cost of "draws that read what they write").
// Row 3: depth written from the fragment shader against the card's own depth test, for a draw shaped like the trial's.
// All timings are wall clock around submit and queue-done (the Intel driver has no timestamps); best and median of N repetitions, run in turn.
#include <at1/hal.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

At1HalStringView sv(const char *s) { return At1HalStringView{s, AT1_HAL_STRLEN}; }

At1HalContext g_instance;
At1HalAdapter g_adapter;
At1HalDevice g_device;
At1HalQueue g_queue;
int g_errors = 0;
std::string g_last_error;
bool g_has_dual, g_has_prim, g_has_d32s8, g_has_ts;

void pump() { at1HalDevicePoll(g_device, true, nullptr); }
void wait_until(const bool &flag) {
    while (!flag) pump();
}
void on_error(At1HalDevice const *, At1HalErrorType, At1HalStringView message, void *) {
    if (g_errors++ == 0) g_last_error.assign(message.data, message.length == AT1_HAL_STRLEN ? std::strlen(message.data) : message.length);  // keep the first (the shader's own)
}
void wait_gpu() {
    bool done = false;
    At1HalQueueWorkDoneCallbackInfo cb = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.callback = [](At1HalQueueWorkDoneStatus, At1HalStringView, void *flag) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    at1HalQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}
void submit(At1HalEncoder enc) {
    At1HalCommandBuffer cmd = at1HalEncoderFinish(enc, nullptr);
    at1HalSubmit(g_queue, 1, &cmd);
    at1HalCommandBufferRelease(cmd);
    at1HalEncoderRelease(enc);
}

At1HalBuffer make_buffer(std::uint64_t size, At1HalBufferUsage usage) {
    At1HalBufferDescriptor d = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return at1HalDeviceCreateBuffer(g_device, &d);
}
At1HalTexture make_texture(std::uint32_t w, std::uint32_t h, At1HalTextureFormat fmt, At1HalTextureUsage usage) {
    At1HalTextureDescriptor d = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    d.size = {w, h, 1};
    d.format = fmt;
    d.usage = usage;
    return at1HalDeviceCreateTexture(g_device, &d);
}
At1HalShaderModule make_module(const std::string &code) {
    At1HalShaderModuleDescriptor md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = At1HalStringView{code.data(), code.size()};
    return at1HalCompileShader(g_device, &md);
}

// copy a w x h texture to the processor, 4 bytes per pixel (RGBA8 or R32), rows packed
std::vector<std::uint8_t> read_texture(At1HalTexture tex, std::uint32_t w, std::uint32_t h) {
    const std::uint32_t row = (w * 4 + 255) / 256 * 256;
    At1HalBuffer buf = make_buffer(static_cast<std::uint64_t>(row) * h, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
    At1HalTexelCopyTextureInfo src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = tex;
    At1HalTexelCopyBufferInfo dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = buf;
    dst.layout.bytesPerRow = row;
    dst.layout.rowsPerImage = h;
    const At1HalExtent3D ext = {w, h, 1};
    at1HalEncoderCopyTextureToBuffer(enc, &src, &dst, &ext);
    submit(enc);
    bool done = false;
    At1HalBufferMapCallbackInfo cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.callback = [](At1HalMapAsyncStatus, At1HalStringView, void *flag) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    at1HalBufferMapAsync(buf, At1HalMapMode_Read, 0, static_cast<std::uint64_t>(row) * h, cb);
    wait_until(done);
    const auto *mapped = static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(buf, 0, static_cast<std::uint64_t>(row) * h));
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) std::memcpy(out.data() + static_cast<std::size_t>(y) * w * 4, mapped + static_cast<std::size_t>(y) * row, w * 4);
    at1HalBufferUnmap(buf);
    at1HalBufferRelease(buf);
    return out;
}

// One render pass on `target` (and optional depth view): clear (or load), set a pipeline, draw `vertices`, end.
struct Pass {
    At1HalTextureView color = nullptr, depth = nullptr;
    bool clear = true;
    At1HalColor clear_color = {0, 0, 0, 0};
    bool clear_depth = true;
    bool has_stencil = false;
};
At1HalRenderPass begin_pass(At1HalEncoder enc, const Pass &p) {
    At1HalRenderPassColorAttachment c = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    c.view = p.color;
    c.loadOp = p.clear ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
    c.storeOp = At1HalStoreOp_Store;
    c.clearValue = p.clear_color;
    At1HalRenderPassDepthStencilAttachment d = AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    At1HalRenderPassDescriptor rd = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount = p.color ? 1 : 0;
    rd.colorAttachments = &c;
    if (p.depth) {
        d.view = p.depth;
        d.depthLoadOp = p.clear_depth ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
        d.depthStoreOp = At1HalStoreOp_Store;
        d.depthClearValue = 0.0f;
        if (p.has_stencil) {
            d.stencilLoadOp = p.clear_depth ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
            d.stencilStoreOp = At1HalStoreOp_Store;
            d.stencilClearValue = 0;
        }
        rd.depthStencilAttachment = &d;
    }
    return at1HalEncoderBeginRenderPass(enc, &rd);
}

At1HalTextureView view_of(At1HalTexture t) { return at1HalTextureCreateView(t, nullptr); }

// ---------- opening ----------
bool open_device(const std::string &backend) {
    auto id = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
    id.backends = backend == "vulkan" ? At1HalInstanceBackend_Vulkan : backend == "dx12" ? At1HalInstanceBackend_DX12 : At1HalInstanceBackend_Primary;
    id.dx12ShaderCompiler = At1HalDx12Compiler_Fxc;
    g_instance = at1HalCreateContext(&id);
    At1HalAdapterOptions options = AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.powerPreference = At1HalPowerPreference_HighPerformance;
    g_adapter = at1HalSelectAdapter(g_instance, &options);
    if (!g_adapter) return false;
    At1HalAdapterInfo info = AT1_HAL_ADAPTER_INFO_INIT;
    at1HalAdapterGetInfo(g_adapter, &info);
    const char *api = info.backendType == At1HalBackendType_Vulkan ? "Vulkan" : info.backendType == At1HalBackendType_D3D12 ? "Direct3D 12" : info.backendType == At1HalBackendType_Metal ? "Metal" : "other";
    std::printf("[probe] machine: %.*s on %s (adapter type %d)\n", static_cast<int>(info.device.length), info.device.data, api, static_cast<int>(info.adapterType));
    at1HalAdapterInfoFreeMembers(info);
    g_has_dual = at1HalAdapterHasFeature(g_adapter, At1HalFeatureName_DualSourceBlending);
    g_has_prim = at1HalAdapterHasFeature(g_adapter, At1HalFeatureName_PrimitiveIndex);
    g_has_d32s8 = at1HalAdapterHasFeature(g_adapter, At1HalFeatureName_Depth32FloatStencil8);
    g_has_ts = at1HalAdapterHasFeature(g_adapter, At1HalFeatureName_TimestampQuery);
    At1HalLimits supported = AT1_HAL_LIMITS_INIT;
    at1HalAdapterGetLimits(g_adapter, &supported);
    std::printf("[probe] adapter offers: DualSourceBlending %s, PrimitiveIndex %s, Depth32FloatStencil8 %s, TimestampQuery %s; maxStorageBuffersPerShaderStage %u\n", g_has_dual ? "yes" : "NO",
                g_has_prim ? "yes" : "NO", g_has_d32s8 ? "yes" : "NO", g_has_ts ? "yes" : "NO", supported.maxStorageBuffersPerShaderStage);
    std::vector<At1HalFeatureName> wanted;
    if (g_has_dual) wanted.push_back(At1HalFeatureName_DualSourceBlending);
    if (g_has_prim) wanted.push_back(At1HalFeatureName_PrimitiveIndex);
    if (g_has_d32s8) wanted.push_back(At1HalFeatureName_Depth32FloatStencil8);
    At1HalLimits limits = AT1_HAL_LIMITS_INIT;
    limits.maxStorageBuffersPerShaderStage = supported.maxStorageBuffersPerShaderStage;
    At1HalDeviceDescriptor dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    dd.requiredFeatureCount = wanted.size();
    dd.requiredFeatures = wanted.data();
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    g_device = at1HalOpenDevice(g_adapter, &dd);
    if (!g_device) return false;
    g_queue = at1HalDeviceGetQueue(g_device);
    return true;
}

// ---------- row 1 ----------
struct Pipe {
    At1HalRenderPipeline pipe = nullptr;
    At1HalBindGroupLayout layout = nullptr;
};

// A pipeline with the given entry points, one colour target and an optional depth-stencil state; returns null when creation made an error.
At1HalRenderPipeline make_pipeline(const std::string &wgsl, At1HalTextureFormat color_format, const At1HalBlendState *blend, const At1HalDepthStencilState *ds, At1HalPipelineLayout layout, At1HalColorWriteMask mask = At1HalColorWriteMask_All,
                                 const At1HalVertexBufferLayout *vb = nullptr, const char *vs = "vs", const char *fs = "fs") {
    g_errors = 0;
    At1HalShaderModule module = make_module(wgsl);
    At1HalColorTargetState color = AT1_HAL_COLOR_TARGET_STATE_INIT;
    color.format = color_format;
    color.blend = blend;
    color.writeMask = mask;
    At1HalFragmentState fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = sv(fs);
    fragment.targetCount = color_format == At1HalTextureFormat_Undefined ? 0 : 1;
    fragment.targets = &color;
    At1HalRenderPipelineDescriptor rd = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = sv(vs);
    if (vb) rd.vertex.bufferCount = 1, rd.vertex.buffers = vb;
    rd.fragment = &fragment;
    rd.depthStencil = ds;
    At1HalRenderPipeline p = at1HalDeviceCreateRenderPipeline(g_device, &rd);
    at1HalShaderModuleRelease(module);
    at1HalDevicePoll(g_device, false, nullptr);
    if (g_errors) {
        if (p) at1HalRenderPipelineRelease(p);
        return nullptr;
    }
    return p;
}

At1HalPipelineLayout empty_layout() {
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    return at1HalDeviceCreatePipelineLayout(g_device, &pld);
}

const char *const kQuad = R"(
var<private> P: array<vec2f, 6> = array<vec2f, 6>(vec2f(-1, -1), vec2f(1, -1), vec2f(-1, 1), vec2f(-1, 1), vec2f(1, -1), vec2f(1, 1));
)";

void row1() {
    std::printf("[probe] ---- row 1: features and a one-draw test each ----\n");
    At1HalPipelineLayout layout = empty_layout();
    // 1a dual-source blending: output 0 = colour and the raw alpha, output 1 = blend factor in its alpha. Expected: rgb = src*f + dst*(1-f), alpha = raw.
    for (int variant = 0; variant < 2; ++variant) {
        const float factor = variant == 0 ? 0.25f : 1.5f;  // 1.5: a PS2 factor above 1.0 (the chip allows up to 255/128)
        if (!g_has_dual) {
            std::printf("[probe] dual-source blending (factor %.2f): feature not offered by this adapter\n", factor);
            continue;
        }
        char buf[1200];
        std::snprintf(buf, sizeof buf, R"(struct O { @location(0) @blend_src(0) c: vec4f, @location(0) @blend_src(1) f: vec4f };
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { return vec4f(P[i], 0, 1); }
@fragment fn fs() -> O { var o: O; o.c = vec4f(0.2, 0.4, 0.8, 0.5); o.f = vec4f(0, 0, 0, %f); return o; }
)", factor);
        At1HalBlendState blend = AT1_HAL_BLEND_STATE_INIT;
        blend.color = {At1HalBlendOperation_Add, At1HalBlendFactor_Src1Alpha, At1HalBlendFactor_OneMinusSrc1Alpha};
        blend.alpha = {At1HalBlendOperation_Add, At1HalBlendFactor_One, At1HalBlendFactor_Zero};
        At1HalRenderPipeline pipe = make_pipeline(std::string("enable dual_source_blending;\n") + kQuad + buf, At1HalTextureFormat_RGBA8Unorm, &blend, nullptr, layout);
        if (!pipe) {
            std::printf("[probe] dual-source blending (factor %.2f): pipeline refused: %s\n", factor, g_last_error.substr(0, 700).c_str());
            continue;
        }
        At1HalTexture t = make_texture(4, 4, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
        At1HalTextureView v = view_of(t);
        At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
        Pass p;
        p.color = v;
        p.clear_color = {0.8, 0.4, 0.2, 1.0};  // destination
        At1HalRenderPass rp = begin_pass(enc, p);
        at1HalRenderPassSetPipeline(rp, pipe);
        at1HalRenderPassDraw(rp, 6, 1, 0, 0);
        at1HalRenderPassEnd(rp);
        at1HalRenderPassRelease(rp);
        submit(enc);
        const auto px = read_texture(t, 4, 4);
        const float s[3] = {0.2f, 0.4f, 0.8f}, d[3] = {0.8f, 0.4f, 0.2f};
        const float f_used_clamped = std::min(factor, 1.0f);
        std::uint8_t expect_unclamped[3], expect_clamped[3];
        for (int i = 0; i < 3; ++i) {
            expect_unclamped[i] = static_cast<std::uint8_t>(std::lround(std::clamp(s[i] * factor + d[i] * (1 - factor), 0.0f, 1.0f) * 255.0f));
            expect_clamped[i] = static_cast<std::uint8_t>(std::lround(std::clamp(s[i] * f_used_clamped + d[i] * (1 - f_used_clamped), 0.0f, 1.0f) * 255.0f));
        }
        const bool match_u = std::abs(px[0] - expect_unclamped[0]) <= 1 && std::abs(px[1] - expect_unclamped[1]) <= 1 && std::abs(px[2] - expect_unclamped[2]) <= 1;
        const bool match_c = std::abs(px[0] - expect_clamped[0]) <= 1 && std::abs(px[1] - expect_clamped[1]) <= 1 && std::abs(px[2] - expect_clamped[2]) <= 1;
        std::printf("[probe] dual-source blending (factor %.2f, raw alpha 0.5 kept): got rgba %u %u %u %u; exact-formula rgb %u %u %u, factor-clamped-to-1 rgb %u %u %u; alpha %s => %s\n", factor, px[0], px[1], px[2], px[3],
                    expect_unclamped[0], expect_unclamped[1], expect_unclamped[2], expect_clamped[0], expect_clamped[1], expect_clamped[2], std::abs(px[3] - 128) <= 1 ? "raw (right)" : "NOT raw",
                    match_u ? "factor used as given (works above 1.0)" : match_c ? "FACTOR CLAMPED to 1.0" : "neither");
        at1HalTextureViewRelease(v);
        at1HalTextureRelease(t);
        at1HalRenderPipelineRelease(pipe);
    }
    // 1b primitive index: two triangles of a quad into an R32Uint target
    if (!g_has_prim) std::printf("[probe] primitive index: feature not offered by this adapter\n");
    else {
        const char *code = R"(@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { return vec4f(P[i], 0, 1); }
@fragment fn fs(@builtin(primitive_index) pi: u32) -> @location(0) u32 { return pi + 10u; }
)";
        At1HalRenderPipeline pipe = make_pipeline(std::string("enable primitive_index;\n") + kQuad + code, At1HalTextureFormat_R32Uint, nullptr, nullptr, layout);
        if (!pipe) std::printf("[probe] primitive index: pipeline refused: %s\n", g_last_error.substr(0, 700).c_str());
        else {
            At1HalTexture t = make_texture(8, 8, At1HalTextureFormat_R32Uint, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
            At1HalTextureView v = view_of(t);
            At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
            Pass p;
            p.color = v;
            At1HalRenderPass rp = begin_pass(enc, p);
            at1HalRenderPassSetPipeline(rp, pipe);
            at1HalRenderPassDraw(rp, 6, 1, 0, 0);
            at1HalRenderPassEnd(rp);
            at1HalRenderPassRelease(rp);
            submit(enc);
            const auto px = read_texture(t, 8, 8);
            int n10 = 0, n11 = 0, other = 0;
            for (int i = 0; i < 64; ++i) {
                std::uint32_t val;
                std::memcpy(&val, &px[static_cast<std::size_t>(i) * 4], 4);
                (val == 10 ? n10 : val == 11 ? n11 : other)++;
            }
            std::printf("[probe] primitive index: pixels of triangle 0: %d, triangle 1: %d, other: %d (of 64) => %s\n", n10, n11, other, n10 > 0 && n11 > 0 && other == 0 ? "works" : "WRONG");
            at1HalTextureViewRelease(v);
            at1HalTextureRelease(t);
            at1HalRenderPipelineRelease(pipe);
        }
    }
    // 1c stencil: mark the left half, then draw everywhere where the mark is set
    for (int variant = 0; variant < 2; ++variant) {
        const At1HalTextureFormat fmt = variant == 0 ? At1HalTextureFormat_Depth24PlusStencil8 : At1HalTextureFormat_Depth32FloatStencil8;
        const char *name = variant == 0 ? "Depth24PlusStencil8" : "Depth32FloatStencil8";
        if (variant == 1 && !g_has_d32s8) {
            std::printf("[probe] %s: feature not offered by this adapter\n", name);
            continue;
        }
        const char *code = R"(
struct U { half: f32 };
@vertex fn vs_left(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { var p = P[i]; p.x = (p.x - 1.0) * 0.5; return vec4f(p, 0.5, 1); }
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { return vec4f(P[i], 0.5, 1); }
@fragment fn fs() -> @location(0) vec4f { return vec4f(1, 0, 0, 1); }
)";
        At1HalDepthStencilState mark = AT1_HAL_DEPTH_STENCIL_STATE_INIT, use = AT1_HAL_DEPTH_STENCIL_STATE_INIT;
        mark.format = use.format = fmt;
        mark.depthWriteEnabled = use.depthWriteEnabled = At1HalOptionalBool_False;
        mark.depthCompare = use.depthCompare = At1HalCompareFunction_Always;
        mark.stencilFront.compare = mark.stencilBack.compare = At1HalCompareFunction_Always;
        mark.stencilFront.passOp = mark.stencilBack.passOp = At1HalStencilOperation_Replace;
        use.stencilFront.compare = use.stencilBack.compare = At1HalCompareFunction_Equal;
        use.stencilFront.passOp = use.stencilBack.passOp = At1HalStencilOperation_Keep;
        mark.stencilReadMask = mark.stencilWriteMask = use.stencilReadMask = use.stencilWriteMask = 0xFF;
        At1HalRenderPipeline pm = make_pipeline(std::string(kQuad) + code, At1HalTextureFormat_RGBA8Unorm, nullptr, &mark, layout, At1HalColorWriteMask_None, nullptr, "vs_left", "fs");
        At1HalRenderPipeline pu = pm ? make_pipeline(std::string(kQuad) + code, At1HalTextureFormat_RGBA8Unorm, nullptr, &use, layout) : nullptr;
        if (!pm || !pu) {
            std::printf("[probe] %s stencil test: pipeline refused: %s\n", name, g_last_error.substr(0, 700).c_str());
            continue;
        }
        At1HalTexture t = make_texture(8, 8, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
        At1HalTexture z = make_texture(8, 8, fmt, At1HalTextureUsage_RenderAttachment);
        At1HalTextureView tv = view_of(t), zv = view_of(z);
        At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
        Pass p;
        p.color = tv;
        p.depth = zv;
        p.has_stencil = true;
        At1HalRenderPass rp = begin_pass(enc, p);
        at1HalRenderPassSetPipeline(rp, pm);
        at1HalRenderPassSetStencilReference(rp, 1);
        at1HalRenderPassDraw(rp, 6, 1, 0, 0);
        at1HalRenderPassSetPipeline(rp, pu);
        at1HalRenderPassDraw(rp, 6, 1, 0, 0);
        at1HalRenderPassEnd(rp);
        at1HalRenderPassRelease(rp);
        submit(enc);
        const auto px = read_texture(t, 8, 8);
        int red = 0, clear = 0;
        bool left_ok = true;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const bool r = px[static_cast<std::size_t>(y * 8 + x) * 4] == 255;
                (r ? red : clear)++;
                if (r != (x < 4)) left_ok = false;
            }
        std::printf("[probe] %s stencil test (mark the left half, draw where marked): red pixels %d, untouched %d (of 64) => %s\n", name, red, clear, left_ok ? "works" : "WRONG");
        at1HalTextureViewRelease(tv), at1HalTextureViewRelease(zv), at1HalTextureRelease(t), at1HalTextureRelease(z);
        at1HalRenderPipelineRelease(pm), at1HalRenderPipelineRelease(pu);
    }
    // 1d a vertex shader that reads a storage buffer (sprites expanded on the card)
    {
        At1HalBindGroupLayoutEntry le = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le.binding = 0;
        le.visibility = At1HalShaderStage_Vertex;
        le.buffer.type = At1HalBufferBindingType_ReadOnlyStorage;
        At1HalBindGroupLayoutDescriptor ld = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount = 1;
        ld.entries = &le;
        At1HalBindGroupLayout bgl = at1HalDeviceCreateBindGroupLayout(g_device, &ld);
        At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &bgl;
        At1HalPipelineLayout pl = at1HalDeviceCreatePipelineLayout(g_device, &pld);
        const char *code = R"(
@group(0) @binding(0) var<storage, read> corners: array<vec4f>;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { return corners[i]; }
@fragment fn fs() -> @location(0) vec4f { return vec4f(0, 1, 0, 1); }
)";
        At1HalRenderPipeline pipe = make_pipeline(code, At1HalTextureFormat_RGBA8Unorm, nullptr, nullptr, pl);
        if (!pipe) std::printf("[probe] vertex shader reading a storage buffer: pipeline refused: %s\n", g_last_error.substr(0, 700).c_str());
        else {
            const float tri[12] = {-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1};
            At1HalBuffer sb = make_buffer(sizeof tri, At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst);
            at1HalQueueWriteBuffer(g_queue, sb, 0, tri, sizeof tri);
            At1HalBindGroupEntry be = AT1_HAL_BIND_GROUP_ENTRY_INIT;
            be.binding = 0;
            be.buffer = sb;
            be.size = sizeof tri;
            At1HalBindGroupDescriptor bd = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            bd.layout = bgl;
            bd.entryCount = 1;
            bd.entries = &be;
            At1HalBindGroup bg = at1HalDeviceCreateBindGroup(g_device, &bd);
            At1HalTexture t = make_texture(4, 4, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
            At1HalTextureView v = view_of(t);
            At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
            Pass p;
            p.color = v;
            At1HalRenderPass rp = begin_pass(enc, p);
            at1HalRenderPassSetPipeline(rp, pipe);
            at1HalRenderPassSetBindGroup(rp, 0, bg, 0, nullptr);
            at1HalRenderPassDraw(rp, 3, 1, 0, 0);
            at1HalRenderPassEnd(rp);
            at1HalRenderPassRelease(rp);
            submit(enc);
            const auto px = read_texture(t, 4, 4);
            std::printf("[probe] vertex shader reading a storage buffer: pixel (1,1) = %u %u %u %u => %s\n", px[20], px[21], px[22], px[23], px[21] == 255 ? "works" : "WRONG");
        }
    }
    at1HalPipelineLayoutRelease(layout);
}

// ---------- row 2 ----------
double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

void row2(int reps) {
    std::printf("[probe] ---- row 2: what ending a pass and copying a box costs (frame 640x448 RGBA8; wall clock of encode + submit + wait; best / median of %d) ----\n", reps);
    constexpr std::uint32_t W = 640, H = 448;
    const int ns[5] = {1, 8, 64, 512, 1000};
    const int boxes[3] = {16, 64, 256};
    At1HalBindGroupLayoutEntry le[2] = {AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = At1HalShaderStage_Fragment;
    le[0].texture.sampleType = At1HalTextureSampleType_Float;
    le[0].texture.viewDimension = At1HalTextureViewDimension_2D;
    le[1].binding = 1;
    le[1].visibility = At1HalShaderStage_Vertex;
    le[1].buffer.type = At1HalBufferBindingType_Uniform;
    le[1].buffer.hasDynamicOffset = true;
    le[1].buffer.minBindingSize = 16;
    At1HalBindGroupLayoutDescriptor ld = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    At1HalBindGroupLayout bgl = at1HalDeviceCreateBindGroupLayout(g_device, &ld);
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bgl;
    At1HalPipelineLayout pl = at1HalDeviceCreatePipelineLayout(g_device, &pld);
    const std::string code = std::string(kQuad) + R"(
@group(0) @binding(0) var src: texture_2d<f32>;
@group(0) @binding(1) var<uniform> box: vec4f;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let u = (P[i] + vec2f(1.0)) * 0.5;
    let px = box.xy + u * box.zw;
    return vec4f(px.x / 640.0 * 2.0 - 1.0, 1.0 - px.y / 448.0 * 2.0, 0.0, 1.0);
}
@fragment fn fs(@builtin(position) p: vec4f) -> @location(0) vec4f {
    let c = textureLoad(src, vec2i(p.xy), 0);
    return vec4f(c.rgb * 0.5 + vec3f(0.1), 1.0);
}
)";
    At1HalRenderPipeline pipe = make_pipeline(code, At1HalTextureFormat_RGBA8Unorm, nullptr, nullptr, pl);
    if (!pipe) {
        std::printf("[probe] row 2: pipeline refused: %s\n", g_last_error.c_str());
        return;
    }
    At1HalTexture target = make_texture(W, H, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc | At1HalTextureUsage_CopyDst | At1HalTextureUsage_TextureBinding);
    At1HalTexture copy = make_texture(W, H, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_CopyDst | At1HalTextureUsage_TextureBinding);
    At1HalTextureView tv = view_of(target), cv = view_of(copy);
    constexpr std::uint32_t kStride = 256;
    At1HalBuffer ub = make_buffer(static_cast<std::uint64_t>(kStride) * 1000, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
    At1HalBindGroupEntry be[2] = {AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT};
    be[0].binding = 0;
    be[0].textureView = cv;
    be[1].binding = 1;
    be[1].buffer = ub;
    be[1].size = 16;
    At1HalBindGroupDescriptor bd = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = bgl;
    bd.entryCount = 2;
    bd.entries = be;
    At1HalBindGroup bg = at1HalDeviceCreateBindGroup(g_device, &bd);
    std::printf("[probe] row2 columns: groups per frame, box, single pass (N draws, no copies) | N passes, no copies | N passes + N box copies | per group: pass break only, pass break + copy, in microseconds (CPU encode share of the last in brackets)\n");
    for (int box : boxes) {
        for (int n : ns) {
            std::vector<float> boxes_data(static_cast<std::size_t>(kStride) / 4 * n, 0.0f);
            for (int i = 0; i < n; ++i) {
                float *b = &boxes_data[static_cast<std::size_t>(i) * kStride / 4];
                b[0] = static_cast<float>((i * 37) % static_cast<int>(W - box)), b[1] = static_cast<float>((i * 53) % static_cast<int>(H - box)), b[2] = static_cast<float>(box), b[3] = static_cast<float>(box);
            }
            at1HalQueueWriteBuffer(g_queue, ub, 0, boxes_data.data(), boxes_data.size() * 4);
            std::vector<double> t_single, t_pass, t_copy, cpu_copy;
            for (int rep = 0; rep < reps + 2; ++rep) {
                for (int mode = 0; mode < 3; ++mode) {
                    const auto t0 = Clock::now();
                    At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
                    Pass p;
                    p.color = tv;
                    p.clear = false;
                    if (mode == 0) {
                        At1HalRenderPass rp = begin_pass(enc, p);
                        at1HalRenderPassSetPipeline(rp, pipe);
                        for (int i = 0; i < n; ++i) {
                            const std::uint32_t off = static_cast<std::uint32_t>(i) * kStride;
                            at1HalRenderPassSetBindGroup(rp, 0, bg, 1, &off);
                            at1HalRenderPassDraw(rp, 6, 1, 0, 0);
                        }
                        at1HalRenderPassEnd(rp);
                        at1HalRenderPassRelease(rp);
                    } else {
                        for (int i = 0; i < n; ++i) {
                            if (mode == 2) {
                                At1HalTexelCopyTextureInfo s = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT, d = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
                                s.texture = target;
                                d.texture = copy;
                                const float *b = &boxes_data[static_cast<std::size_t>(i) * kStride / 4];
                                s.origin = d.origin = {static_cast<std::uint32_t>(b[0]), static_cast<std::uint32_t>(b[1]), 0};
                                const At1HalExtent3D ext = {static_cast<std::uint32_t>(box), static_cast<std::uint32_t>(box), 1};
                                at1HalEncoderCopyTextureToTexture(enc, &s, &d, &ext);
                            }
                            At1HalRenderPass rp = begin_pass(enc, p);
                            at1HalRenderPassSetPipeline(rp, pipe);
                            const std::uint32_t off = static_cast<std::uint32_t>(i) * kStride;
                            at1HalRenderPassSetBindGroup(rp, 0, bg, 1, &off);
                            at1HalRenderPassDraw(rp, 6, 1, 0, 0);
                            at1HalRenderPassEnd(rp);
                            at1HalRenderPassRelease(rp);
                        }
                    }
                    submit(enc);
                    const double cpu = ms_since(t0);
                    wait_gpu();
                    const double total = ms_since(t0);
                    if (rep >= 2) (mode == 0 ? t_single : mode == 1 ? t_pass : t_copy).push_back(total), mode == 2 ? cpu_copy.push_back(cpu) : (void)0;
                }
            }
            const double bs = *std::min_element(t_single.begin(), t_single.end()), bp = *std::min_element(t_pass.begin(), t_pass.end()), bc = *std::min_element(t_copy.begin(), t_copy.end());
            const double ms_ = median(t_single), mp = median(t_pass), mc = median(t_copy);
            std::printf("[probe] row2 N %4d box %3d: single pass %7.3f / %7.3f ms | passes %7.3f / %7.3f ms | passes+copies %7.3f / %7.3f ms | per group: break %6.1f us, break+copy %6.1f us (cpu %5.1f)\n", n, box, bs, ms_, bp, mp, bc, mc,
                        (bp - bs) / n * 1000.0, (bc - bs) / n * 1000.0, median(cpu_copy) / n * 1000.0);
        }
    }
}

// ---------- row 3 ----------
void row3(int reps, int shapes, float side, bool ascending) {
    std::printf("[probe] ---- row 3: depth written from the fragment shader against the card's depth test (%d sprites of about %.0f px, z %s, frame 640x448, depth32float; best / median of %d) ----\n", shapes, side,
                ascending ? "ascending (every sprite passes the test)" : "random", reps);
    constexpr std::uint32_t W = 640, H = 448;
    struct V {
        float x, y, z, u, v;
    };
    std::vector<V> verts;
    verts.reserve(static_cast<std::size_t>(shapes) * 6);
    std::uint32_t rng = 12345;
    const auto rnd = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) / 16777216.0f;
    };
    double covered = 0;
    for (int i = 0; i < shapes; ++i) {
        const float w = side * (0.3f + 1.4f * rnd()), h = side * (0.3f + 1.4f * rnd());
        const float x = rnd() * (W - w), y = rnd() * (H - h);
        const float z = ascending ? (static_cast<float>(i) + 0.5f) / static_cast<float>(shapes) : rnd();
        const float u0 = rnd() * 0.5f, v0 = rnd() * 0.5f;
        covered += static_cast<double>(w) * h;
        const V q[4] = {{x, y, z, u0, v0}, {x + w, y, z, u0 + 0.5f, v0}, {x, y + h, z, u0, v0 + 0.5f}, {x + w, y + h, z, u0 + 0.5f, v0 + 0.5f}};
        const int idx[6] = {0, 1, 2, 2, 1, 3};
        for (int k : idx) verts.push_back(q[k]);
    }
    std::printf("[probe] row3 shape: %.2f Mpixels covered per frame (%.1f layers deep on average)\n", covered / 1e6, covered / (W * H));
    At1HalBuffer vbuf = make_buffer(verts.size() * sizeof(V), At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    at1HalQueueWriteBuffer(g_queue, vbuf, 0, verts.data(), verts.size() * sizeof(V));
    // a 256 x 256 texture whose alpha fails the test (below 0.1) in about 12 % of the texels
    std::vector<std::uint8_t> texels(256 * 256 * 4);
    for (int i = 0; i < 256 * 256; ++i) {
        texels[static_cast<std::size_t>(i) * 4 + 0] = static_cast<std::uint8_t>(rnd() * 255), texels[static_cast<std::size_t>(i) * 4 + 1] = static_cast<std::uint8_t>(rnd() * 255), texels[static_cast<std::size_t>(i) * 4 + 2] = 200;
        texels[static_cast<std::size_t>(i) * 4 + 3] = rnd() < 0.12f ? 0 : 255;
    }
    At1HalTexture tex = make_texture(256, 256, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst);
    At1HalTexelCopyTextureInfo dst = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = tex;
    At1HalTexelCopyBufferLayout layout = AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = 256 * 4;
    layout.rowsPerImage = 256;
    const At1HalExtent3D ext = {256, 256, 1};
    at1HalQueueWriteTexture(g_queue, &dst, texels.data(), texels.size(), &layout, &ext);
    At1HalTextureView texv = view_of(tex);
    At1HalBindGroupLayoutEntry le = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    le.binding = 0;
    le.visibility = At1HalShaderStage_Fragment;
    le.texture.sampleType = At1HalTextureSampleType_Float;
    le.texture.viewDimension = At1HalTextureViewDimension_2D;
    At1HalBindGroupLayoutDescriptor ld = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 1;
    ld.entries = &le;
    At1HalBindGroupLayout bgl = at1HalDeviceCreateBindGroupLayout(g_device, &ld);
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bgl;
    At1HalPipelineLayout pl = at1HalDeviceCreatePipelineLayout(g_device, &pld);
    At1HalBindGroupEntry be = AT1_HAL_BIND_GROUP_ENTRY_INIT;
    be.binding = 0;
    be.textureView = texv;
    At1HalBindGroupDescriptor bd = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = bgl;
    bd.entryCount = 1;
    bd.entries = &be;
    At1HalBindGroup bg = at1HalDeviceCreateBindGroup(g_device, &bd);
    At1HalVertexAttribute attrs[2] = {{nullptr, At1HalVertexFormat_Float32x3, 0, 0}, {nullptr, At1HalVertexFormat_Float32x2, 12, 1}};
    At1HalVertexBufferLayout vbl = AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.arrayStride = sizeof(V);
    vbl.attributeCount = 2;
    vbl.attributes = attrs;

    struct Variant {
        const char *name;
        bool discard, frag_depth, color, depth_write;
        At1HalRenderPipeline pipe = nullptr;
        std::vector<double> t;
    };
    // pass1 = the colour pass of the two-pass alpha test (depth test on, depth writes off, no discard); pass2 = the depth-only pass with the discard
    std::vector<Variant> variants = {
        {"A  card depth test + write, colour, no discard (a plain draw)", false, false, true, true},
        {"B  card depth test + write, colour, alpha test by discard", true, false, true, true},
        {"C  depth from the shader + colour, no discard", false, true, true, true},
        {"D  depth from the shader + colour, alpha test by discard", true, true, true, true},
        {"E  pass 1 of the two-pass alpha test: colour, depth test only, no discard", false, false, true, false},
        {"F  pass 2: depth only, card depth write, discard", true, false, false, true},
        {"G  pass 2: depth only, depth from the shader, discard", true, true, false, true},
    };
    for (Variant &v : variants) {
        std::string code = R"(
struct VO { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) z: f32 };
@group(0) @binding(0) var tex: texture_2d<f32>;
@vertex fn vs(@location(0) p: vec3f, @location(1) uv: vec2f) -> VO {
    var o: VO;
    o.pos = vec4f(p.x / 640.0 * 2.0 - 1.0, 1.0 - p.y / 448.0 * 2.0, FRAGDEPTH_POS, 1.0);
    o.uv = uv;
    o.z = p.z;
    return o;
}
struct FO { @location(0) c: vec4f DEPTH_FIELD };
@fragment fn fs(i: VO) -> FO {
    let t = textureLoad(tex, vec2i(i.uv * 255.0), 0);
    DISCARD
    var o: FO;
    o.c = vec4f(t.rgb, 1.0);
    DEPTH_ASSIGN
    return o;
}
)";
        const auto replace = [&](const std::string &key, const std::string &val) {
            for (std::size_t at; (at = code.find(key)) != std::string::npos;) code.replace(at, key.size(), val);
        };
        replace("FRAGDEPTH_POS", v.frag_depth ? "0.5" : "p.z");
        replace("DEPTH_FIELD", v.frag_depth ? ", @builtin(frag_depth) d: f32" : "");
        replace("DISCARD", v.discard ? "if (t.a < 0.1) { discard; }" : "");
        replace("DEPTH_ASSIGN", v.frag_depth ? "o.d = i.z;" : "");
        At1HalDepthStencilState ds = AT1_HAL_DEPTH_STENCIL_STATE_INIT;
        ds.format = At1HalTextureFormat_Depth32Float;
        ds.depthWriteEnabled = v.depth_write ? At1HalOptionalBool_True : At1HalOptionalBool_False;
        ds.depthCompare = At1HalCompareFunction_GreaterEqual;
        v.pipe = make_pipeline(code, At1HalTextureFormat_RGBA8Unorm, nullptr, &ds, pl, v.color ? At1HalColorWriteMask_All : At1HalColorWriteMask_None, &vbl);
        if (!v.pipe) std::printf("[probe] row3 variant %c: pipeline refused: %s\n", v.name[0], g_last_error.substr(0, 200).c_str());
    }
    At1HalTexture target = make_texture(W, H, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment);
    At1HalTexture depth = make_texture(W, H, At1HalTextureFormat_Depth32Float, At1HalTextureUsage_RenderAttachment);
    At1HalTextureView tv = view_of(target), zv = view_of(depth);
    double e_cpu = 0;
    for (int rep = 0; rep < reps + 2; ++rep) {
        for (Variant &v : variants) {
            if (!v.pipe) continue;
            const auto t0 = Clock::now();
            At1HalEncoder enc = at1HalBeginEncoding(g_device, nullptr);
            Pass p;
            p.color = tv;
            p.depth = zv;
            At1HalRenderPass rp = begin_pass(enc, p);
            at1HalRenderPassSetPipeline(rp, v.pipe);
            at1HalRenderPassSetBindGroup(rp, 0, bg, 0, nullptr);
            at1HalRenderPassSetVertexBuffer(rp, 0, vbuf, 0, verts.size() * sizeof(V));
            at1HalRenderPassDraw(rp, static_cast<std::uint32_t>(verts.size()), 1, 0, 0);
            at1HalRenderPassEnd(rp);
            at1HalRenderPassRelease(rp);
            submit(enc);
            wait_gpu();
            if (rep >= 2) v.t.push_back(ms_since(t0));
        }
    }
    (void)e_cpu;
    double base = 0;
    for (Variant &v : variants) {
        if (v.t.empty()) continue;
        const double b = *std::min_element(v.t.begin(), v.t.end()), m = median(v.t);
        if (v.name[0] == 'A') base = b;
        std::printf("[probe] row3 %-78s best %7.3f ms  median %7.3f ms  (%.2fx of A)\n", v.name, b, m, base > 0 ? b / base : 0.0);
    }
    const auto best = [&](char c) {
        for (Variant &v : variants)
            if (v.name[0] == c && !v.t.empty()) return *std::min_element(v.t.begin(), v.t.end());
        return 0.0;
    };
    std::printf("[probe] row3 two-pass alpha test, card depth: E + F = %.3f ms (B alone, one draw: %.3f); two-pass with shader depth in pass 2: E + G = %.3f ms; shader depth on the one-draw form: D / B = %.2fx\n", best('E') + best('F'), best('B'),
                best('E') + best('G'), best('B') > 0 ? best('D') / best('B') : 0.0);
}

}  // namespace

int main(int argc, char **argv) {
    std::string backend = "auto", rows = "1,2,3";
    int reps = 15, shapes = 50000;
    float side = 12.0f;
    bool ascending = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--backend") backend = next();
        else if (a == "--rows") rows = next();
        else if (a == "--reps") reps = std::atoi(next().c_str());
        else if (a == "--shapes") shapes = std::atoi(next().c_str());
        else if (a == "--side") side = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--order") ascending = next() != "random";
    }
    if (!open_device(backend)) {
        std::printf("[probe] no device\n");
        return 1;
    }
    if (rows.find('1') != std::string::npos) row1();
    if (rows.find('2') != std::string::npos) row2(reps);
    if (rows.find('3') != std::string::npos) row3(reps, shapes, side, ascending);
    return 0;
}
