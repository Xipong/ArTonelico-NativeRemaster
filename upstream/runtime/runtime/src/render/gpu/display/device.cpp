#include "state.hpp"

namespace ps2::renderer::gpu::detail {

thread_local bool g_initializing = false;

[[noreturn]] void initialization_failure(const char *message) {
    if (g_initializing) throw std::runtime_error(message);
    std::exit(EXIT_FAILURE);
}

void on_device_lost(At1VkDevice , At1VkStringView message, void *) {
    g_device_lost.store(true, std::memory_order_release);
    const auto length = message.data ? (message.length == AT1_VK_STRLEN ? std::strlen(message.data) : message.length) : 0;
    std::fprintf(stderr, "[gpu] device lost: %.*s\n", int(std::min<std::size_t>(length, 2048)), message.data ? message.data : "");
}

[[noreturn]] void exit_failed_presentation() {
    fail_lost_presentation(); // no retained source or queued native attempt survives
    // The submit worker may be the owner here. Normal exit runs its own
    // atexit drain(), which would wait forever for this same busy worker.
    session_timing::write_terminal();
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}

void require_live_device() {
    if (!g_device_lost.load(std::memory_order_acquire)) return;
    ::ps2::terminal_log::report("%s", "[gpu] terminal device loss: refusing further native GPU work (no renderer fallback)\n");
    exit_failed_presentation();
}

std::uint32_t g_scale = 1;

int g_render_percent = 0;

std::uint32_t g_sharp_2d = 1;

bool g_discrete_adapter = false;

std::uint32_t g_vendor_id = 0;

At1VkLimits g_video_limits = AT1_VK_LIMITS_INIT;

std::uint64_t g_params_size = 0;

std::uint64_t g_data_size = 0;

At1VkStringView view(const char *s) { return At1VkStringView{s, AT1_VK_STRLEN}; }

bool pass_timing_enabled() {
    static const bool enabled=[] {
        const auto *v=std::getenv("AT1_VK_PASS_TIMING");return v && std::strcmp(v,"1")==0;
    }();
    return enabled;
}

void on_error(At1VkDevice , At1VkErrorType type, At1VkStringView message, void *) {
    const auto bytes = message.data ? (message.length == AT1_VK_STRLEN ? std::strlen(message.data) : message.length) : 0;
    ::ps2::terminal_log::report("[gpu] fatal error %d: %.*s\n", static_cast<int>(type), static_cast<int>(std::min<std::size_t>(bytes, 2048)), message.data ? message.data : "");
    // The native callback can run during a queue call while the game/submit
    // threads still own their data. Neither re-enter the renderer nor run
    // process-wide atexit/destructors on those live owners.
    session_timing::write_terminal();
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}

At1VkBuffer make_buffer(std::uint64_t size, At1VkBufferUsage usage) {
    if (size > g_video_limits.maxBufferSize || ((usage & At1VkBufferUsage_Storage) && size > g_video_limits.maxStorageBufferBindingSize)) {
        std::fprintf(stderr, "[video] buffer %llu bytes exceeds device bounds (storage %llu, buffer %llu); reduce output resolution or workload\n",
                     static_cast<unsigned long long>(size), static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize));
        initialization_failure("GPU buffer exceeds device limits; reduce the output resolution");
    }
    At1VkBufferDescriptor d = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    At1VkBuffer buffer = at1VkDeviceCreateBuffer(g_device, &d);
    if (!buffer) {
        std::fprintf(stderr, "[video] GPU buffer allocation failed (%llu bytes); reduce output resolution\n", static_cast<unsigned long long>(size));
        initialization_failure("GPU buffer allocation failed; reduce the output resolution");
    }
    return buffer;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool initialized = false;

void shutdown_native(bool process_exit) noexcept;

// Startup either creates the complete native Vulkan device or releases all
// resources. Headless probes may explicitly request a CPU Vulkan adapter.

bool open_vulkan(const WindowTarget *target = nullptr) {
    const bool software_probe = !target && std::getenv("AT1_TEST_SOFTWARE_ADAPTER") != nullptr;
    if (os::env("PS2_GPU_VULKAN_LOG")=="1") {
        at1VkSetLogCallback(+[](At1VkLogLevel level,At1VkStringView message,void *) {
            if (!message.data) return;
            const auto length=message.length==AT1_VK_STRLEN ? std::strlen(message.data) : message.length;
            std::fprintf(stderr,"[vulkan] level=%u %.*s\n",unsigned(level),
                int(std::min<std::size_t>(length,4096)),message.data);
        },nullptr);
        at1VkSetLogLevel(At1VkLogLevel_Warn);
    }
    g_instance = at1VkCreateInstance(nullptr);
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] Vulkan instance creation failed\n");
        return false;
    }
    const auto give_up = [&] {
        if (g_device) at1VkDeviceRelease(g_device);
        if (g_surface) at1VkSurfaceRelease(g_surface);
        at1VkInstanceRelease(g_instance);
        g_device = nullptr;
        g_surface = nullptr;
        g_surface_target = {};
        g_instance = nullptr;
        return false;
    };
    if (target && !prepare_surface(*target)) return give_up();
    auto descriptor = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    descriptor.surface = g_surface;
    descriptor.preference = software_probe ? At1VkDevicePreference_Software :
        std::getenv("PS2_GPU_LOW_POWER") ? At1VkDevicePreference_LowPower : At1VkDevicePreference_HighPerformance;
    descriptor.uncapturedErrorCallbackInfo.callback = on_error;
    descriptor.deviceLostCallbackInfo.callback = on_device_lost;
    g_device = at1VkCreateDevice(g_instance, &descriptor);
    if (!g_device) {
        std::fprintf(stderr, "[gpu] Vulkan device creation failed\n");
        return give_up();
    }
    auto info = AT1_VK_DEVICE_INFO_INIT;
    if (at1VkDeviceGetInfo(g_device, &info) != At1VkStatus_Success) return give_up();
    g_vendor_id = info.vendorID;
    g_discrete_adapter = info.deviceType == At1VkDeviceType_DiscreteGPU;
    const bool software = info.deviceType == At1VkDeviceType_CPU;
    if (software && !software_probe) {
        std::fprintf(stderr, "[gpu] Vulkan CPU device refused (%.*s): native graphics requires a hardware GPU\n",
                     int(info.device.length), info.device.data);
        return give_up();
    }
    std::fprintf(stderr, "[gpu] Vulkan: %.*s (%.*s)%s\n", int(info.device.length), info.device.data,
                 int(info.description.length), info.description.data, software ? " (software device)" : "");
    if (g_surface && !SurfaceCapabilities{}.query()) return give_up();
    if (at1VkDeviceGetLimits(g_device, &g_video_limits) != At1VkStatus_Success) return give_up();
