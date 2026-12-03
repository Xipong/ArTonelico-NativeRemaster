// CPU-only: actual production GPU initialization with a fake HAL entrypoints.
// Linker GC discards the game and draw paths. No GPU/SDK library.
#include "shader_startup_gpu.inc"
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <stdexcept>

namespace fake {
std::atomic<int> checks{0};
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
At1HalContext instance = reinterpret_cast<At1HalContext>(1);
At1HalAdapter adapter = reinterpret_cast<At1HalAdapter>(2);
At1HalDevice device = reinterpret_cast<At1HalDevice>(3);
At1HalSurface surface = reinterpret_cast<At1HalSurface>(4);
At1HalTexture blit_dummy = reinterpret_cast<At1HalTexture>(30);
At1HalTextureView blit_dummy_view = reinterpret_cast<At1HalTextureView>(31);
ps2::renderer::gpu::SurfaceTarget target{ps2::renderer::gpu::SurfaceTarget::X11, reinterpret_cast<void *>(5), 6, nullptr, 1920, 1080};
std::uint32_t incompatible_mask = 0, empty_caps_mask = 0;
int surfaces_created = 0, surfaces_released = 0, caps_queried = 0, caps_freed = 0, devices_requested = 0;
bool expect_surface = false, live_surface = false, caps_validated = false;
std::vector<std::uint32_t> device_attempts;
std::vector<std::string> cleanup;
At1HalBackendType backend = At1HalBackendType_Vulkan;
std::uint32_t mask = 0, fail_mask = 0;
int fail_stage = 0, instances_released = 0, adapters_released = 0, devices_released = 0, infos_freed = 0;
int instances_created = 0, adapters_created = 0, devices_created = 0;
bool software_vulkan = false, software_all = false, timestamp = true, dual = true;
std::string init_failure;
std::map<At1HalShaderModule,unsigned> module_refs;
int buffers_created = 0;
std::mutex shader_mutex;
std::condition_variable shader_ready;
int shader_in_flight = 0;
bool hold_shaders = false, allow_shader_finish = true;
struct Pipeline { bool released{}, compute{}; };
struct AutomaticLayout { bool released{}; };
// The fake driver outlives application static owners, just as the loaded
// graphics library does; their destructors still release through this API.
auto &pipelines=*new std::deque<Pipeline>;
auto &automatic_layouts=*new std::deque<AutomaticLayout>;
auto live_pipelines() {
    return std::ranges::count_if(pipelines, [&](const auto &p) { return !p.released; });
}
void release_pipeline(void *handle) {
    std::lock_guard lock(shader_mutex);
    const auto it=std::ranges::find_if(pipelines,[&](const auto &p) { return &p==handle; });
    check(it!=pipelines.end() && !it->released,"unknown or already released pipeline");
    it->released=true;
}
void no_device_leaks() {
    check(instances_created==instances_released && adapters_created==adapters_released &&
          devices_created==devices_released && surfaces_created==surfaces_released &&
          caps_queried==caps_freed,"failed backend retained acquired resources");
}
int texture_configs = 0, locale_prepares = 0;
std::atomic<bool> compiling{false};
int authored_starts = 0, authored_resets = 0;
bool authored_available=false;
At1HalDeviceLostCallbackInfo lost_callback=AT1_HAL_DEVICE_LOST_CALLBACK_INFO_INIT;
std::vector<std::uint64_t> buffer_sizes;
std::vector<bool> buffer_live;
std::uint32_t scene_grid = 0;
std::array<std::uint32_t, 2> scene_target{};
std::vector<std::uint32_t> attempts;
void limits(At1HalLimits *v) {
    *v = AT1_HAL_LIMITS_INIT;
    v->maxStorageBufferBindingSize = 512ull << 20;
    v->maxBufferSize = 1ull << 30;
    v->maxTextureDimension2D = 16384;
}
std::string_view text(At1HalStringView v) {
    return {v.data, v.length == AT1_HAL_STRLEN ? std::strlen(v.data) : v.length};
}
void check_module(At1HalDevice d, At1HalShaderModule module) {
    check(d==device && module_refs[module]>0,"pipeline compilation used an unavailable device or shader module");
}
void reset() {
    using namespace ps2::renderer::gpu;
    // The persistent capture owner must retire through the still-live fake
    // driver before this fixture replaces its resource tables.
    g_capture_readback.reset();
    g_instance = nullptr; g_adapter = nullptr; g_device = nullptr; g_surface = nullptr;
    g_surface_target = {};
    g_blit = nullptr; g_mode = Mode::off;
    g_overlay = {};
    incompatible_mask = empty_caps_mask = 0;
    surfaces_created = surfaces_released = caps_queried = caps_freed = devices_requested = 0;
    expect_surface = live_surface = caps_validated = false;
    device_attempts.clear(); cleanup.clear();
    g_dx12_compiler = nullptr;
    attempts.clear(); fail_mask = 0; fail_stage = 0;
    software_vulkan = software_all = false; timestamp = dual = true;
    init_failure.clear(); buffers_created = 0;
    shader_in_flight=0;hold_shaders=false;allow_shader_finish=true;
    pipelines.clear();automatic_layouts.clear();module_refs.clear();g_device_lost=false;
    texture_configs = locale_prepares = 0;
    compiling = false;
    setenv("PS2_AT1_TEXTURE_LOCALE_ROOT", "test-locale", 1);
    authored_starts = authored_resets = 0;authored_available=false;
    buffer_sizes.clear();buffer_live.clear();scene_grid = 0; scene_target = {};
    instances_created=adapters_created=devices_created=0;
    instances_released = adapters_released = devices_released = infos_freed = 0;
    unsetenv("PS2_GPU_BACKEND"); unsetenv("AT1_TEST_SOFTWARE_ADAPTER"); unsetenv("PS2_GPU_LOW_POWER");
    unsetenv("PS2_PRESENT_MODE"); unsetenv("PS2_FRAME_LATENCY");
    unsetenv("PS2_RENDER_PERCENT"); unsetenv("PS2_SCALE");
    unsetenv("AT1_FAKE_DXC");
}
void capture_prepared() {
    using namespace ps2::renderer::gpu;
    check(std::ranges::count_if(automatic_layouts,[](const auto &layout){return !layout.released;})==1,
          "startup did not retain the capture pipeline layout");
    const auto pipeline_count=pipelines.size(),layout_count=automatic_layouts.size();
    const auto buffer_count=buffers_created;
    g_capture_readback.prepare(g_device);
    check(pipelines.size()==pipeline_count && automatic_layouts.size()==layout_count &&
          buffers_created==buffer_count,"prepared capture workspace recompiled or reallocated on reuse");
}
void release_capture() {
    ps2::renderer::gpu::g_capture_readback.reset();
    check(std::ranges::all_of(automatic_layouts,[](const auto &layout){return layout.released;}),
          "capture owner retained an automatic pipeline layout after reset");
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
const char kNativeCanvasShader[] = "fake native canvas WGSL";
const char kWindowUiShader[] = "fake window UI WGSL";
namespace at1::wgpu_scene {
ScenePlayback::~ScenePlayback() = default;
void MotionPresenter::reset() noexcept { std::abort(); } // no presenter can be live during this test
}
namespace ps2::renderer::gpu::hw {
bool scene_init(Context &ctx) {
    fake::check(ctx.canvas_shader==kNativeCanvasShader,"scene startup did not receive native canvas program");
    fake::check_module(ctx.device,ctx.startup_canvas_module);
    auto descriptor=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    descriptor.compute.module=ctx.startup_canvas_module;
    descriptor.compute.entryPoint={"canvas",AT1_HAL_STRLEN};
    const auto pipeline=at1HalDeviceCreateComputePipeline(ctx.device,&descriptor);
    if (!pipeline) return false;
    at1HalComputePipelineRelease(pipeline);
    fake::scene_grid=ctx.scale;return true;
}
bool authored_scene_init(At1HalDevice device,At1HalQueue queue) {
    fake::check(device==fake::device && queue,"material startup has no usable device or queue");
    fake::check(!ps2::renderer::authored_scene::wide_geometry_owner.load(),
                "renderer admission published before required material setup completed");
    ++fake::authored_starts;
    return fake::authored_available=fake::init_failure!="authored-material";
}
void authored_scene_device_reset() { ++fake::authored_resets;fake::authored_available=false; }
void scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t, std::uint32_t, bool) { fake::scene_target = {w, h}; }
void scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t lw, std::uint32_t lh, bool wide, float) {
    scene_extent(w,h,lw,lh,wide);
}
bool scene_unclipped_visible(const std::uint32_t *, const std::uint32_t *, int, const char **reason) {
    if (reason) *reason = "fixture";
    return false;
}
void scene_audit_wide_refusal(WideRefusal, const char *, std::uint64_t, std::uint32_t,
                              const SceneSurfaceBinding &) { fake::check(false,"unexpected wide audit in shader startup"); }
void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &) {}
void scene_surface_binding(const SceneSurfaceBinding &) {}
void scene_surface_owner(std::uint64_t,std::weak_ptr<const void>) {}
std::vector<SceneSurfaceBinding> scene_surface_bindings() {return {};}
void scene_reset(bool) { std::abort(); }
void scene_motion_capture(bool enabled) noexcept { if (enabled) std::abort(); }
}
namespace at1::hd {
// No decoder or worker is started by this startup fixture.
class Consumer::Worker {};
Consumer::Consumer() : Consumer(default_budget, 0) {}
Consumer::Consumer(std::size_t budget, std::size_t cap)
    : budget_(budget), locale_cap_(cap) {}
Consumer::~Consumer() = default;
void Consumer::reset() {}
void Consumer::configure(const std::string &, const std::string &, const std::string &, UserHdLoading) {
    if (fake::init_failure == "hd") throw std::runtime_error("injected texture configuration error");
    ++fake::texture_configs;
}
void Consumer::prepare_localization() {
    fake::check(fake::texture_configs>0 && fake::expect_surface,
                "locale working set prepared without a configured window startup");
    ++fake::locale_prepares;
}
}
extern "C" {
void at1HalSetLogCallback(At1HalLogCallback,void *) {}
void at1HalSetLogLevel(At1HalLogLevel) {}
At1HalContext at1HalCreateContext(const At1HalContextDescriptor *d) {
    using namespace fake;
    check(d, "missing instance descriptor");
    mask = d->backends; attempts.push_back(mask);
    if (init_failure == "dxc-default")
        check(mask == At1HalInstanceBackend_DX12 && d->dx12ShaderCompiler == At1HalDx12Compiler_Dxc &&
              text(d->dxcPath) == "fake-dxcompiler.dll", "DX12 startup did not request the discovered DXC");
    check(!live_surface, "next instance created before failed surface release");
    caps_validated = false;
    backend = mask == At1HalInstanceBackend_DX12 ? At1HalBackendType_D3D12 : At1HalBackendType_Vulkan;
    if(fail_stage==1)return nullptr;
    ++instances_created;return instance;
}
At1HalSurface at1HalCreateSurface(At1HalContext i, const At1HalSurfaceDescriptor *d) {
    using namespace fake;
    check(i == instance && d, "surface not created from current instance");
    check(!live_surface, "duplicate native surface creation");
    check(d->kind == At1HalNativeSurfaceKind_Xlib && d->display == target.display && d->window == target.window,
          "actual native target lost at surface creation");
    if (fail_stage == 8) return nullptr;
    ++surfaces_created; live_surface = true;
    return surface;
}
At1HalStatus at1HalSurfaceGetCapabilities(At1HalSurface s, At1HalAdapter a, At1HalSurfaceCapabilities *c) {
    using namespace fake;
    check(s == surface && a == adapter && live_surface, "capabilities queried on wrong surface/adapter");
    ++caps_queried;
    static At1HalTextureFormat formats[] = {At1HalTextureFormat_BGRA8UnormSrgb, At1HalTextureFormat_BGRA8Unorm};
    static At1HalPresentMode modes[] = {At1HalPresentMode_Fifo, At1HalPresentMode_Immediate, At1HalPresentMode_Mailbox};
    c->formatCount = fail_stage == 10 || (empty_caps_mask & mask) ? 0 : std::size(formats);
    c->formats = formats;
    c->presentModeCount = fail_stage == 11 ? 0 : std::size(modes);
    c->presentModes = modes;
    c->usages = fail_stage == 12 ? At1HalTextureUsage_None : At1HalTextureUsage_RenderAttachment;
    caps_validated = fail_stage != 9 && c->formatCount && c->presentModeCount && c->usages;
    return fail_stage == 9 ? At1HalStatus_Error : At1HalStatus_Success;
}
void at1HalSurfaceCapabilitiesFreeMembers(At1HalSurfaceCapabilities) { ++fake::caps_freed; }
void at1HalSurfaceRelease(At1HalSurface s) {
    fake::check(s == fake::surface && fake::live_surface, "surface released twice/wrong handle");
    ++fake::surfaces_released; fake::live_surface = false; fake::cleanup.push_back("surface");
}
At1HalAdapter at1HalSelectAdapter(At1HalContext, const At1HalAdapterOptions *o) {
    using namespace fake;
    check(o->forceFallbackAdapter == (!expect_surface && std::getenv("AT1_TEST_SOFTWARE_ADAPTER") != nullptr), "fallback selector changed");
    check(o->powerPreference == (std::getenv("PS2_GPU_LOW_POWER") ? At1HalPowerPreference_LowPower : At1HalPowerPreference_HighPerformance), "power selector changed");
    check(o->compatibleSurface == (expect_surface ? surface : nullptr), "adapter did not select against actual surface/headless changed");
    check(!expect_surface || live_surface, "adapter selection preceded surface creation");
    const bool fail = fail_stage == 2 || (fail_mask & mask) || (o->compatibleSurface && (incompatible_mask & mask));
    if(!fail)++adapters_created;
    return fail ? nullptr : adapter;
}
At1HalStatus at1HalAdapterGetInfo(At1HalAdapter, At1HalAdapterInfo *i) {
    using namespace fake;
    if (fail_stage == 3) return At1HalStatus_Error;
    i->backendType = fail_stage == 7 ? At1HalBackendType_Metal : backend;
    i->adapterType = software_all || (software_vulkan && backend == At1HalBackendType_Vulkan) ? At1HalAdapterType_CPU : At1HalAdapterType_DiscreteGPU;
    i->vendorID = 0x1234;
    i->device = {"fake GPU", 8}; i->description = {"CPU-only fixture", 16};
    return At1HalStatus_Success;
}
void at1HalAdapterInfoFreeMembers(At1HalAdapterInfo) { ++fake::infos_freed; }
At1HalStatus at1HalAdapterGetLimits(At1HalAdapter, At1HalLimits *l) {
    fake::limits(l); return fake::fail_stage == 4 ? At1HalStatus_Error : At1HalStatus_Success;
}
At1HalBool at1HalAdapterHasFeature(At1HalAdapter, At1HalFeatureName f) {
    return (f == At1HalFeatureName_TimestampQuery || f == At1HalFeatureName_TimestampQueryInsideEncoders) ? fake::timestamp : f == At1HalFeatureName_DualSourceBlending ? fake::dual : false;
}
At1HalDevice at1HalOpenDevice(At1HalAdapter, const At1HalDeviceDescriptor *d) {
    using namespace fake;
    ++devices_requested; device_attempts.push_back(mask);
    check(!expect_surface || (live_surface && caps_validated), "device created before surface compatibility was established");
    At1HalLimits supported;limits(&supported);
    if(d->requiredLimits) {
        const auto &requested=*d->requiredLimits;
        check(requested.maxStorageBufferBindingSize==AT1_HAL_LIMIT_U64_UNDEFINED || requested.maxStorageBufferBindingSize<=supported.maxStorageBufferBindingSize,
              "requested unavailable storage capacity");
        check(requested.maxBufferSize==AT1_HAL_LIMIT_U64_UNDEFINED || requested.maxBufferSize<=supported.maxBufferSize,
              "requested unavailable buffer capacity");
        check(requested.maxTextureDimension2D==AT1_HAL_LIMIT_U32_UNDEFINED || requested.maxTextureDimension2D<=supported.maxTextureDimension2D,
              "requested unavailable texture extent");
    }
    for(std::size_t n=0;n<d->requiredFeatureCount;++n)
        check(at1HalAdapterHasFeature(adapter,d->requiredFeatures[n]),"requested an unsupported device feature");
    lost_callback=d->deviceLostCallbackInfo;
    check(lost_callback.callback!=nullptr,"device has no loss callback");
    const auto &uncaptured = d->uncapturedErrorCallbackInfo;
    check(uncaptured.callback!=nullptr,"device has no uncaptured error handler");
    if (init_failure == "uncaptured-error")
        uncaptured.callback(&device, At1HalErrorType_Validation, {"injected validation error", AT1_HAL_STRLEN},
                            uncaptured.userdata1);
    if(fail_stage!=5)++devices_created;
    return fail_stage == 5 ? nullptr : device;
}
At1HalStatus at1HalDeviceGetLimits(At1HalDevice, At1HalLimits *l) {
    fake::limits(l);
    if (fake::init_failure == "capacity") l->maxStorageBufferBindingSize = 1;
    if (fake::init_failure.ends_with("-scene-boundary")) {
        l->maxStorageBufferBindingSize = 128ull << 20;
        l->maxBufferSize = 256ull << 20;
        l->maxTextureDimension2D = 8192;
    }
    return fake::fail_stage == 6 ? At1HalStatus_Error : At1HalStatus_Success;
}
void at1HalContextRelease(At1HalContext) {
    fake::check(!fake::live_surface, "instance released before its surface");
    ++fake::instances_released; fake::cleanup.push_back("instance");
}
void at1HalAdapterRelease(At1HalAdapter) { ++fake::adapters_released; fake::cleanup.push_back("adapter"); }
void at1HalDeviceRelease(At1HalDevice) { ++fake::devices_released; fake::cleanup.push_back("device"); }
// Attach runs the real surface reuse, configuration and blit descriptor path;
// these fake C calls perform no shader compilation and create no GPU resources.
void at1HalSurfaceConfigure(At1HalSurface s, const At1HalSurfaceConfiguration *c) {
    using namespace fake;
    check(s == surface && live_surface && c->device == device, "configured wrong surface/device");
    check(c->width == target.width && c->height == target.height, "drawable dimensions changed");
    check((c->format==At1HalTextureFormat_BGRA8Unorm || c->format==At1HalTextureFormat_BGRA8UnormSrgb) &&
          (c->presentMode==At1HalPresentMode_Fifo || c->presentMode==At1HalPresentMode_Immediate || c->presentMode==At1HalPresentMode_Mailbox),
          "surface configured with an unsupported format or presentation mode");
}
At1HalShaderModule at1HalCompileShader(At1HalDevice, const At1HalShaderModuleDescriptor *d) {
    if(fake::init_failure=="module")return nullptr;
    auto result=reinterpret_cast<At1HalShaderModule>(10);
    fake::check(d->code.data && d->code.length,"shader input missing");
    std::lock_guard lock(fake::shader_mutex);++fake::module_refs[result];return result;
}
At1HalShaderModule at1HalCompileTrustedShader(At1HalDevice device, const At1HalShaderModuleDescriptor *d, At1HalShaderRuntimeChecks) {
    return at1HalCompileShader(device, d);
}
At1HalBindGroupLayout at1HalDeviceCreateBindGroupLayout(At1HalDevice, const At1HalBindGroupLayoutDescriptor *) { return reinterpret_cast<At1HalBindGroupLayout>(11); }
At1HalPipelineLayout at1HalDeviceCreatePipelineLayout(At1HalDevice, const At1HalPipelineLayoutDescriptor *) { return reinterpret_cast<At1HalPipelineLayout>(12); }
At1HalRenderPipeline at1HalDeviceCreateRenderPipeline(At1HalDevice device, const At1HalRenderPipelineDescriptor *d) {
    std::lock_guard lock(fake::shader_mutex);
    fake::check_module(device,d->vertex.module);
    fake::pipelines.push_back({false});
    return reinterpret_cast<At1HalRenderPipeline>(&fake::pipelines.back());
}
void at1HalRenderPipelineRelease(At1HalRenderPipeline p) { fake::release_pipeline(p); }
At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice, const At1HalBufferDescriptor *d) {
    ++fake::buffers_created;
    fake::buffer_sizes.push_back(d->size);
    fake::buffer_live.push_back(fake::init_failure!="buffer");
    return fake::init_failure == "buffer" ? nullptr : reinterpret_cast<At1HalBuffer>(fake::buffers_created);
}
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice device, const At1HalTextureDescriptor *d) {
    fake::check(device==fake::device && d->size.width && d->size.height && d->size.depthOrArrayLayers,
                "invalid startup texture request");
    return fake::blit_dummy;
}
At1HalTextureView at1HalTextureCreateView(At1HalTexture texture, const At1HalTextureViewDescriptor *) {
    fake::check(texture == fake::blit_dummy, "unexpected startup texture view");
    return fake::blit_dummy_view;
}
At1HalBindGroup at1HalDeviceCreateBindGroup(At1HalDevice, const At1HalBindGroupDescriptor *) { return reinterpret_cast<At1HalBindGroup>(15); }
At1HalBindGroupLayout at1HalComputePipelineGetBindGroupLayout(At1HalComputePipeline pipeline, std::uint32_t group) {
    std::lock_guard lock(fake::shader_mutex);
    const auto found=std::ranges::find_if(fake::pipelines,[&](const auto &entry){return &entry==reinterpret_cast<void *>(pipeline);});
    fake::check(found!=fake::pipelines.end() && !found->released && found->compute && group==0,
                "automatic layout requested from an unavailable compute pipeline or group");
    fake::automatic_layouts.push_back({});
    return reinterpret_cast<At1HalBindGroupLayout>(&fake::automatic_layouts.back());
}
void at1HalBindGroupLayoutRelease(At1HalBindGroupLayout layout) {
    if(layout==reinterpret_cast<At1HalBindGroupLayout>(11))return; // explicit startup layouts
    const auto found=std::ranges::find_if(fake::automatic_layouts,[&](const auto &entry){return &entry==reinterpret_cast<void *>(layout);});
    fake::check(found!=fake::automatic_layouts.end() && !found->released,"unknown or already released automatic layout");
    found->released=true;
}
void at1HalBindGroupRelease(At1HalBindGroup) {}
void at1HalPipelineLayoutRelease(At1HalPipelineLayout) {}
void at1HalBufferRelease(At1HalBuffer buffer) {
    const auto index=reinterpret_cast<std::uintptr_t>(buffer)-1;
    fake::check(index<fake::buffer_live.size() && fake::buffer_live[index],"unknown or released buffer");
    fake::buffer_live[index]=false;
}
// Sanitizer metadata can retain the optional render worker, but startup must never encode.
void at1HalSurfaceGetCurrentTexture(At1HalSurface, At1HalBool, At1HalSurfaceTexture *) { std::abort(); }
At1HalCommandBuffer at1HalEncoderFinish(At1HalEncoder, const At1HalCommandBufferDescriptor *) { std::abort(); }
void at1HalEncoderRelease(At1HalEncoder) { std::abort(); }
void at1HalCommandBufferRelease(At1HalCommandBuffer) { std::abort(); }
// GCC's sanitizer build retains DenseEffectTarget's destructor via shared_ptr
// metadata even though this startup fixture never allocates one.
void at1HalTextureViewRelease(At1HalTextureView view) { fake::check(view == fake::blit_dummy_view,"unexpected startup view release"); }
void at1HalTextureRelease(At1HalTexture texture) { fake::check(texture == fake::blit_dummy,"unexpected startup texture release"); }
void at1HalComputePipelineRelease(At1HalComputePipeline p) { fake::release_pipeline(p); }
At1HalComputePipeline at1HalDeviceCreateComputePipeline(At1HalDevice device, const At1HalComputePipelineDescriptor *d) {
    using namespace fake;
    std::unique_lock lock(shader_mutex);
    check_module(device,d->compute.module);
    ++shader_in_flight;compiling=true;shader_ready.notify_all();
    if(hold_shaders)shader_ready.wait(lock,[]{return allow_shader_finish;});
    --shader_in_flight;
    if(init_failure=="canvas-null" && text(d->compute.entryPoint)=="canvas")return nullptr;
    pipelines.push_back({false,true});
    return reinterpret_cast<At1HalComputePipeline>(&pipelines.back());
}
void at1HalShaderModuleRelease(At1HalShaderModule module) {
    std::lock_guard lock(fake::shader_mutex);
    fake::check(fake::shader_in_flight==0,"shader module released while compilation still uses it");
    auto &refs=fake::module_refs[module];
    fake::check(refs>0,"unknown or already released shader module");--refs;
}
At1HalQueue at1HalDeviceGetQueue(At1HalDevice) { return reinterpret_cast<At1HalQueue>(17); }
At1HalQuerySet at1HalDeviceCreateQuerySet(At1HalDevice, const At1HalQuerySetDescriptor *) {
    fake::check(false, "ordinary startup allocated a GPU profiling query");
    return nullptr;
}
void at1HalQueueWriteBuffer(At1HalQueue, At1HalBuffer, std::uint64_t, const void *, std::size_t) {}
void at1HalBufferUnmap(At1HalBuffer) { std::abort(); }
const void *at1HalBufferGetConstMappedRange(At1HalBuffer, std::size_t, std::size_t) { std::abort(); }
At1HalBool at1HalDevicePoll(At1HalDevice, At1HalBool, const At1HalSubmissionIndex *) { return true; }
std::uint32_t at1HalAbiVersion() { return 1; }
float at1HalQueueGetTimestampPeriod(At1HalQueue) { return 1.0f; }
}

