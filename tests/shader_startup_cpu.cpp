// CPU-only: actual production GPU initialization with a fake WebGPU C API.
// Linker GC discards the game and draw paths. No GPU/SDK library.
#include "shader_startup_gpu.inc"
#include <condition_variable>
#include <stdexcept>

namespace fake {
std::atomic<int> checks{0};
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
WGPUInstance instance = reinterpret_cast<WGPUInstance>(1);
WGPUAdapter adapter = reinterpret_cast<WGPUAdapter>(2);
WGPUDevice device = reinterpret_cast<WGPUDevice>(3);
WGPUSurface surface = reinterpret_cast<WGPUSurface>(4);
WGPUTexture blit_dummy = reinterpret_cast<WGPUTexture>(30);
WGPUTextureView blit_dummy_view = reinterpret_cast<WGPUTextureView>(31);
ps2::gs::gpu::SurfaceTarget target{ps2::gs::gpu::SurfaceTarget::X11, reinterpret_cast<void *>(5), 6, nullptr, 1920, 1080};
std::uint32_t incompatible_mask = 0, empty_caps_mask = 0;
int surfaces_created = 0, surfaces_released = 0, caps_queried = 0, caps_freed = 0, devices_requested = 0;
bool expect_surface = false, live_surface = false, caps_validated = false;
std::vector<std::uint32_t> device_attempts;
std::vector<std::string> cleanup;
WGPUBackendType backend = WGPUBackendType_Vulkan;
std::uint32_t mask = 0, fail_mask = 0;
int fail_stage = 0, instances_released = 0, adapters_released = 0, devices_released = 0, infos_freed = 0;
bool software_vulkan = false, software_all = false, timestamp = true, dual = true;
std::string init_failure;
std::atomic<int> module_releases{0};
int buffers_created = 0;
std::mutex shader_mutex;
std::condition_variable shader_ready;
int shader_in_flight = 0, shader_peak = 0;
std::thread::id startup_thread;
std::array<int, ps2::gs::gpu::kPipelines> shader_calls{}, shader_releases{};
WGPUComputePipeline native_clut_handle=reinterpret_cast<WGPUComputePipeline>(127);
int native_clut_calls=0,native_clut_releases=0;
constexpr std::array<std::string_view, 6> source_entries{
    "upload", "copy_read", "copy_write", "load_clut", "display", "resolve",
};
int texture_configs = 0, locale_prepares = 0;
std::atomic<bool> compiling{false};
int authored_starts = 0, authored_resets = 0;
WGPUShaderModule rgb24_module = reinterpret_cast<WGPUShaderModule>(14);
WGPUComputePipeline rgb24_compute = reinterpret_cast<WGPUComputePipeline>(128);
WGPURenderPipeline rgb24_color = reinterpret_cast<WGPURenderPipeline>(129);
int rgb24_builds = 0, rgb24_module_releases = 0, rgb24_releases = 0;
std::vector<std::uint64_t> buffer_sizes;
std::uint32_t scene_grid = 0;
std::array<std::uint32_t, 2> scene_target{};
std::vector<WGPUErrorFilter> shader_scopes;
std::array<bool, 2> shader_errors{};
std::vector<std::uint32_t> attempts;
void limits(WGPULimits *v) {
    *v = WGPU_LIMITS_INIT;
    v->maxStorageBufferBindingSize = 512ull << 20;
    v->maxBufferSize = 1ull << 30;
    v->maxTextureDimension2D = 16384;
}
std::string_view text(WGPUStringView v) {
    return {v.data, v.length == WGPU_STRLEN ? std::strlen(v.data) : v.length};
}
void check_rgb24_scope(WGPUDevice d, WGPUShaderModule module) {
    check(d == device && module == rgb24_module && std::this_thread::get_id() == startup_thread &&
          ps2::gs::gpu::g_initializing && !ps2::gs::gpu::post::g_state && shader_in_flight == 0 &&
          shader_scopes == std::vector{WGPUErrorFilter_OutOfMemory, WGPUErrorFilter_Validation},
          "RGB24 pipeline was not built on the scoped startup owner");
}
void reset() {
    using namespace ps2::gs::gpu;
    g_instance = nullptr; g_adapter = nullptr; g_device = nullptr; g_surface = nullptr;
    g_surface_target = {};
    g_blit = nullptr; g_mode = Mode::off;
    g_blit_dummy = nullptr; g_blit_dummy_view = nullptr;
    incompatible_mask = empty_caps_mask = 0;
    surfaces_created = surfaces_released = caps_queried = caps_freed = devices_requested = 0;
    expect_surface = live_surface = caps_validated = false;
    device_attempts.clear(); cleanup.clear();
    g_dx12_compiler = nullptr;
    attempts.clear(); fail_mask = 0; fail_stage = 0;
    software_vulkan = software_all = false; timestamp = dual = true;
    init_failure.clear(); buffers_created = 0;
    shader_in_flight = shader_peak = 0;
    startup_thread = std::this_thread::get_id();
    shader_calls.fill(0); shader_releases.fill(0); shader_errors.fill(false);
    native_clut_calls=native_clut_releases=0;g_native_clut_pipeline=nullptr;
    texture_configs = locale_prepares = 0;
    compiling = false;
    setenv("PS2_AT1_TEXTURE_LOCALE_ROOT", "test-locale", 1);
    authored_starts = authored_resets = 0;
    rgb24_builds = rgb24_module_releases = rgb24_releases = 0;
    buffer_sizes.clear(); scene_grid = 0; scene_target = {};
    shader_scopes.clear();
    module_releases = 0;
    instances_released = adapters_released = devices_released = infos_freed = 0;
    unsetenv("PS2_GPU_BACKEND"); unsetenv("PS2_GPU_FALLBACK"); unsetenv("PS2_GPU_LOW_POWER");
    unsetenv("PS2_PRESENT_MODE"); unsetenv("PS2_FRAME_LATENCY");
    unsetenv("PS2_RENDER_PERCENT"); unsetenv("PS2_SCALE");
    unsetenv("AT1_FAKE_DXC");
}
}
namespace ps2 {
Options g_options;
void native_pointer_presented(std::uint64_t, bool) { fake::check(false, "startup retired an unowned picture"); }
void native_pointer_presented(std::uint64_t frame, bool success, bool) { native_pointer_presented(frame,success); }
void native_pointer_presented(std::uint64_t frame, bool success, bool viewport, const ::at1::dialogue_scene::Receipt &) {
    native_pointer_presented(frame,success,viewport);
}
}
const char kBlitShader[] = "fake blit WGSL";
const char kSourceMemoryShader[] = "fake source-memory WGSL";
const char kWindowUiShader[] = "fake window UI WGSL";
namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out) { out.assign(8, 0); }
std::uint32_t address32(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { std::abort(); }
}