#ifdef _WIN32
    g_save_vulkan_pipeline_cache = target && vulkan_pipeline_cache::enable(g_device);
#endif
    return true;
}

bool init(const WindowTarget *target) {
    authored_scene::wide_geometry_owner.store(false,std::memory_order_release);
    reset_native_images();
    g_display_resources.reset();hw::scene_surface_bindings({});
    g_surface_readbacks={};
    struct Startup {
        bool completed = false;
        Startup() { g_initializing = true; }
        ~Startup() {
            g_initializing = false;
            if (!completed) shutdown_native(false);
        }
    } startup;
    int render_percent = 100;
    if (const auto requested = os::env("PS2_RENDER_PERCENT"); !requested.empty() &&
        (!native_video::render_percent(requested.c_str(), render_percent) || !render_percent)) {
        std::fprintf(stderr, "[video] PS2_RENDER_PERCENT must be 50, 75, 100, 125, 150 or 200\n");
        return false;
    }
    g_render_percent = render_percent;

    const auto locale_root = os::env("PS2_AT1_TEXTURE_LOCALE_ROOT");
    std::future<void> locale_ready;
    const auto configure_hd = [&](at1::hd::Consumer::UserHdLoading loading) {
        try {
            g_hd.configure(os::env("PS2_NATIVE_TEXTURES"), locale_root,
                           os::env("PS2_AT1_TEXTURE_FIXES_ROOT"), loading);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "[native-hd] config error: %s\n", e.what());
            throw;
        }
        // Only the preload touches the cache until it is joined. Vulkan device
        // creation can run alongside these CPU-only, bounded file reads.
        if (target && !locale_root.empty()) {
            try { locale_ready = std::async(std::launch::async, [] { g_hd.prepare_localization(); }); }
            catch (const std::system_error &) { g_hd.prepare_localization(); }
        } else if (!locale_root.empty()) {
            g_hd.prepare_localization();
        }
    };
    const bool early_locale = target && target->width && target->height && !locale_root.empty();
    if (early_locale) configure_hd(at1::hd::Consumer::UserHdLoading::background);
    if (!open_vulkan(target)) {
        std::fprintf(stderr, "[video] native PC scene could not select a %s Vulkan 1.3+ adapter\n",
            target ? "surface-compatible hardware" : "headless");
        return false;
    }
    std::fprintf(stderr, "[gpu] graphics API: Vulkan\n");
    std::fprintf(stderr, "[gpu] shader route: build-validated SPIR-V -> native Vulkan\n");
    // Namespace-owned scenes predate the dynamically loaded Vulkan layers.
    // Retire their resources before those layers' process-exit destructors.
    static const bool shutdown_registered=[] {
        return std::atexit([] { shutdown_native(true); })==0;
    }();
    if (!shutdown_registered) throw std::runtime_error("Cannot register native GPU shutdown");
    if (target && (!target->width || !target->height)) {
        std::fprintf(stderr, "[video] windowed renderer requires a nonempty initial drawable\n");
        return false;
    }
    if (target && (target->width > g_video_limits.maxTextureDimension2D || target->height > g_video_limits.maxTextureDimension2D)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u exceeds granted maxTextureDimension2D=%u; choose a smaller client size/desktop mode\n",
                     target->width, target->height, g_video_limits.maxTextureDimension2D);
        return false;
    }
    g_live_submissions.bind_queue();
    g_capture_readback.prepare(g_device,g_device_lost);

    if (target && !window_scene_extents_fit(target->width, target->height, g_render_percent)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u at %d%% exceeds native scene GPU limits "
                             "(storage %llu, buffer %llu, texture2D %u); choose a smaller render percentage or drawable\n",
                     target->width, target->height, g_render_percent,
                     static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize), g_video_limits.maxTextureDimension2D);
        return false;
    }
    int requested_scale=1;
    if(const auto *scale=target ? nullptr : std::getenv("PS2_SCALE"))
        if(!native_video::decimal(scale,native_video::kMaxScale,requested_scale))
            throw std::runtime_error("invalid native sample density");
    g_scale=unsigned(requested_scale);
    if(const char *sharp=std::getenv("PS2_SHARP_2D"))g_sharp_2d=std::clamp(std::atoi(sharp),0,2);
    // Fixed-frame diagnostics retain synchronous replacement timing. The
    // windowed player can display original art while optional HD files arrive.
    const auto hd_loading = target ? at1::hd::Consumer::UserHdLoading::background :
                                                           at1::hd::Consumer::UserHdLoading::immediate;
    if (!early_locale) configure_hd(hd_loading);
    g_cache=make_buffer(OutlineAtlas::bytes,At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst);

    At1VkDescriptorSetLayoutEntry le[3]{AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    constexpr unsigned binding[]{2,3,6};
    for(unsigned i=0;i<3;++i) {
        le[i].binding=binding[i];le[i].visibility=At1VkShaderStage_Compute;
        le[i].type=i ? At1VkDescriptor_StorageBuffer : At1VkDescriptor_DynamicUniformBuffer;
    }
    At1VkDescriptorSetLayoutDescriptor ld=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount=3;ld.entries=le;g_layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&ld);
    if (!g_layout) throw std::runtime_error("Cannot create native canvas layout");

    // Explicit caption groups also work without an editable text table.
    // Compile the material lane when any such group can publish a canvas.
    battle::active = battle::requested(os::env("PS2_AT1_NATIVE_LABELS"),os::env("PS2_AT1_BATTLE_TEXT"),
        os::env("PS2_AT1_NATIVE_BATTLE_NAMES"),os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS"),
        os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS"),os::env("PS2_AT1_NATIVE_BATTLE_STATS"));
    ensure_capacity();

    hw::Context hc{g_device, g_layout, g_scale, post::drain, g_discrete_adapter};
    g_pc_scene = hw::scene_init(hc);
    if (!g_pc_scene) throw std::runtime_error("native PC scene initialization failed");
    hw::scene_visual_reset();
    const auto authored_ready=hw::authored_scene_init(g_device);
    if (!authored_ready)
        throw std::runtime_error("native scene material pipeline initialization failed");
    const auto aspect = ::at1::camera::drawable_aspect(target ? int(target->width) : 0, target ? int(target->height) : 0, g_options.widescreen);
    ::at1::camera::request_aspect(aspect);
    ::at1::camera::latch_aspect(); // no EE producer is running during cold init
    const auto rect=native_video::fit(target ? int(target->width) : 640,target ? int(target->height) : 448,aspect);
    const auto size = native_video::scene_extent(rect.width, rect.height, g_render_percent);
    native_scene_extent(size.width, size.height, native_video::kAt1RasterWidth, native_video::kAt1RasterHeight, g_options.widescreen, aspect);
    std::fprintf(stderr, "[video] native PC scene: render %d%%, fitted %dx%d, raster target %ux%u\n",
                 g_render_percent, rect.width, rect.height, size.width, size.height);
    if (locale_ready.valid()) locale_ready.get();
    at1::hud_source::enabled.store(true,std::memory_order_release);
    authored_scene::wide_geometry_owner.store(true,std::memory_order_release);
    initialized = true;
    startup.completed = true;
    return true;
}

