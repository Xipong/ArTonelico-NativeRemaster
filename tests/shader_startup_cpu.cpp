// CPU-only: actual production GPU initialization with a fake WebGPU C API.
// Linker GC discards the game and draw paths. No GPU/SDK library.
#include "shader_startup_gpu.inc"
#include <stdexcept>

namespace fake {
int checks = 0;
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
WGPUInstance instance = reinterpret_cast<WGPUInstance>(1);
WGPUAdapter adapter = reinterpret_cast<WGPUAdapter>(2);
WGPUDevice device = reinterpret_cast<WGPUDevice>(3);
WGPUSurface surface = reinterpret_cast<WGPUSurface>(4);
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
std::atomic<int> module_releases{0}, mip_started{0}, mip_finished{0};
std::atomic<bool> primary_failed{false};
int buffers_created = 0, plain_pipelines = 0, pipeline_releases = 0;
std::vector<WGPUErrorFilter> shader_scopes;
std::atomic<WGPUErrorType> shader_error{WGPUErrorType_NoError};
std::vector<std::uint32_t> attempts;
void limits(WGPULimits *v) {
    *v = WGPU_LIMITS_INIT;
    v->maxStorageBufferBindingSize = 512ull << 20;
    v->maxBufferSize = 1ull << 30;
    v->maxTextureDimension2D = 16384;
}
void reset() {
    using namespace ps2::gs::gpu;
    g_instance = nullptr; g_adapter = nullptr; g_device = nullptr; g_surface = nullptr;
    g_surface_target = {};
    g_blit = nullptr; g_mode = Mode::off;
    incompatible_mask = empty_caps_mask = 0;
    surfaces_created = surfaces_released = caps_queried = caps_freed = devices_requested = 0;
    expect_surface = live_surface = caps_validated = false;
    device_attempts.clear(); cleanup.clear();
    g_dx12_compiler = nullptr;
    attempts.clear(); fail_mask = 0; fail_stage = 0;
    software_vulkan = software_all = false; timestamp = dual = true;
    init_failure.clear(); buffers_created = plain_pipelines = pipeline_releases = 0;
    shader_scopes.clear(); shader_error = WGPUErrorType_NoError;
    module_releases = mip_started = mip_finished = 0; primary_failed = false;
    instances_released = adapters_released = devices_released = infos_freed = 0;
    unsetenv("PS2_GPU_BACKEND"); unsetenv("PS2_GPU_FALLBACK"); unsetenv("PS2_GPU_LOW_POWER");
    unsetenv("PS2_PRESENT_MODE"); unsetenv("PS2_FRAME_LATENCY");
    unsetenv("PS2_RENDER_PERCENT"); unsetenv("PS2_MIPMAP");
}
}
namespace ps2 {
Options g_options;
void native_pointer_presented(std::uint64_t, bool) { fake::check(false, "startup retired an unowned picture"); }
void native_pointer_presented(std::uint64_t frame, bool success, bool) { native_pointer_presented(frame,success); }
}
const char kBlitShader[] = "fake blit WGSL";
const char kGsShader[] = "fake GS WGSL";
namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out) { out.assign(8, 0); }
std::uint32_t address32(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { std::abort(); }
}
namespace ps2::gs::gpu::tiles {
void configure(int, int) {}
void cancel(Job *) { std::abort(); }
std::size_t backlog() { std::abort(); }
}
namespace ps2::gs::gpu::stat {
void init() {}
}
namespace ps2::gs::gpu::hw {
bool scene_init(Context &) { return true; }
void scene_extent(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) {}
bool scene_unclipped_visible(const std::uint32_t *, const std::uint32_t *, int) { return false; }
void scene_reset() {}
}
namespace at1::hd {
// No decoder or worker is started by this startup fixture.
class Consumer::Worker {};
Consumer::Consumer(Locate locate, std::size_t budget) : locate_(std::move(locate)), budget_(budget) {}
Consumer::~Consumer() = default;
void Consumer::enable_original_tracking(bool) {}
void Consumer::configure(const std::string &, const std::string &, const std::string &, UserHdLoading) {
    if (fake::init_failure == "hd") throw std::runtime_error("injected texture configuration error");
}
}
extern "C" {
WGPUInstance wgpuCreateInstance(const WGPUInstanceDescriptor *d) {
    using namespace fake;
    check(d && d->nextInChain, "missing instance extras");
    const auto *extras = reinterpret_cast<const WGPUInstanceExtras *>(d->nextInChain);
    check(extras->chain.sType == static_cast<WGPUSType>(WGPUSType_InstanceExtras), "wrong extras ABI");
    mask = extras->backends; attempts.push_back(mask);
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
    check(o->forceFallbackAdapter == (std::getenv("PS2_GPU_FALLBACK") != nullptr), "fallback selector changed");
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
    check(d->uncapturedErrorCallbackInfo.callback == ps2::gs::gpu::on_error, "fatal error callback lost");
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
WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice, const WGPUShaderModuleDescriptor *) {
    return fake::init_failure == "module" ? nullptr : reinterpret_cast<WGPUShaderModule>(10);
}
WGPUShaderModule wgpuDeviceCreateShaderModuleTrusted(WGPUDevice device, const WGPUShaderModuleDescriptor *d, WGPUShaderRuntimeChecks) {
    return wgpuDeviceCreateShaderModule(device, d);
}
WGPUBindGroupLayout wgpuDeviceCreateBindGroupLayout(WGPUDevice, const WGPUBindGroupLayoutDescriptor *) { return reinterpret_cast<WGPUBindGroupLayout>(11); }
WGPUPipelineLayout wgpuDeviceCreatePipelineLayout(WGPUDevice, const WGPUPipelineLayoutDescriptor *) { return reinterpret_cast<WGPUPipelineLayout>(12); }
WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice, const WGPURenderPipelineDescriptor *) { return reinterpret_cast<WGPURenderPipeline>(13); }
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *) {
    ++fake::buffers_created;
    return fake::init_failure == "buffer" ? nullptr : reinterpret_cast<WGPUBuffer>(14);
}
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice, const WGPUBindGroupDescriptor *) { return reinterpret_cast<WGPUBindGroup>(15); }
void wgpuBindGroupLayoutRelease(WGPUBindGroupLayout) {}
void wgpuBindGroupRelease(WGPUBindGroup) {}
void wgpuPipelineLayoutRelease(WGPUPipelineLayout) {}
void wgpuBufferRelease(WGPUBuffer) { std::abort(); }
void wgpuDevicePushErrorScope(WGPUDevice, WGPUErrorFilter f) {
    fake::shader_scopes.push_back(f);
}
WGPUFuture wgpuDevicePopErrorScope(WGPUDevice, WGPUPopErrorScopeCallbackInfo callback) {
    fake::check(!fake::shader_scopes.empty(), "error scopes unbalanced");
    const auto filter = fake::shader_scopes.back();
    fake::shader_scopes.pop_back();
    auto error = fake::shader_error.load();
    if ((filter == WGPUErrorFilter_Validation && error == WGPUErrorType_Validation) ||
        (filter == WGPUErrorFilter_OutOfMemory && error == WGPUErrorType_OutOfMemory)) {
        fake::shader_error = WGPUErrorType_NoError;
        callback.callback(WGPUPopErrorScopeStatus_Success, error, {"scoped mip failure with non-null handle", WGPU_STRLEN},
                          callback.userdata1, callback.userdata2);
    } else {
        callback.callback(WGPUPopErrorScopeStatus_Success, WGPUErrorType_NoError, WGPU_STRING_VIEW_INIT,
                          callback.userdata1, callback.userdata2);
    }
    return WGPUFuture{};
}
void wgpuComputePipelineRelease(WGPUComputePipeline p) {
    fake::check(p != nullptr, "released a null pipeline");
    ++fake::pipeline_releases;
}
WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice, const WGPUComputePipelineDescriptor *d) {
    bool mip = false;
    for (std::size_t i = 0; i < d->compute.constantCount; ++i) {
        const auto key = d->compute.constants[i].key;
        if (std::string_view(key.data, key.length == WGPU_STRLEN ? std::strlen(key.data) : key.length) == "HAS_MIP")
            mip = d->compute.constants[i].value != 0;
    }
    if (mip) {
        fake::mip_started = 1;
        if (fake::init_failure == "pipeline")
            while (!fake::primary_failed.load()) std::this_thread::yield();
        fake::mip_finished = 1;
        if (fake::init_failure == "mip-null") return nullptr;
        if (fake::init_failure == "mip-validation" || fake::init_failure == "mip-oom") {
            const bool oom = fake::init_failure == "mip-oom";
            const auto filter = oom ? WGPUErrorFilter_OutOfMemory : WGPUErrorFilter_Validation;
            const auto type = oom ? WGPUErrorType_OutOfMemory : WGPUErrorType_Validation;
            if (std::find(fake::shader_scopes.begin(), fake::shader_scopes.end(), filter) == fake::shader_scopes.end())
                ps2::gs::gpu::on_error(nullptr, type, {"unscoped mip error", WGPU_STRLEN}, nullptr, nullptr);
            fake::shader_error = type;
        }
    } else {
        ++fake::plain_pipelines;
        if (fake::init_failure == "pipeline") {
            while (!fake::mip_started.load()) std::this_thread::yield();
            fake::primary_failed = true;
            return nullptr;
        }
    }
    return reinterpret_cast<WGPUComputePipeline>(16);
}
void wgpuShaderModuleRelease(WGPUShaderModule) { ++fake::module_releases; }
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
                const bool no_mip = fake::init_failure == "success-no-mip";
                if (no_mip) setenv("PS2_MIPMAP", "0", 1);
                bool ready = false;
                std::string failure;
                try { ready = init(Mode::primary, &fake::target); }
                catch (const std::runtime_error &e) { failure = e.what(); }
                const bool caught = !failure.empty();
                const bool expected_ready = fake::init_failure == "success" || no_mip ||
                                            fake::init_failure == "allowed-scene-boundary";
                check(ready == expected_ready, "production initialization failure did not reach its caller");
                check(!g_initializing, "startup owner flag survived return/unwind");
                check((g_mode == Mode::primary) == ready && (g_current_mode == Mode::primary) == ready,
                      "partial renderer was published as ready");
                check(!post::g_state, "initialization started the renderer submit worker");
                check(fake::shader_scopes.empty(), "shader startup left active error scopes");
                check(fake::shader_error == WGPUErrorType_NoError, "shader startup lost a scoped error");
                if (expected_ready) {
                    check(!caught && fake::plain_pipelines == kPipelines, "successful startup skipped required shaders");
                    check((g_raster_mip != nullptr) == !no_mip && fake::module_releases == 1 &&
                          fake::mip_finished == int(!no_mip), "ready renderer lacks required shader or released its module early");
                    check(fake::pipeline_releases == 0, "ready renderer lost compiled pipeline ownership");
                } else {
                    check(!g_raster_mip, "failed shader startup published a mip pipeline");
                    if (fake::init_failure == "pipeline")
                        check(caught && fake::mip_started == 1 && fake::mip_finished == 1 && fake::module_releases == 1 &&
                              fake::pipeline_releases == 1, "plain failure did not join/release concurrent mip compilation");
                    else if (fake::init_failure.starts_with("mip-")) {
                        const bool null_handle = fake::init_failure == "mip-null";
                        check(caught && failure.find("shader compilation failed") != std::string::npos &&
                              fake::mip_started == 1 && fake::mip_finished == 1 && fake::module_releases == 1,
                              "mip failure bypassed startup caller or freed the module early");
                        check(fake::pipeline_releases == kPipelines + int(!null_handle),
                              "failed shader compilation retained partial/error pipelines");
                    }
                    else if (fake::init_failure == "module" || fake::init_failure == "buffer" || fake::init_failure == "hd")
                        check(caught && fake::module_releases == 0 && !fake::mip_started, "early exception started shader work");
                    else
                        check(!caught && fake::buffers_created == 0, "early refusal allocated renderer resources");
                }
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
                attach_surface(fake::target);
            } else if (which == "software-only") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                fake::software_all = true;
                returned = !select_backend(true);
            } else if (which == "mip-missing") {
                g_raster_mip = nullptr;
                pipeline_of({kRaster, 1, 1, 0, true});
            } else if (which == "uncaptured-error") {
                on_error(nullptr, WGPUErrorType_Validation, {"injected validation error", WGPU_STRLEN}, nullptr, nullptr);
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
        fake::reset(); fake::software_vulkan = true;
        check(select_backend(true) && fake::attempts.size() == 2 && g_dx12_compiler, "software Vulkan beat real DX12");
        fake::reset(); fake::software_all = true;
        check(select_backend(true) && fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_Vulkan, WGPUInstanceBackend_DX12, WGPUInstanceBackend_Vulkan}, "software second round changed");
        fake::reset(); fake::fail_mask = WGPUInstanceBackend_Vulkan | WGPUInstanceBackend_DX12;
        check(!select_backend(true) && fake::attempts.size() == 4, "default failure boundedness");
        fake::reset(); setenv("PS2_GPU_BACKEND", "D3D12", 1);
        check(select_backend(true) && fake::attempts == std::vector<std::uint32_t>{WGPUInstanceBackend_DX12}, "forced DX12 override");
        fake::reset(); fake::software_all = true;
        setenv("PS2_GPU_BACKEND", "VULKAN", 1); setenv("PS2_GPU_LOW_POWER", "1", 1); setenv("PS2_GPU_FALLBACK", "1", 1);
        check(select_backend(true) && fake::attempts.size() == 1, "forced Vulkan override");
        for (int stage : {1, 2, 3, 4, 5, 6, 7}) {
            fake::reset(); fake::fail_stage = stage;
            check(!open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", false, {}), "injected failure ignored");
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
            check(!open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", false, {}, &fake::target), "surface startup failure ignored");
            check(!g_instance && !g_adapter && !g_device && !g_surface && !fake::live_surface, "surface startup failure left live state");
            check(fake::instances_released == (stage == 1 ? 0 : 1), "surface-aware instance cleanup");
            check(fake::surfaces_released == (stage == 1 || stage == 8 ? 0 : 1), "surface-aware surface cleanup");
            check(fake::adapters_released == (stage == 1 || stage == 2 || stage == 8 ? 0 : 1), "surface-aware adapter cleanup");
            check(fake::devices_released == (stage == 6 ? 1 : 0), "surface-aware device cleanup");
            check(fake::caps_freed == fake::caps_queried, "failure capabilities allocation leaked");
        }
        for (bool timestamp : {false, true}) for (bool dual : {false, true}) {
            fake::reset(); fake::timestamp = timestamp; fake::dual = dual;
            check(open_backend(WGPUInstanceBackend_Vulkan, "Vulkan", false, {}), "feature combination failed");
        }
        g_pipelines[kRaster] = reinterpret_cast<WGPUComputePipeline>(4);
        g_raster_mip = reinterpret_cast<WGPUComputePipeline>(5);
        check(pipeline_of({kRaster, 1, 1, 0, false}) == g_pipelines[kRaster], "plain draw changed");
        check(pipeline_of({kRaster, 1, 1, 0, true}) == g_raster_mip, "mip draw lost quality");
        std::printf("shader startup CPU: PASS (%d assertions; fake C API only)\n", fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "shader startup CPU: FAIL: %s\n", e.what()); return 1;
    }
}