namespace ps2::gs::gpu::stat {
void init() {}
}
namespace at1::wgpu_scene {
ScenePlayback::~ScenePlayback() = default;
void MotionPresenter::reset() noexcept { std::abort(); } // no presenter can be live during this test
}
namespace ps2::gs::gpu::hw {
bool scene_init(Context &ctx) {
    fake::check(!ctx.localized_title_rgba8, "empty override index selected a localized title pipeline");
    fake::scene_grid = ctx.scale; return true;
}
bool authored_scene_init(WGPUDevice device,WGPUQueue queue) {
    fake::check(device==fake::device && queue && g_initializing && !post::g_state &&
                fake::shader_scopes.size()==2 && fake::scene_grid,
                "native material setup did not run at scoped startup");
    fake::check(!ps2::gs::authored_scene::wide_geometry_owner.load(),
                "renderer admission published before required material setup completed");
    ++fake::authored_starts;
    return fake::init_failure!="authored-material";
}
void authored_scene_device_reset() { ++fake::authored_resets; }
void scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t, std::uint32_t, bool) { fake::scene_target = {w, h}; }
void scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t lw, std::uint32_t lh, bool wide, float) {
    scene_extent(w,h,lw,lh,wide);
}
bool scene_unclipped_visible(const std::uint32_t *, const std::uint32_t *, int, const char **reason) {
    if (reason) *reason = "fixture";
    return false;
}
void scene_audit_wide_refusal(WideRefusal, const char *, std::uint64_t, std::uint32_t,
                              const std::array<std::uint32_t,5> &) { fake::check(false,"unexpected wide audit in shader startup"); }