void shutdown_native(bool process_exit) noexcept {
    if (!g_device) return;
    stop_presentation();
    at1VkDevicePoll(g_device,true,nullptr);

    visual::reset();
    visual::output.reset();
    retire_pending_picture();
    g_scene_texture={};
    prepared_source.reset();
    g_picture={};
    g_pending_encounter_base={};
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    g_display_resources.reset();
    g_surface_readbacks={};
    g_band_image={};
    g_capture_readback.reset();
    reset_batch();
    if (g_present_capture.pending()) g_present_capture.complete(g_device,0,false);
    g_present_capture.discard_all("renderer stopped");
    hw::authored_scene_device_reset();
    hw::scene_shutdown(!process_exit);
    reset_native_images();
    g_capture_readback.close_releases();

    const auto release=[](auto &handle,auto destroy) {
        if (handle) destroy(std::exchange(handle,nullptr));
    };
    for(auto &program:g_surface_programs)release_surface_programs(program);
    for(auto *shader:{&g_blit_shader,&g_window_shader,&g_overlay_shader}) {
        release(shader->layout,at1VkPipelineLayoutRelease);
        release(shader->module,at1VkShaderModuleRelease);
    }
    g_surface_programs.clear();g_blit=g_native_size_blit=g_area_blit=g_window_pipeline=g_overlay.pipeline=nullptr;
    release(g_overlay.group,at1VkDescriptorSetRelease);
    release(g_overlay.layout,at1VkDescriptorSetLayoutRelease);
    release(g_overlay.pixels,at1VkBufferRelease);
    release(g_overlay.rect,at1VkBufferRelease);
    g_overlay={};
    release(g_window_layout,at1VkDescriptorSetLayoutRelease);
    release(g_blit_layout,at1VkDescriptorSetLayoutRelease);
    release(g_blit_sampler,at1VkSamplerRelease);
    release(g_blit_params,at1VkBufferRelease);
    release(g_group,at1VkDescriptorSetRelease);
    release(g_layout,at1VkDescriptorSetLayoutRelease);
    for (auto *buffer:{&g_params,&g_data,&g_cache}) release(*buffer,at1VkBufferRelease);
    g_params_size=g_data_size=0;
    g_outline_atlas.reset();
    g_param_records.clear();
    g_arena.clear();
    g_commands={};
    source_stage=SourceStage::unprepared;
    if (g_surface) at1VkSurfaceUnconfigure(g_surface);
    release(g_surface,at1VkSurfaceRelease);
    at1VkFinishQueueTiming(g_device);
    release(g_device,at1VkDeviceRelease);
    release(g_instance,at1VkInstanceRelease);
    g_pc_scene=false;
    initialized=false;
}

void shutdown() noexcept { shutdown_native(false); }

} // namespace ps2::renderer::gpu

#ifdef _WIN32
namespace ps2::renderer::gpu::detail { bool g_save_vulkan_pipeline_cache = false; }
namespace ps2::renderer::gpu {
void save_vulkan_pipeline_cache() {
    if (g_save_vulkan_pipeline_cache && g_device && !g_device_lost.load(std::memory_order_acquire))
        vulkan_pipeline_cache::save(g_device);
}

}
#endif