int main(int argc, char **argv) {
    using namespace ps2::renderer::gpu;
    using fake::check;
    // Application globals otherwise outlive the fixture's buffer tables.
    struct CaptureCleanup { ~CaptureCleanup() { g_capture_readback.reset(); } } capture_cleanup;
    try {
        fake::reset();
        if (argc == 2) {
            const std::string which = argv[1];
            if (which=="device-loss" || which=="device-loss-configure") {
                check(select_backend(true),"device loss fixture failed to open backend");
                const auto notify=[&](At1HalDeviceLostReason reason) {
                    fake::lost_callback.callback(&fake::device,reason,{"injected device loss",AT1_HAL_STRLEN},fake::lost_callback.userdata1);
                };
                notify(At1HalDeviceLostReason_CallbackCancelled);
                notify(At1HalDeviceLostReason_FailedCreation);
                check(!g_device_lost.load(),"creation cancellation retired a live device");
                std::thread driver([&] {notify(At1HalDeviceLostReason_Unknown);});driver.join();
                check(g_device_lost.load(),"driver callback lost terminal flag");
                if (which=="device-loss-configure") configure_surface();
                else require_live_device();
                throw std::runtime_error("terminal device loss returned to caller");
            }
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
                bool ready=false;
                try {ready=init(Mode::primary,windowed?&fake::target:nullptr);}
                catch (const std::runtime_error &error) {
                    check(invalid && std::string_view(error.what())=="invalid native sample density","unexpected density failure");
                }
                if (invalid) {
                    fake::release_capture();
                    check(!ready && std::ranges::none_of(fake::buffer_live,[](bool live){return live;}),
                          "invalid headless grid retained resources beyond the capture workspace");
                    return 0;
                }
                check(ready, "failed to initialize renderer for density control");
                fake::capture_prepared();
                check((fake::locale_prepares>0)==windowed,"locale readiness did not follow the windowed init boundary");
                check(fake::authored_available,"the initialized renderer has no usable material owner");
                if (windowed) {
                    const auto expected = !wide ? std::array{2398u, 1799u} :
                                          hi ? std::array{3197u, 1799u} : std::array{2557u, 1439u};
                    check(fake::scene_target == expected && fake::scene_grid == grid,
                          "native draw target did not receive fitted density on the native sample density");
                } else {
                    check(fake::scene_grid == grid && fake::scene_target == std::array{800u, 450u},
                          "headless native scene extent changed with the native sample density");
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
                bool ready=false;
                std::string failure;
                // A held driver callback must keep startup pending, whether
                // the owner compiles serially or uses any number of workers.
                const bool delayed=fake::init_failure=="success" || fake::init_failure=="canvas-null";
                fake::hold_shaders=delayed;fake::allow_shader_finish=!delayed;
                auto startup=std::async(std::launch::async,[&] {
                    try { ready=init(Mode::primary,&fake::target); }
                    catch(const std::runtime_error &e) { failure=e.what(); }
                });
                if(delayed) {
                    std::unique_lock lock(fake::shader_mutex);
                    check(fake::shader_ready.wait_for(lock,std::chrono::seconds(3),[]{return fake::compiling.load();}),
                          "startup never reached the controlled shader boundary");
                    check(startup.wait_for(std::chrono::seconds(0))!=std::future_status::ready,
                          "startup returned while required driver compilation was still pending");
                    fake::allow_shader_finish=true;fake::shader_ready.notify_all();
                }
                startup.get();
                const bool caught = !failure.empty();
                const bool expected_ready = fake::init_failure == "success" || dxc ||
                                            fake::init_failure == "allowed-scene-boundary";
                check(ready == expected_ready, "production initialization failure did not reach its caller");
                check((g_mode == Mode::primary) == ready && (g_current_mode == Mode::primary) == ready,
                      "partial renderer was published as ready");
                check(ps2::renderer::authored_scene::wide_geometry_owner.load() == ready,
                      "renderer admission callbacks did not follow startup readiness");
                if (fake::init_failure == "unavailable")
                    check(fake::locale_prepares>0, "adapter refusal did not join the localization preload");
                if (expected_ready) {
                    fake::capture_prepared();
                    check(fake::locale_prepares>0, "renderer returned before locale preload completed");
                    check(!caught && fake::shader_in_flight==0 && std::ranges::all_of(fake::module_refs,[](auto &entry){return entry.second==0;}),
                          "renderer returned with incomplete shader work or retained modules");
                    if (dxc)
                        check(g_dx12_compiler && std::string_view(g_dx12_compiler) == "DXC", "fixture did not select DXC");
                    check(fake::authored_available,"ready renderer published without usable materials");
                } else if (fake::init_failure == "authored-material") {
                    check(caught && failure=="native scene material pipeline initialization failed" &&
                          !fake::authored_available &&
                          fake::scene_target==std::array{0u,0u}, "failed authored pipeline escaped startup cleanup");
                } else {
                    if(fake::init_failure=="canvas-null") {
                        check(caught && failure=="native PC scene initialization failed" && fake::shader_in_flight==0,
                              "shader failure bypassed the caller or left compilation unfinished");
                        fake::release_capture();
                        check(fake::live_pipelines()==0 && std::ranges::all_of(fake::module_refs,[](auto &entry){return entry.second==0;}),
                              "failed startup retained a partial pipeline or shader module");
                    } else if(fake::init_failure=="module" || fake::init_failure=="buffer" || fake::init_failure=="hd")
                        check(caught,"resource initialization error did not reach the caller");
                    else {
                        fake::release_capture();
                        check(!caught && std::ranges::none_of(fake::buffer_live,[](bool live){return live;}),
                              "early refusal retained renderer resources beyond the capture workspace");
                    }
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
                fake::fail_mask = At1HalInstanceBackend_Vulkan;
                returned = !select_backend(true);
            } else if (which == "surface-unavailable" || which == "surface-empty-caps") {
                setenv("PS2_GPU_BACKEND", "vulkan", 1);
                fake::expect_surface = true;
                fake::incompatible_mask = which == "surface-unavailable" ? At1HalInstanceBackend_Vulkan : 0;
                fake::empty_caps_mask = which == "surface-empty-caps" ? At1HalInstanceBackend_Vulkan : 0;
                returned = !select_backend(true, &fake::target);
                check(fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan}, "forced incompatible API tried another backend");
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
                setenv("AT1_TEST_SOFTWARE_ADAPTER", "1", 1);
                fake::software_all = true;
                fake::expect_surface = true;
                returned = !select_backend(true, &fake::target);
                check(fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan} &&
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
        for(const char *choice:{"vulkan","VULKAN","VuLkAn","dx12","DX12","d3d12","D3D12"}) {
            fake::reset();setenv("PS2_GPU_BACKEND",choice,1);
            check(select_backend(true),"explicit backend selection failed");
            const bool vulkan=choice[0]=='v'||choice[0]=='V';
            check(fake::backend==(vulkan?At1HalBackendType_Vulkan:At1HalBackendType_D3D12),"selected backend differs from user request");
        }
        for(const char *choice:{"auto","vulakn","vulkan "," dx12","metal","0","vulkan,dx12"}) {
            fake::reset();setenv("PS2_GPU_BACKEND",choice,1);
            check(!select_backend(true) && fake::attempts.empty(),"invalid backend reached the graphics driver");
        }
        fake::reset();
        check(select_backend(true), "default selection failed");
        check(fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan}, "default entered HLSL path");
        check(g_dx12_compiler == nullptr && std::strcmp(g_shader_backend, "vulkan") == 0 && g_vendor_id == 0x1234, "selected backend identity");
        check(g_video_limits.maxStorageBufferBindingSize == 512ull << 20, "granted limits lost");
        fake::reset(); fake::fail_mask = At1HalInstanceBackend_Vulkan;
        check(select_backend(true), "DX12 fallback unavailable");
        check(fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan, At1HalInstanceBackend_DX12} && std::strcmp(g_dx12_compiler, "FXC") == 0, "fallback routing/compiler");
        check(fake::instances_created-fake::instances_released==int(g_instance!=nullptr),"failed backend retained an instance");
        fake::reset(); fake::software_vulkan = true; fake::expect_surface = true;
        setenv("AT1_TEST_SOFTWARE_ADAPTER", "1", 1);
        check(select_backend(true, &fake::target) && fake::attempts.size() == 2 && g_dx12_compiler &&
              fake::device_attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_DX12},
              "Auto must skip CPU Vulkan and select hardware DX12");
        fake::reset(); fake::software_all = true; fake::expect_surface = true;
        check(!select_backend(true, &fake::target) &&
              fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan, At1HalInstanceBackend_DX12} &&
              !g_instance && !g_device && !g_surface && fake::device_attempts.empty(),
              "CPU-only desktop must stop after both hardware candidates");
        fake::reset(); fake::fail_mask = At1HalInstanceBackend_Vulkan | At1HalInstanceBackend_DX12;
        check(!select_backend(true) && fake::attempts.size() == 2, "default failure boundedness");
        fake::reset(); setenv("PS2_GPU_BACKEND", "D3D12", 1);
        check(select_backend(true) && fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_DX12}, "forced DX12 override");
        fake::reset(); fake::software_all = true;
        setenv("PS2_GPU_BACKEND", "VULKAN", 1); setenv("PS2_GPU_LOW_POWER", "1", 1);
        check(!select_backend(true) && !g_device, "headless CPU adapter was selected implicitly");
        setenv("AT1_TEST_SOFTWARE_ADAPTER", "1", 1);
        check(select_backend(true) && fake::attempts.size() == 2 && !g_surface, "headless Vulkan CPU opt-in");
        g_mode = Mode::primary;
        check(!attach_surface(fake::target) && !fake::surfaces_created && !g_blit,
              "headless device was allowed to acquire a desktop surface");
        for (int stage : {1, 2, 3, 4, 5, 6, 7}) {
            fake::reset(); fake::fail_stage = stage;
            check(!open_backend(At1HalInstanceBackend_Vulkan, "Vulkan", {}), "injected failure ignored");
            check(!g_instance && !g_device, "failed startup left live GPU state");
            fake::no_device_leaks();
        }
        // Surface-aware selection: no device/shader work on incompatible Vulkan.
        for (bool adapter_refuses : {true, false}) {
            fake::reset(); fake::expect_surface = true;
            if (adapter_refuses) fake::incompatible_mask = At1HalInstanceBackend_Vulkan;
            else fake::empty_caps_mask = At1HalInstanceBackend_Vulkan;
            check(select_backend(true, &fake::target), "compatible DX12 fallback failed");
            check(fake::attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan, At1HalInstanceBackend_DX12}, "surface fallback order changed");
            check(fake::device_attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_DX12}, "incompatible backend created device");
            check(fake::surfaces_created-fake::surfaces_released==int(fake::live_surface) && g_surface==fake::surface,
                  "failed candidate surface not released or selected surface not retained");
            check(fake::caps_freed == fake::caps_queried, "startup capabilities allocation leaked");
            g_mode = Mode::primary;
            check(attach_surface(fake::target), "prepared surface attach failed");
            check(g_overlay.pipeline && g_overlay.layout && g_overlay.group && g_overlay.pixels &&
                  g_overlay.rect && !g_overlay.on,"surface attach left the first settings compositor cold or visible");
            check(fake::surfaces_created-fake::surfaces_released==int(fake::live_surface),"surface attachment leaked a prior resource");
            auto other = fake::target; ++other.window;
            check(!prepare_surface(other) && g_surface == fake::surface, "different target silently reused startup surface");
        }
        fake::reset(); fake::expect_surface = true;
        check(select_backend(true, &fake::target) && fake::attempts.size() == 1, "compatible Vulkan was not preferred");
        check(fake::device_attempts == std::vector<std::uint32_t>{At1HalInstanceBackend_Vulkan}, "compatible Vulkan not retained");
        fake::reset(); fake::incompatible_mask = At1HalInstanceBackend_Vulkan;
        check(select_backend(true) && fake::attempts.size() == 1 && !g_surface && fake::surfaces_created == 0 && fake::caps_queried == 0,
              "headless compute adapter incorrectly required a surface");
        // Every failed stage releases its owned instance/surface/adapter/device.
        for (int stage = 1; stage <= 12; ++stage) {
            fake::reset(); fake::fail_stage = stage; fake::expect_surface = true;
            check(!open_backend(At1HalInstanceBackend_Vulkan, "Vulkan", {}, &fake::target), "surface startup failure ignored");
            check(!g_instance && !g_adapter && !g_device && !g_surface && !fake::live_surface, "surface startup failure left live state");
            fake::no_device_leaks();
        }
        for (bool timestamp : {false, true}) for (bool dual : {false, true}) {
            fake::reset(); fake::timestamp = timestamp; fake::dual = dual;
            check(open_backend(At1HalInstanceBackend_Vulkan, "Vulkan", {}), "feature combination failed");
        }

        std::printf("shader startup CPU: PASS (%d assertions; fake C API only)\n", fake::checks.load());
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "shader startup CPU: FAIL: %s\n", e.what()); return 1;
    }
}