void source_memory_written() {
    fake::check(g_initializing && g_vram && g_clut && !fake::compiling, "source banks not initialized before invalidating old proofs");
}
void scene_reset(bool) { std::abort(); }
void scene_motion_capture(bool enabled) noexcept { if (enabled) std::abort(); }
}
namespace at1::hd {
// No decoder or worker is started by this startup fixture.
class Consumer::Worker {};
Consumer::Consumer(Locate locate) : Consumer(std::move(locate), default_budget, 0) {}
Consumer::Consumer(Locate locate, std::size_t budget, std::size_t cap)
    : locate_(std::move(locate)), budget_(budget), locale_cap_(cap) {}
Consumer::~Consumer() = default;
void Consumer::enable_original_tracking(bool) {}
void Consumer::configure(const std::string &, const std::string &, const std::string &, UserHdLoading) {
    if (fake::init_failure == "hd") throw std::runtime_error("injected texture configuration error");
    ++fake::texture_configs;
}
void Consumer::prepare_localization() {
    fake::check(fake::texture_configs==1 && fake::locale_prepares==0 && fake::expect_surface,
                "locale working set prepared without a configured window startup");
    if (fake::init_failure == "success") {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!fake::compiling && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        fake::check(fake::compiling, "locale preload did not overlap GPU pipeline compilation");
    }
    ++fake::locale_prepares;
}
}
extern "C" {
void wgpuSetLogCallback(WGPULogCallback,void *) {}
void wgpuSetLogLevel(WGPULogLevel) {}
WGPUInstance wgpuCreateInstance(const WGPUInstanceDescriptor *d) {
    using namespace fake;
    if (init_failure == "success" || init_failure == "unavailable")
        check(texture_configs == 1, "locale preload was not scheduled before backend selection");
    check(d && d->nextInChain, "missing instance extras");
    const auto *extras = reinterpret_cast<const WGPUInstanceExtras *>(d->nextInChain);
    check(extras->chain.sType == static_cast<WGPUSType>(WGPUSType_InstanceExtras), "wrong extras ABI");
    mask = extras->backends; attempts.push_back(mask);
    if (init_failure == "dxc-default")
        check(mask == WGPUInstanceBackend_DX12 && extras->dx12ShaderCompiler == WGPUDx12Compiler_Dxc &&
              text(extras->dxcPath) == "fake-dxcompiler.dll", "DX12 startup did not request the discovered DXC");
    check(!live_surface, "next instance created before failed surface release");
    caps_validated = false;
    backend = mask == WGPUInstanceBackend_DX12 ? WGPUBackendType_D3D12 : WGPUBackendType_Vulkan;
    return fail_stage == 1 ? nullptr : instance;
}
WGPUSurface wgpuInstanceCreateSurface(WGPUInstance i, const WGPUSurfaceDescriptor *d) {
    using namespace fake;
    check(i == instance && d && d->nextInChain, "surface not created from current instance");
    check(!live_surface, "duplicate native surface creation");
    const auto *xlib = reinterpret_cast<const WGPUSurfaceSourceXlibWindow *>(d->nextInChain);
    check(xlib->chain.sType == WGPUSType_SurfaceSourceXlibWindow && xlib->display == target.display && xlib->window == target.window,
          "actual native target lost at surface creation");
    if (fail_stage == 8) return nullptr;
    ++surfaces_created; live_surface = true;
    return surface;
}
WGPUStatus wgpuSurfaceGetCapabilities(WGPUSurface s, WGPUAdapter a, WGPUSurfaceCapabilities *c) {
    using namespace fake;
    check(s == surface && a == adapter && live_surface, "capabilities queried on wrong surface/adapter");
    ++caps_queried;
    static WGPUTextureFormat formats[] = {WGPUTextureFormat_BGRA8UnormSrgb, WGPUTextureFormat_BGRA8Unorm};
    static WGPUPresentMode modes[] = {WGPUPresentMode_Fifo, WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox};
    c->formatCount = fail_stage == 10 || (empty_caps_mask & mask) ? 0 : std::size(formats);
    c->formats = formats;
    c->presentModeCount = fail_stage == 11 ? 0 : std::size(modes);
    c->presentModes = modes;
    c->usages = fail_stage == 12 ? WGPUTextureUsage_None : WGPUTextureUsage_RenderAttachment;
    caps_validated = fail_stage != 9 && c->formatCount && c->presentModeCount && c->usages;
    return fail_stage == 9 ? WGPUStatus_Error : WGPUStatus_Success;
}
void wgpuSurfaceCapabilitiesFreeMembers(WGPUSurfaceCapabilities) { ++fake::caps_freed; }
void wgpuSurfaceRelease(WGPUSurface s) {
    fake::check(s == fake::surface && fake::live_surface, "surface released twice/wrong handle");
    ++fake::surfaces_released; fake::live_surface = false; fake::cleanup.push_back("surface");
}
WGPUFuture wgpuInstanceRequestAdapter(WGPUInstance, const WGPURequestAdapterOptions *o, WGPURequestAdapterCallbackInfo cb) {
    using namespace fake;
    check(o->forceFallbackAdapter == (!expect_surface && std::getenv("PS2_GPU_FALLBACK") != nullptr), "fallback selector changed");
    check(o->powerPreference == (std::getenv("PS2_GPU_LOW_POWER") ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance), "power selector changed");
    check(o->compatibleSurface == (expect_surface ? surface : nullptr), "adapter did not select against actual surface/headless changed");
    check(!expect_surface || live_surface, "adapter selection preceded surface creation");
    const bool fail = fail_stage == 2 || (fail_mask & mask) || (o->compatibleSurface && (incompatible_mask & mask));
    cb.callback(fail ? WGPURequestAdapterStatus_Unavailable : WGPURequestAdapterStatus_Success,
                fail ? nullptr : adapter, {"fake adapter response", WGPU_STRLEN}, cb.userdata1, cb.userdata2);
    return {};
}
WGPUStatus wgpuAdapterGetInfo(WGPUAdapter, WGPUAdapterInfo *i) {
    using namespace fake;
    if (fail_stage == 3) return WGPUStatus_Error;
    i->backendType = fail_stage == 7 ? WGPUBackendType_Metal : backend;
    i->adapterType = software_all || (software_vulkan && backend == WGPUBackendType_Vulkan) ? WGPUAdapterType_CPU : WGPUAdapterType_DiscreteGPU;
    i->vendorID = 0x1234;
    i->device = {"fake GPU", 8}; i->description = {"CPU-only fixture", 16};
    return WGPUStatus_Success;
}
void wgpuAdapterInfoFreeMembers(WGPUAdapterInfo) { ++fake::infos_freed; }
WGPUStatus wgpuAdapterGetLimits(WGPUAdapter, WGPULimits *l) {
    fake::limits(l); return fake::fail_stage == 4 ? WGPUStatus_Error : WGPUStatus_Success;
}
WGPUBool wgpuAdapterHasFeature(WGPUAdapter, WGPUFeatureName f) {
    return f == WGPUFeatureName_TimestampQuery ? fake::timestamp : f == WGPUFeatureName_DualSourceBlending ? fake::dual : false;
}
WGPUFuture wgpuAdapterRequestDevice(WGPUAdapter, const WGPUDeviceDescriptor *d, WGPURequestDeviceCallbackInfo cb) {
    using namespace fake;
    ++devices_requested; device_attempts.push_back(mask);
    check(!expect_surface || (live_surface && caps_validated), "device created before surface compatibility was established");
    check(d->requiredLimits->maxStorageBufferBindingSize == 512ull << 20, "storage request changed");
    check(d->requiredLimits->maxBufferSize == 1ull << 30, "buffer request changed");
    check(d->requiredLimits->maxTextureDimension2D == 16384, "texture limit request changed");
    check(d->requiredFeatureCount == std::size_t(timestamp) + std::size_t(dual), "feature count changed");
    for (std::size_t n = 0; n < d->requiredFeatureCount; ++n)
        check(d->requiredFeatures[n] == (timestamp && n == 0 ? WGPUFeatureName_TimestampQuery : WGPUFeatureName_DualSourceBlending), "feature request changed");
    const auto &uncaptured = d->uncapturedErrorCallbackInfo;
    check(uncaptured.callback == ps2::gs::gpu::on_error, "fatal error callback lost");
    if (init_failure == "uncaptured-error")
        uncaptured.callback(&device, WGPUErrorType_Validation, {"injected validation error", WGPU_STRLEN},
                            uncaptured.userdata1, uncaptured.userdata2);
    cb.callback(fail_stage == 5 ? WGPURequestDeviceStatus_Error : WGPURequestDeviceStatus_Success,
                fail_stage == 5 ? nullptr : device, {"fake device response", 20}, cb.userdata1, cb.userdata2);
    return {};
}
WGPUStatus wgpuDeviceGetLimits(WGPUDevice, WGPULimits *l) {
    fake::limits(l);
    if (fake::init_failure == "capacity") l->maxStorageBufferBindingSize = 1;
    if (fake::init_failure.ends_with("-scene-boundary")) {
        l->maxStorageBufferBindingSize = 128ull << 20;
        l->maxBufferSize = 256ull << 20;
        l->maxTextureDimension2D = 8192;
    }
    return fake::fail_stage == 6 ? WGPUStatus_Error : WGPUStatus_Success;
}
void wgpuInstanceRelease(WGPUInstance) {
    fake::check(!fake::live_surface, "instance released before its surface");
    ++fake::instances_released; fake::cleanup.push_back("instance");
}
void wgpuAdapterRelease(WGPUAdapter) { ++fake::adapters_released; fake::cleanup.push_back("adapter"); }
void wgpuDeviceRelease(WGPUDevice) { ++fake::devices_released; fake::cleanup.push_back("device"); }
// Attach runs the real surface reuse, configuration and blit descriptor path;
// these fake C calls perform no shader compilation and create no GPU resources.
void wgpuSurfaceConfigure(WGPUSurface s, const WGPUSurfaceConfiguration *c) {
    using namespace fake;
    check(s == surface && live_surface && c->device == device, "configured wrong surface/device");
    check(c->width == target.width && c->height == target.height, "drawable dimensions changed");
    check(c->format == WGPUTextureFormat_BGRA8Unorm && c->presentMode == WGPUPresentMode_Mailbox, "format/present preference changed");
}
WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice, const WGPUShaderModuleDescriptor *d) {
    if (d->nextInChain && d->nextInChain->sType == WGPUSType_ShaderSourceWGSL) {
        const auto &wgsl = *reinterpret_cast<const WGPUShaderSourceWGSL *>(d->nextInChain);
        if (fake::text(wgsl.code).find("fn pair_fragment(") != std::string_view::npos) return fake::rgb24_module;
    }
    return fake::init_failure == "module" ? nullptr : reinterpret_cast<WGPUShaderModule>(10);
}
WGPUShaderModule wgpuDeviceCreateShaderModuleTrusted(WGPUDevice device, const WGPUShaderModuleDescriptor *d, WGPUShaderRuntimeChecks) {
    return wgpuDeviceCreateShaderModule(device, d);
}
WGPUBindGroupLayout wgpuDeviceCreateBindGroupLayout(WGPUDevice, const WGPUBindGroupLayoutDescriptor *) { return reinterpret_cast<WGPUBindGroupLayout>(11); }
WGPUPipelineLayout wgpuDeviceCreatePipelineLayout(WGPUDevice, const WGPUPipelineLayoutDescriptor *) { return reinterpret_cast<WGPUPipelineLayout>(12); }
WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice device, const WGPURenderPipelineDescriptor *d) {
    using namespace fake;
    if (d->vertex.module != rgb24_module) return reinterpret_cast<WGPURenderPipeline>(13);
    check_rgb24_scope(device, d->vertex.module);
    check(++rgb24_builds == 2 && text(d->vertex.entryPoint) == "pair_vertex" && d->fragment &&
          d->fragment->module == rgb24_module && text(d->fragment->entryPoint) == "pair_fragment" &&
          d->fragment->targetCount == 1, "unexpected RGB24 render pipeline descriptor");
    const auto &target = d->fragment->targets[0];
    check(target.format == WGPUTextureFormat_RGBA8Unorm && target.blend &&
          target.blend->color.operation == WGPUBlendOperation_Add &&
          target.blend->color.srcFactor == WGPUBlendFactor_SrcAlpha &&
          target.blend->color.dstFactor == WGPUBlendFactor_OneMinusSrcAlpha &&
          target.writeMask == (WGPUColorWriteMask_Red | WGPUColorWriteMask_Green | WGPUColorWriteMask_Blue),
          "RGB24 render pipeline lost fixed-function source-over or RGB-only writes");
    if (init_failure == "pair-validation") shader_errors[0] = true;
    return rgb24_color;
}
void wgpuRenderPipelineRelease(WGPURenderPipeline p) {
    if (p == fake::rgb24_color) { ++fake::rgb24_releases; return; }
    fake::check(p == reinterpret_cast<WGPURenderPipeline>(13),"released an invalid render pipeline");
}
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *d) {
    ++fake::buffers_created;
    fake::buffer_sizes.push_back(d->size);
    return fake::init_failure == "buffer" ? nullptr : reinterpret_cast<WGPUBuffer>(fake::buffers_created);
}
WGPUTexture wgpuDeviceCreateTexture(WGPUDevice device, const WGPUTextureDescriptor *d) {
    fake::check(device == fake::device && d->size.width == 1 && d->size.height == 1 &&
                d->size.depthOrArrayLayers == 1 && d->format == WGPUTextureFormat_RGBA8Unorm &&
                d->usage == WGPUTextureUsage_TextureBinding, "unexpected startup texture");
    return fake::blit_dummy;
}
WGPUTextureView wgpuTextureCreateView(WGPUTexture texture, const WGPUTextureViewDescriptor *) {
    fake::check(texture == fake::blit_dummy, "unexpected startup texture view");
    return fake::blit_dummy_view;
}
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice, const WGPUBindGroupDescriptor *) { return reinterpret_cast<WGPUBindGroup>(15); }
void wgpuBindGroupLayoutRelease(WGPUBindGroupLayout) {}
void wgpuBindGroupRelease(WGPUBindGroup) {}
void wgpuPipelineLayoutRelease(WGPUPipelineLayout) {}
void wgpuBufferRelease(WGPUBuffer) { std::abort(); }
// Sanitizer metadata can retain the optional render worker, but startup must never encode.
WGPUCommandBuffer wgpuCommandEncoderFinish(WGPUCommandEncoder, const WGPUCommandBufferDescriptor *) { std::abort(); }
void wgpuCommandEncoderRelease(WGPUCommandEncoder) { std::abort(); }
void wgpuCommandBufferRelease(WGPUCommandBuffer) { std::abort(); }
// GCC's sanitizer build retains DenseEffectTarget's destructor via shared_ptr
// metadata even though this startup fixture never allocates one.
void wgpuTextureViewRelease(WGPUTextureView view) { fake::check(view == fake::blit_dummy_view,"unexpected startup view release"); }
void wgpuTextureRelease(WGPUTexture texture) { fake::check(texture == fake::blit_dummy,"unexpected startup texture release"); }
void wgpuDevicePushErrorScope(WGPUDevice, WGPUErrorFilter f) {
    std::lock_guard lock(fake::shader_mutex);
    fake::check(std::this_thread::get_id() == fake::startup_thread && fake::shader_in_flight == 0,
                "compiler worker manipulated the shared device scopes");
    fake::shader_scopes.push_back(f);
}
WGPUFuture wgpuDevicePopErrorScope(WGPUDevice, WGPUPopErrorScopeCallbackInfo callback) {
    std::lock_guard lock(fake::shader_mutex);
    fake::check(std::this_thread::get_id() == fake::startup_thread && fake::shader_in_flight == 0,
                "device scopes popped before compilers joined");
    fake::check(!fake::shader_scopes.empty(), "error scopes unbalanced");
    const auto filter = fake::shader_scopes.back();
    fake::shader_scopes.pop_back();
    const bool oom = filter == WGPUErrorFilter_OutOfMemory;
    if (fake::shader_errors[oom]) {
        fake::shader_errors[oom] = false;
        callback.callback(WGPUPopErrorScopeStatus_Success, oom ? WGPUErrorType_OutOfMemory : WGPUErrorType_Validation,
                          {"scoped compilation failure with non-null handle", WGPU_STRLEN},
                          callback.userdata1, callback.userdata2);
    } else {
        callback.callback(WGPUPopErrorScopeStatus_Success, WGPUErrorType_NoError, WGPU_STRING_VIEW_INIT,
                          callback.userdata1, callback.userdata2);
    }
    return WGPUFuture{};
}
void wgpuComputePipelineRelease(WGPUComputePipeline p) {
    std::lock_guard lock(fake::shader_mutex);
    if (p == fake::rgb24_compute) { ++fake::rgb24_releases; return; }
    if (p == fake::native_clut_handle) {
        fake::check(++fake::native_clut_releases==1 && fake::native_clut_calls==1,"invalid native CLUT release");
        return;
    }
    const auto index = reinterpret_cast<std::uintptr_t>(p) - 16;
    fake::check(index < fake::shader_calls.size() && fake::shader_calls[index] == 1 &&
                ++fake::shader_releases[index] == 1, "released an invalid or already released pipeline");
}
WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice device, const WGPUComputePipelineDescriptor *d) {
    using namespace ps2::gs::gpu;
    using namespace fake;
    const auto entry = text(d->compute.entryPoint);
    if (d->compute.module == rgb24_module) {
        check_rgb24_scope(device, d->compute.module);
        check(++rgb24_builds == 1 && entry == "composite" && !d->compute.constantCount,
              "unexpected RGB24 packed compute pipeline descriptor");
        return rgb24_compute;
    }
    const bool dxc = std::getenv("AT1_FAKE_DXC") != nullptr;
    check(!dxc || std::this_thread::get_id() == startup_thread, "shared DXC object used outside its owner thread");
    const int index = static_cast<int>(std::find(kEntryPoints, kEntryPoints + kPipelines, entry) - kEntryPoints);
    const double scale = !expect_surface && std::getenv("PS2_SCALE") ? 4.0 : 1.0;
    const bool native_clut=entry=="load_clut" && d->compute.constantCount==2 &&
        text(d->compute.constants[1].key)=="NATIVE_CLUT" && d->compute.constants[1].value==1.0;
    check(index < kPipelines && std::find(source_entries.begin(), source_entries.end(), entry) != source_entries.end() &&
          text(d->label) == entry && (d->compute.constantCount == 1 || native_clut) &&
          text(d->compute.constants[0].key) == "SCALE" && d->compute.constants[0].value == scale &&
          d->compute.module == reinterpret_cast<WGPUShaderModule>(10) && d->layout == g_pipeline_layout &&
          device == fake::device, "shipping source-memory descriptor (entry, overrides or handles) changed");
    std::unique_lock lock(shader_mutex);
    check(module_releases == 0 && shader_scopes == std::vector{WGPUErrorFilter_OutOfMemory, WGPUErrorFilter_Validation},
          "compile began without a live module and shared scopes");
    if(native_clut) {
        check(!shader_in_flight && ++native_clut_calls==1,"native CLUT specialization did not compile once after the source lanes");
        return native_clut_handle;
    }
    check(++shader_calls[index] == 1, "compiled the same descriptor twice");
    ++shader_in_flight;
    shader_peak = std::max(shader_peak, shader_in_flight);
    compiling = true;
    shader_ready.notify_all();
    // Force real overlap on both the success and failure paths, not a timer comparison.
    if (init_failure == "success" || init_failure == "source-null" || init_failure == "two-scoped-errors") {
        if (!shader_ready.wait_for(lock, std::chrono::seconds(3), [&] { return shader_peak == 3; })) {
            --shader_in_flight;
            std::fprintf(stderr, "shader startup fixture: Vulkan source conversion calls did not overlap\n");
            return nullptr;
        }
    }
    --shader_in_flight;
    if (entry == "upload" && init_failure == "source-null") return nullptr;
    if (entry == "copy_read" && (init_failure == "source-validation" || init_failure == "two-scoped-errors"))
        shader_errors[0] = true;
    if (entry == "resolve" && (init_failure == "source-oom" || init_failure == "two-scoped-errors"))
        shader_errors[1] = true;
    return reinterpret_cast<WGPUComputePipeline>(16 + index);
}
void wgpuShaderModuleRelease(WGPUShaderModule module) {
    std::lock_guard lock(fake::shader_mutex);
    fake::check(fake::shader_in_flight == 0, "module released before compilers joined");
    if (module == fake::rgb24_module) ++fake::rgb24_module_releases;
    else ++fake::module_releases;
}
WGPUQueue wgpuDeviceGetQueue(WGPUDevice) { return reinterpret_cast<WGPUQueue>(17); }
WGPUQuerySet wgpuDeviceCreateQuerySet(WGPUDevice, const WGPUQuerySetDescriptor *) { return reinterpret_cast<WGPUQuerySet>(18); }
void wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer, std::uint64_t, const void *, std::size_t) {}
void wgpuBufferUnmap(WGPUBuffer) { std::abort(); }
const void *wgpuBufferGetConstMappedRange(WGPUBuffer, std::size_t, std::size_t) { std::abort(); }
void wgpuInstanceProcessEvents(WGPUInstance) { fake::check(false, "unexpected asynchronous callback"); }
WGPUBool wgpuDevicePoll(WGPUDevice, WGPUBool, const WGPUSubmissionIndex *) { fake::check(false, "unexpected GPU poll"); return true; }
}

int main(int argc, char **argv) {
    using namespace ps2::gs::gpu;
    using fake::check;
    try {
        fake::reset();
        if (argc == 2) {
            const std::string which = argv[1];
            if (which.starts_with("density-")) {
                const bool windowed = !which.starts_with("density-headless-");
                const bool invalid = which == "density-headless-invalid";
                const bool hi = which != "density-100";
                const bool wide = which != "density-125-classic";
                const std::uint32_t grid = which == "density-headless-4" ? 4 : 1;
                fake::expect_surface = windowed;
                fake::target.width = 2557;
                fake::target.height = 1439;
                ps2::g_options.widescreen = wide;
                setenv("PS2_RENDER_PERCENT", hi ? "125" : "100", 1);
                if (windowed || grid > 1 || invalid)
                    setenv("PS2_SCALE", windowed ? "6" : invalid ? "7" : "4", 1);
                const bool ready = init(Mode::primary, windowed ? &fake::target : nullptr);
                if (invalid) {
                    check(!ready && fake::buffer_sizes.empty(), "invalid headless grid reached resource allocation");
                    return 0;
                }
                check(ready, "failed to initialize renderer for density control");
                check(fake::locale_prepares == int(windowed), "locale working set did not follow the windowed init boundary");
                check(fake::authored_starts == 1 && fake::authored_resets == 0,
                      "the native material owner must initialize on both windowed and offscreen devices");
                const bool rgb24 = grid == 1;
                check(fake::rgb24_builds == 2 * int(rgb24) && g_ordered_rgb24.painter.pair_pipelines_ready(g_device) == rgb24,
                      "RGB24 pipeline warming did not follow the canonical grid");
                const auto bytes = [](WGPUBuffer buffer) {
                    return fake::buffer_sizes.at(reinterpret_cast<std::uintptr_t>(buffer) - 1);
                };
                const auto square = std::uint64_t(grid) * grid;
                check(bytes(g_vram) == (4u << 20) * square && bytes(g_scratch) == (8u << 20) * square &&
                      bytes(g_readback) == (4u << 20) * square, "GS buffer allocations changed with native density");
                if (windowed) {
                    const auto expected = !wide ? std::array{2398u, 1799u} :
                                          hi ? std::array{3197u, 1799u} : std::array{2557u, 1439u};
                    check(fake::scene_target == expected && fake::scene_grid == grid,
                          "native draw target did not receive fitted density on the canonical GS grid");
                    DisplaySource src{};
                    src.width = 640;
                    src.height = 448;
                    const auto fallback = ps2::native_video::fit(2557, 1439, false);
                    report_raster(src, fallback);
                    src.halved = true;
                    report_raster(src, fallback);
                } else {
                    check(fake::scene_grid == grid && fake::scene_target == std::array{800u, 450u},
                          "headless native scene extent changed with the compatibility grid");
                }
                return 0;
            }
            if (which.starts_with("init-")) {
                fake::expect_surface = true;
                fake::init_failure = which.substr(5);
                if (fake::init_failure == "unavailable") fake::fail_mask = ~0u;
                if (fake::init_failure == "render") setenv("PS2_RENDER_PERCENT", "51", 1);
                if (fake::init_failure == "drawable") fake::target.width = 20000;
                if (fake::init_failure.ends_with("-scene-boundary")) {
                    ps2::g_options.widescreen = true;
                    const bool oversized = fake::init_failure == "blocked-scene-boundary";
                    fake::target.width = oversized ? 4096 : 3840;
                    fake::target.height = oversized ? 2304 : 2160;
                    setenv("PS2_RENDER_PERCENT", "200", 1);
                }
                const bool dxc = fake::init_failure == "dxc-default";
                if (dxc) {
                    setenv("PS2_GPU_BACKEND", "dx12", 1);
                    setenv("AT1_FAKE_DXC", "1", 1);
                }
                bool ready = false;
                std::string failure;
                try { ready = init(Mode::primary, &fake::target); }
                catch (const std::runtime_error &e) { failure = e.what(); }
                const bool caught = !failure.empty();
                const bool pair_refused = fake::init_failure == "pair-validation";
                const bool expected_ready = fake::init_failure == "success" || dxc ||
                                            fake::init_failure == "allowed-scene-boundary" || pair_refused;
                check(ready == expected_ready, "production initialization failure did not reach its caller");
                check(!g_initializing, "startup owner flag survived return/unwind");
                check((g_mode == Mode::primary) == ready && (g_current_mode == Mode::primary) == ready,
                      "partial renderer was published as ready");
                check(ps2::gs::authored_scene::wide_geometry_owner.load() == ready,
                      "renderer admission callbacks did not follow startup readiness");
                check(!post::g_state, "initialization started the renderer submit worker");
                check(fake::shader_scopes.empty(), "shader startup left active error scopes");
                check(fake::shader_errors == std::array{false, false}, "shader startup lost a scoped error");
                if (fake::init_failure == "unavailable")
                    check(fake::locale_prepares == 1, "adapter refusal did not join the localization preload");
                if (expected_ready) {
                    check(fake::locale_prepares == 1, "renderer returned before locale preload completed");
                    check(!caught && fake::module_releases == 1, "renderer did not finish shader startup cleanly");
                    if (dxc)
                        check(g_dx12_compiler && std::string_view(g_dx12_compiler) == "DXC", "fixture did not select DXC");
                    for (int i = 0; i < kPipelines; ++i) {
                        const bool required = std::ranges::find(fake::source_entries, kEntryPoints[i]) != fake::source_entries.end();
                        check(fake::shader_calls[i] == int(required) && fake::shader_releases[i] == 0 &&
                              g_pipelines[i] == (required ? reinterpret_cast<WGPUComputePipeline>(16 + i) : nullptr),
                              "ready renderer missed, swapped or released a required source conversion");
                    }
                    check(std::ranges::count(fake::shader_calls, 1) == std::ssize(fake::source_entries),
                          "ready renderer did not compile every source conversion");
                    check(fake::native_clut_calls==1 && !fake::native_clut_releases &&
                          g_native_clut_pipeline==fake::native_clut_handle,"ready renderer lost the native CLUT specialization");
                    check(fake::authored_starts == 1 && !fake::authored_resets,"ready renderer published without warmed materials");
                    check(upload_authored_rgb24_scratch && fake::rgb24_builds == 2 && fake::rgb24_module_releases == 2 &&
                          fake::rgb24_releases == 2 * int(pair_refused) &&
                          g_ordered_rgb24.painter.pair_pipelines_ready(g_device) == !pair_refused,
                          "RGB24 startup admission, fallback or callback registration changed");
                } else if (fake::init_failure == "authored-material") {
                    check(caught && failure=="native scene material pipeline initialization failed" &&
                          fake::authored_starts==1 && fake::authored_resets==1 &&
                          fake::scene_target==std::array{0u,0u}, "failed authored pipeline escaped startup cleanup");
                } else {
                    check(std::ranges::none_of(g_pipelines, [](auto pipeline) { return pipeline != nullptr; }),
                          "failed shader startup published a compute pipeline");
                    if (fake::init_failure.starts_with("source-") || fake::init_failure == "two-scoped-errors") {
                        check(caught && failure == "Required source conversion shader compilation failed" &&
                              fake::module_releases == 1 && fake::shader_in_flight == 0 && !fake::authored_starts &&
                              std::ranges::count(fake::shader_calls, 1) == std::ssize(fake::source_entries),
                              "shader failure bypassed startup caller or failed to join source conversions");
                        check(fake::native_clut_calls==1 && fake::native_clut_releases==1 &&
                              !g_native_clut_pipeline,"failed startup retained native CLUT specialization");
                        for (int i = 0; i < kPipelines; ++i) {
                            const bool null_handle = i == kUpload && fake::init_failure == "source-null";
                            check(fake::shader_releases[i] == (null_handle ? 0 : fake::shader_calls[i]),
                                  "failed shader compilation retained a partial or error pipeline");
                        }
                    }
                    else if (fake::init_failure == "module" || fake::init_failure == "buffer" || fake::init_failure == "hd")
                        check(caught && fake::module_releases == 0 && !fake::compiling, "early exception started shader work");
                    else
                        check(!caught && fake::buffers_created == 0, "early refusal allocated renderer resources");
                }
                if (fake::init_failure == "success" || fake::init_failure == "source-null" || fake::init_failure == "two-scoped-errors")
                    check(fake::shader_peak == 3, "Vulkan startup did not overlap its three compiler lanes");
                std::printf("production initialization returned to launcher: PASS (%s)\n", which.c_str());
                return 0;
            }
            bool returned = false;
            if (which == "invalid") {
                setenv("PS2_GPU_BACKEND", "vulakn", 1);
                returned = !select_backend(true);
            } else if (which == "unavailable") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                fake::fail_mask = WGPUInstanceBackend_Vulkan;
                returned = !select_backend(true);
            } else if (which == "surface-unavailable" || which == "surface-empty-caps") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                fake::expect_surface = true;
                fake::incompatible_mask = which == "surface-unavailable" ? WGPUInstanceBackend_Vulkan : 0;
                fake::empty_caps_mask = which == "surface-empty-caps" ? WGPUInstanceBackend_Vulkan : 0;
                returned = !select_backend(true, &fake::target);
                check(fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan}, "forced incompatible API tried another backend");
                check(fake::devices_requested == 0 && !fake::live_surface && !g_surface && !g_adapter && !g_device && !g_instance,
                      "forced incompatible API created device or left resources");
                std::fprintf(stderr, "forced surface refusal cleanup: PASS\n");
            } else if (which == "surface-late-failure") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                fake::expect_surface = true;
                check(select_backend(true, &fake::target), "forced compatible startup failed");
                g_mode = Mode::primary;
                fake::fail_stage = 10;
                returned = !attach_surface(fake::target);
                check(!g_surface && !g_blit && !fake::live_surface, "failed native attach left a presenter");
            } else if (which == "software-only") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                setenv("PS2_GPU_FALLBACK", "1", 1);
                fake::software_all = true;
                fake::expect_surface = true;
                returned = !select_backend(true, &fake::target);
                check(fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan} &&
                      fake::device_attempts.empty() && !fake::live_surface, "forced Vulkan accepted CPU or tried another API");
            } else if (which == "uncaptured-error") {
                fake::init_failure = which;
                (void)select_backend(true);
            } else return 3;
            if (returned) {
                std::fprintf(stderr, "startup refusal returned to caller\n");
                return 1;
            }
            return 2; // Runtime/driver fatal paths must still terminate with EXIT_FAILURE.
        }
        std::vector<BackendTry> order;
        check(backend_order("", true, order) && order.size() == 2 && order[0].backends == WGPUInstanceBackend_Vulkan && order[1].backends == WGPUInstanceBackend_DX12, "Windows startup route");
        check(backend_order("", false, order) && order.size() == 1 && order[0].backends == WGPUInstanceBackend_Primary, "non-Windows default changed");
        for (const char *s : {"vulkan", "VULKAN", "VuLkAn", "dx12", "DX12", "d3d12", "D3D12"}) {
            check(backend_order(s, true, order) && order.size() == 1, "explicit backend not singular");
            check(order[0].backends == (s[0] == 'v' || s[0] == 'V' ? WGPUInstanceBackend_Vulkan : WGPUInstanceBackend_DX12), "explicit backend changed");
        }
        for (const char *s : {"auto", "vulakn", "vulkan ", " dx12", "metal", "0", "vulkan,dx12"})
            check(!backend_order(s, true, order) && order.empty(), "invalid backend admitted");
        check(select_backend(true), "default selection failed");
        check(fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan}, "default entered HLSL path");
        check(g_dx12_compiler == nullptr && std::strcmp(g_shader_backend, "vulkan") == 0 && g_vendor_id == 0x1234, "selected backend identity");
        check(g_video_limits.maxStorageBufferBindingSize == 512ull << 20, "granted limits lost");
        fake::reset(); fake::fail_mask = WGPUInstanceBackend_Vulkan;
        check(select_backend(true), "DX12 fallback unavailable");
        check(fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan, WGPUInstanceBackend_DX12} && std::strcmp(g_dx12_compiler, "FXC") == 0, "fallback routing/compiler");
        check(fake::instances_released == 1, "failed instance not released");
        fake::reset(); fake::software_vulkan = true; fake::expect_surface = true;
        setenv("PS2_GPU_FALLBACK", "1", 1);
        check(select_backend(true, &fake::target) && fake::attempts.size() == 2 && g_dx12_compiler &&
              fake::device_attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_DX12},
              "Auto must skip CPU Vulkan and select hardware DX12");
        fake::reset(); fake::software_all = true; fake::expect_surface = true;
        check(!select_backend(true, &fake::target) &&
              fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan, WGPUInstanceBackend_DX12} &&
              !g_instance && !g_device && !g_surface && fake::device_attempts.empty(),
              "CPU-only desktop must stop after both hardware candidates");
        fake::reset(); fake::fail_mask = WGPUInstanceBackend_Vulkan | WGPUInstanceBackend_DX12;
        check(!select_backend(true) && fake::attempts.size() == 2, "default failure boundedness");
        fake::reset(); setenv("PS2_GPU_BACKEND", "D3D12", 1);
        check(select_backend(true) && fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_DX12}, "forced DX12 override");
        fake::reset(); fake::software_all = true;
        setenv("PS2_GPU_BACKEND", "VULKAN", 1); setenv("PS2_GPU_LOW_POWER", "1", 1);
        check(!select_backend(true) && !g_device, "headless CPU adapter was selected implicitly");
        setenv("PS2_GPU_FALLBACK", "1", 1);
        check(select_backend(true) && fake::attempts.size() == 2 && !g_surface, "headless Vulkan CPU opt-in");
        g_mode = Mode::primary;
        check(!attach_surface(fake::target) && !fake::surfaces_created && !g_blit,
              "headless device was allowed to acquire a desktop surface");
        for (int stage : {1, 2, 3, 4, 5, 6, 7}) {
            fake::reset(); fake::fail_stage = stage;
            check(!open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", {}), "injected failure ignored");
            check(!g_instance && !g_device, "failed startup left live GPU state");
            check(fake::instances_released == (stage == 1 ? 0 : 1), "instance cleanup");
            check(fake::adapters_released == (stage <= 2 ? 0 : 1), "adapter cleanup");
            check(fake::devices_released == (stage == 6 ? 1 : 0), "device cleanup");
        }
        // Surface-aware selection: no device/shader work on incompatible Vulkan.
        for (bool adapter_refuses : {true, false}) {
            fake::reset(); fake::expect_surface = true;
            if (adapter_refuses) fake::incompatible_mask = WGPUInstanceBackend_Vulkan;
            else fake::empty_caps_mask = WGPUInstanceBackend_Vulkan;
            check(select_backend(true, &fake::target), "compatible DX12 fallback failed");
            check(fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan, WGPUInstanceBackend_DX12}, "surface fallback order changed");
            check(fake::device_attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_DX12}, "incompatible backend created device");
            check(fake::surfaces_created == 2 && fake::surfaces_released == 1 && g_surface == fake::surface, "failed candidate surface not released/success not retained");
            check(fake::caps_freed == fake::caps_queried, "startup capabilities allocation leaked");
            g_mode = Mode::primary;
            check(attach_surface(fake::target), "prepared surface attach failed");
            check(g_window_pipeline && g_window_layout && g_window_format == g_surface_format,
                  "window UI compiler not ready at surface attach");
            check(fake::surfaces_created == 2 && fake::surfaces_released == 1, "attach recreated prepared native surface");
            auto other = fake::target; ++other.window;
            check(!prepare_surface(other) && g_surface == fake::surface, "different target silently reused startup surface");
        }
        fake::reset(); fake::expect_surface = true;
        check(select_backend(true, &fake::target) && fake::attempts.size() == 1, "compatible Vulkan was not preferred");
        check(fake::device_attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan}, "compatible Vulkan not retained");
        fake::reset(); fake::incompatible_mask = WGPUInstanceBackend_Vulkan;
        check(select_backend(true) && fake::attempts.size() == 1 && !g_surface && fake::surfaces_created == 0 && fake::caps_queried == 0,
              "headless compute adapter incorrectly required a surface");
        // Every failed stage releases its owned instance/surface/adapter/device.
        for (int stage = 1; stage <= 12; ++stage) {
            fake::reset(); fake::fail_stage = stage; fake::expect_surface = true;
            check(!open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", {}, &fake::target), "surface startup failure ignored");
            check(!g_instance && !g_adapter && !g_device && !g_surface && !fake::live_surface, "surface startup failure left live state");
            check(fake::instances_released == (stage == 1 ? 0 : 1), "surface-aware instance cleanup");
            check(fake::surfaces_released == (stage == 1 || stage == 8 ? 0 : 1), "surface-aware surface cleanup");
            check(fake::adapters_released == (stage == 1 || stage == 2 || stage == 8 ? 0 : 1), "surface-aware adapter cleanup");
            check(fake::devices_released == (stage == 6 ? 1 : 0), "surface-aware device cleanup");
            check(fake::caps_freed == fake::caps_queried, "failure capabilities allocation leaked");
        }
        for (bool timestamp : {false, true}) for (bool dual : {false, true}) {
            fake::reset(); fake::timestamp = timestamp; fake::dual = dual;
            check(open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", {}), "feature combination failed");
        }

        std::printf("shader startup CPU: PASS (%d assertions; fake C API only)\n", fake::checks.load());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "shader startup CPU: FAIL: %s\n", e.what()); return 1;
    }
}
