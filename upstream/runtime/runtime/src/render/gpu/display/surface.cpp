#include "surface.hpp"

namespace ps2::renderer::gpu::detail {

std::atomic<SurfaceRecovery> g_surface_recovery{SurfaceRecovery::none};

bool surface_recovery_pending() {
    return g_surface_recovery.load(std::memory_order_acquire)!=SurfaceRecovery::none;
}

void request_surface_recovery(SurfaceRecovery request) {
    auto observed=g_surface_recovery.load(std::memory_order_relaxed);
    while (observed<request && !g_surface_recovery.compare_exchange_weak(
        observed,request,std::memory_order_release,std::memory_order_relaxed)) {}
}

void note_surface_acquire(unsigned status) {
    if (status==At1VkSurfaceGetCurrentTextureStatus_Lost)
        request_surface_recovery(SurfaceRecovery::surface);
    else if (status==At1VkSurfaceGetCurrentTextureStatus_Outdated ||
             status==At1VkSurfaceGetCurrentTextureStatus_Error ||
             status==At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
        request_surface_recovery(SurfaceRecovery::swapchain);
}

bool require_presented(At1VkStatus status, const char *route, std::uint64_t frame) {
    require_live_device();
    if (status == At1VkStatus_Success) return true;
    if (status==At1VkStatus_Outdated || status==At1VkStatus_SurfaceLost) {
        // Present consumed this image. Retire this attempt negatively and let
        // the render owner recover after the submit worker releases its job.
        request_surface_recovery(status==At1VkStatus_SurfaceLost ?
            SurfaceRecovery::surface : SurfaceRecovery::swapchain);
        std::fprintf(stderr,"[gpu] surface recovery requested: route=%s frame=%llu status=%u\n",
            route,static_cast<unsigned long long>(frame),static_cast<unsigned>(status));
        return false;
    }
    ::ps2::terminal_log::report("[gpu] terminal surface present failure: route=%s frame=%llu status=%u; refusing further native GPU work\n",
        route, static_cast<unsigned long long>(frame), static_cast<unsigned>(status));
    exit_failed_presentation();
}

WindowTarget g_surface_target{};

At1VkSurfaceDescriptor g_native_surface_descriptor{};

std::vector<At1VkPresentMode> g_surface_modes;

At1VkTextureFormat g_surface_format = At1VkTextureFormat_Undefined;

At1VkPresentMode g_present_mode = At1VkPresentMode_Fifo;

int g_boot_present_request = 0;

std::uint32_t g_frame_latency = 0;

std::uint32_t g_surface_width = 0;

std::uint32_t g_surface_height = 0;

bool g_pc_scene = false;

At1VkDescriptorSet make_blit_group(At1VkTexture texture) {
    if (!texture) return nullptr;
    At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                                      AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding=0;entries[0].sampler=g_blit_sampler;
    entries[1].binding=1;entries[1].buffer=g_blit_params;entries[1].size=sizeof(native_video::BlitUniform);
    entries[2].binding=2;entries[2].textureView=texture;
    auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    descriptor.layout=g_blit_layout;descriptor.entryCount=std::size(entries);descriptor.entries=entries;
    return at1VkDeviceCreateDescriptorSet(g_device,&descriptor);
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool select_surface_programs();

At1VkPresentMode choose_surface_mode(std::span<const At1VkPresentMode>, int request, bool allow_auto);

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

struct SurfaceFragment {
    const char *entry;
    At1VkRenderPipeline SurfacePrograms::*slot;
    const char *vertex="vs";
    bool unorm_only{};
};

bool create_surface_programs(SurfaceShader &shader,At1VkShaderProgram program_id,At1VkDescriptorSetLayout bindings,
        SurfacePrograms &program,std::initializer_list<SurfaceFragment> fragments,bool blending) {
    if(!shader.module) {
        shader.module=at1VkLoadShaderProgram(g_device,program_id);
        if(!shader.module)return false;
    }
    if(!shader.layout) {
        auto descriptor=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        descriptor.descriptorSetLayoutCount=1;descriptor.descriptorSetLayouts=&bindings;
        shader.layout=at1VkDeviceCreatePipelineLayout(g_device,&descriptor);
        if(!shader.layout)return false;
    }
    auto blend=AT1_VK_BLEND_STATE_INIT;
    blend.color.operation=blend.alpha.operation=At1VkBlendOperation_Add;
    blend.color.srcFactor=At1VkBlendFactor_SrcAlpha;blend.color.dstFactor=At1VkBlendFactor_OneMinusSrcAlpha;
    blend.alpha.srcFactor=At1VkBlendFactor_One;blend.alpha.dstFactor=At1VkBlendFactor_OneMinusSrcAlpha;
    auto color=AT1_VK_COLOR_TARGET_STATE_INIT;color.blend=blending ? &blend : nullptr;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=shader.module;fragment.targetCount=1;fragment.targets=&color;
    auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.layout=shader.layout;descriptor.vertex.module=shader.module;
    descriptor.fragment=&fragment;
    color.format=program.format;
    bool ready=true;
    for(const auto &[entry,slot,vertex,unorm_only]:fragments) {
        if(unorm_only && program.format!=At1VkTextureFormat_BGRA8Unorm &&
           program.format!=At1VkTextureFormat_RGBA8Unorm)continue;
        descriptor.vertex.entryPoint=view(vertex);
        fragment.entryPoint=view(entry);
        program.*slot=at1VkDeviceCreateRenderPipeline(g_device,&descriptor);
        if(!(program.*slot)) {ready=false;break;}
    }
    return ready;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

At1VkTextureFormat preferred_surface_format(std::span<const At1VkTextureFormat> formats) {
    for (const auto format:formats)
        if (format==At1VkTextureFormat_BGRA8Unorm || format==At1VkTextureFormat_RGBA8Unorm) return format;
    return formats.front(); // surface_capabilities ensures a nonempty list
}

// The acquired image and the swapchain are WSI resources. Source ingress
// only needs the desired geometry and never waits for either operation.

void request_drawable_configuration() {
    const auto aspect = ::at1::camera::drawable_aspect(int(g_surface_width), int(g_surface_height), g_options.widescreen);
    ::at1::camera::request_aspect(aspect);
    request_surface_recovery(SurfaceRecovery::swapchain);
}

void collect_surface_replacement() {
    if (!surface_worker) return;
    const auto replacement = surface_worker->take_replacement();
    if (!replacement) return;
    g_surface = *replacement;
    if (!g_surface) {
        ::ps2::terminal_log::report("%s","[gpu] native Vulkan surface recreation failed\n");
        exit_failed_presentation();
    }
    SurfaceCapabilities caps;
    if (!caps.query()) {
        ::ps2::terminal_log::report("%s","[gpu] recreated surface is incompatible with the active Vulkan adapter\n");
        exit_failed_presentation();
    }
    g_surface_modes.assign(caps.modes().begin(),caps.modes().end());
    if (std::ranges::find(g_surface_modes,g_present_mode)==g_surface_modes.end())
        g_present_mode=choose_surface_mode(g_surface_modes,0,true);
    const auto formats=caps.formats();
    const auto previous_format = g_surface_format;
    if (std::ranges::find(formats, g_surface_format) == formats.end())
        g_surface_format = preferred_surface_format(formats);
    g_present_capture.configure(caps.usages(),g_surface_format);
    if (g_present_mode == At1VkPresentMode_Undefined || g_surface_format == At1VkTextureFormat_Undefined ||
        (previous_format != g_surface_format && !select_surface_programs())) {
        ::ps2::terminal_log::report("%s","[gpu] recreated surface has no usable presentation program or mode\n");
        exit_failed_presentation();
    }
    request_surface_recovery(SurfaceRecovery::swapchain);
}

void configure_surface() {
    require_live_device();
    if (surface_worker) {
        // A returned Present still has a receipt until collect_display.
        // Keep the request pending while the driver or its receipt owns WSI.
        if (!surface_worker->can_update()) return;
        if (const auto status = surface_worker->acquired_status()) note_surface_acquire(*status);
    }
    const auto recovery = g_surface_recovery.exchange(SurfaceRecovery::none, std::memory_order_acq_rel);
    if (recovery == SurfaceRecovery::surface) {
        surface_worker->replace(std::exchange(g_surface, nullptr), g_instance, g_native_surface_descriptor,tail_trace::source_frame);
        return;
    }
    if (g_surface_width > g_video_limits.maxTextureDimension2D || g_surface_height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr,"[video] drawable %ux%u exceeds granted maxTextureDimension2D=%u\n",
                     g_surface_width, g_surface_height, g_video_limits.maxTextureDimension2D);
        std::exit(EXIT_FAILURE);
    }
    auto config = AT1_VK_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = At1VkTextureUsage_ColorAttachment | g_present_capture.extra_usage();
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    if (g_frame_latency) config.maximumFrameLatency = g_frame_latency;
    if (surface_worker) surface_worker->configure(g_surface, config,tail_trace::source_frame);
    else at1VkSurfaceConfigurePreservingContents(g_surface, &config); // initial attach, before the EE starts
}

const char *present_mode_name(At1VkPresentMode mode) {
    switch (mode) {
    case At1VkPresentMode_Fifo: return "Fifo";
    case At1VkPresentMode_FifoRelaxed: return "FifoRelaxed";
    case At1VkPresentMode_Immediate: return "Immediate";
    case At1VkPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

// Matches the public player-settings ordinal. Auto never selects an unoffered
// mode. An unavailable preference tolerated at boot remains reversible.

inline constexpr std::array kWindowPresentModes{At1VkPresentMode_Undefined, At1VkPresentMode_Fifo,
    At1VkPresentMode_Mailbox, At1VkPresentMode_Immediate, At1VkPresentMode_FifoRelaxed};

At1VkPresentMode choose_surface_mode(std::span<const At1VkPresentMode> modes, int request, bool allow_auto) {
    const auto offered = [&](At1VkPresentMode mode) {
        return std::ranges::find(modes, mode) != modes.end();
    };
    if (request<0 || request>=int(kWindowPresentModes.size())) return At1VkPresentMode_Undefined;
    if (request && offered(kWindowPresentModes[request])) return kWindowPresentModes[request];
    if (request && !allow_auto) return At1VkPresentMode_Undefined;
    // Default never opts into tearing. Immediate and relaxed FIFO remain
    // explicit requests, not a fallback or evidence of physical VRR.
    for (const auto mode:{At1VkPresentMode_Mailbox,At1VkPresentMode_Fifo})
        if (offered(mode)) return mode;
    return At1VkPresentMode_Undefined;
}

std::uint64_t scene_copy_pitch(native_video::SceneExtent extent) {
    return (std::uint64_t(extent.width)*4+255)&~255ull;
}

const char *scene_extent_error(native_video::SceneExtent extent) {
    if (!extent.width || !extent.height) return "empty native scene extent";
    if (extent.width>g_video_limits.maxTextureDimension2D || extent.height>g_video_limits.maxTextureDimension2D)
        return "native scene extent exceeds the Vulkan image limit";
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    if (scene_copy_pitch(extent)>limit/extent.height) return "native scene copy exceeds the Vulkan buffer limit";
    return nullptr;
}

bool scene_extent_fits(native_video::SceneExtent extent) { return !scene_extent_error(extent); }

bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent) {
    // Admit both the original 4:3 movie source and the configured scene aspect.
    for (const auto aspect : {::at1::camera::classic_aspect, ::at1::camera::drawable_aspect(int(width),int(height),g_options.widescreen)}) {
        const auto view = native_video::fit(int(width), int(height), aspect);
        if (!scene_extent_fits(native_video::scene_extent(view.width, view.height, percent))) return false;
    }
    return true;
}

// Physical storage belongs to the configured drawable, not to a source DAR,
// guest bank, or proof of initialized pixels. A movie may still leave a real
// classic reader on the other bank; keep its normal clear/admission rules.

bool prepare_surface(const WindowTarget &target) {
    if (g_surface) {
        // init and attach must refer to the same native window, not merely two
        // compatible windows. Dimensions may change while startup compiles.
        const bool same = target.kind == g_surface_target.kind && target.display == g_surface_target.display &&
                          target.window == g_surface_target.window && target.surface == g_surface_target.surface;
        if (!same) std::fprintf(stderr, "[gpu] surface attach refused: target differs from startup surface\n");
        return same;
    }
    At1VkNativeSurfaceKind kind{};
    switch (target.kind) {
    case WindowTarget::Win32: kind = At1VkNativeSurfaceKind_Win32; break;
    case WindowTarget::X11: kind = At1VkNativeSurfaceKind_Xlib; break;
    case WindowTarget::Wayland: kind = At1VkNativeSurfaceKind_Wayland; break;
    default: return false;
    }
    const At1VkSurfaceDescriptor sd{kind, target.display, target.surface, target.window};
    g_surface = at1VkCreateSurface(g_instance, &sd);
    if (!g_surface) {
        std::fprintf(stderr, "[gpu] surface attach refused: createSurface failed (%ux%u)\n", target.width, target.height);
        return false;
    }
    g_surface_target = target;
    g_native_surface_descriptor = sd;
    return true;
}

bool attach_surface(const WindowTarget &target) {
    if (!initialized || !g_device) {
        std::fprintf(stderr, "[gpu] surface attach refused: initialized=%d device=%s\n", int(initialized), g_device ? "ready" : "absent");
        return false;
    }
    if (!g_surface) {
        std::fprintf(stderr, "[gpu] surface attach refused: native window was not selected during adapter startup\n");
        return false;
    }
    post::drain();
    if (!prepare_surface(target)) return false;
    if (!target.width || !target.height || target.width>g_video_limits.maxTextureDimension2D ||
        target.height>g_video_limits.maxTextureDimension2D ||
        !window_scene_extents_fit(target.width,target.height,g_render_percent)) {
        std::fprintf(stderr,"[gpu] surface attach refused: drawable %ux%u exceeds native scene limits\n",
            target.width,target.height);
        return false;
    }
    SurfaceCapabilities caps;
    if (!caps.query()) return false;
    g_surface_modes.assign(caps.modes().begin(),caps.modes().end());
    g_surface_format=preferred_surface_format(caps.formats());
    g_present_capture.configure(caps.usages(),g_surface_format);
    g_boot_present_request = 0;
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const At1VkPresentMode asked = want == "fifo" ? At1VkPresentMode_Fifo : want == "relaxed" ? At1VkPresentMode_FifoRelaxed : want == "mailbox" ? At1VkPresentMode_Mailbox : want == "immediate" ? At1VkPresentMode_Immediate : At1VkPresentMode_Undefined;
        g_boot_present_request=int(std::find(kWindowPresentModes.begin(),kWindowPresentModes.end(),asked)-kWindowPresentModes.begin());
        if ((want != "auto" && !g_boot_present_request) ||
            (g_boot_present_request && choose_surface_mode(g_surface_modes,g_boot_present_request,false)==At1VkPresentMode_Undefined))
            std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s unavailable; using Auto policy\n", want.c_str());
    }
    g_present_mode = choose_surface_mode(g_surface_modes,g_boot_present_request,true);
    if (g_present_mode == At1VkPresentMode_Undefined) {
        std::fprintf(stderr, "[gpu] surface attach refused: no supported presentation mode for the request\n");
        return false;
    }
    const auto latency_request = os::env("PS2_FRAME_LATENCY");
    g_frame_latency = latency_request.size() == 1 && latency_request[0] >= '0' && latency_request[0] <= '8'
                      ? static_cast<std::uint32_t>(latency_request[0] - '0') : 0;
    {
        std::string offers;
        for (const auto mode:caps.modes()) {
            if (!offers.empty()) offers+=", ";
            offers+=present_mode_name(mode);
        }
        std::fprintf(stderr, "[gpu] presenting with %s (the surface offers %s), frame latency %s\n", present_mode_name(g_present_mode), offers.c_str(),
                     g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
    }
    if(!select_surface_programs())return false;
    if(!prepare_overlay_resources(1u<<20))return false;
    g_surface_width = target.width;
    g_surface_height = target.height;
    request_drawable_configuration();
    configure_surface();

    return true;
}

} // namespace ps2::renderer::gpu

namespace ps2 {

void resize_window(std::uint32_t width, std::uint32_t height) {
    using namespace renderer::gpu;
    using namespace renderer::gpu::detail;
    require_live_device();
    if (!has_surface() || (width == g_surface_width && height == g_surface_height)) return;
    if (!width || !height || width > g_video_limits.maxTextureDimension2D || height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr,"[video] declined unsupported resized drawable %ux%u\n",width,height);
        return;
    }
    g_surface_width = width;
    g_surface_height = height;
    request_drawable_configuration();
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
    using namespace renderer::gpu;
    using namespace renderer::gpu::detail;
    if (!has_surface() || !g_blit || !g_pc_scene || g_device_lost.load(std::memory_order_acquire))
        return "Native renderer unavailable";
    if (!width || !height || width>g_video_limits.maxTextureDimension2D || height>g_video_limits.maxTextureDimension2D)
        return "Drawable exceeds GPU limits";
    int checked=0;
    if (!native_video::render_percent(std::to_string(render_percent).c_str(),checked) || frame_latency<0 || frame_latency>8)
        return "Invalid live presentation setting";
    if (!window_scene_extents_fit(width, height, checked)) return "Render scale exceeds GPU limits";
    const auto mode=choose_surface_mode(g_surface_modes,present_mode,present_mode==g_boot_present_request);
    if (mode==At1VkPresentMode_Undefined) return "Presentation mode not supported by this surface";

    const auto latency=static_cast<std::uint32_t>(frame_latency);
    const bool reconfigure=width!=g_surface_width || height!=g_surface_height || mode!=g_present_mode || latency!=g_frame_latency;
    if (!reconfigure && checked==g_render_percent) return nullptr;
    if (reconfigure) {
        g_surface_width=width; g_surface_height=height; g_present_mode=mode; g_frame_latency=latency;
        request_drawable_configuration();
    }
    g_render_percent=checked;
    const auto view=native_video::fit(int(width),int(height),::at1::camera::drawable_aspect(int(width),int(height),g_options.widescreen));
    const auto goal=native_video::scene_extent(view.width,view.height,checked);
    std::fprintf(stderr,"[video-live] render_percent=%d target=%ux%u mode=%s latency=%u swapchain=%s\n",
        checked,goal.width,goal.height,present_mode_name(mode),latency,reconfigure?"requested":"unchanged");
    return nullptr;
}

} // namespace ps2

namespace ps2::renderer::gpu {

bool has_surface() {
    // The native window remains attached to the source even when WSI owns
    // the last reference to its lost VkSurfaceKHR and is replacing it.
    return g_surface || (surface_worker && surface_worker->replacing());
}

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case At1VkSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case At1VkSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case At1VkSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case At1VkSurfaceGetCurrentTextureStatus_Error: return "Error";
    case At1VkSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
    default: return "unknown";
    }
}

// Timeout only means the image or frame slot was still busy. The next
// acquisition can reuse the same swapchain, even after repeated timeouts.

void note_acquire(unsigned status, double ms) {
    note_surface_acquire(status);
    const bool success = status == At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                         status == At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    if (success && ms <= 500.0) return;
    static unsigned problems = 0;
    if (problems < 20 || problems % 100 == 0)
        std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)\n",
                     acquire_status_name(status), ms, problems + 1);
    ++problems;
}

bool prepare_surface_resources() {
    auto sampler=AT1_VK_SAMPLER_DESCRIPTOR_INIT;
    sampler.minFilter=sampler.magFilter=At1VkFilterMode_Nearest;
    sampler.addressModeU=sampler.addressModeV=At1VkAddressMode_ClampToEdge;
    if(!g_blit_sampler)g_blit_sampler=at1VkDeviceCreateSampler(g_device,&sampler);
    At1VkDescriptorSetLayoutEntry blit[]{
        {0,At1VkShaderStage_Fragment,At1VkDescriptor_Sampler},
        {1,At1VkShaderStage_Vertex|At1VkShaderStage_Fragment,At1VkDescriptor_UniformBuffer},
        {2,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage},
    };
    auto layout=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;layout.entryCount=std::size(blit);layout.entries=blit;
    if(!g_blit_layout)g_blit_layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&layout);
    At1VkDescriptorSetLayoutEntry overlay[2]={AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    overlay[0].binding=0;overlay[0].visibility=At1VkShaderStage_Fragment;overlay[0].type=At1VkDescriptor_StorageBuffer;
    overlay[1].binding=1;overlay[1].visibility=At1VkShaderStage_Fragment;overlay[1].type=At1VkDescriptor_UniformBuffer;
    layout.entryCount=std::size(overlay);layout.entries=overlay;
    if(!g_overlay.layout)g_overlay.layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&layout);
    if(!g_window_layout)g_window_layout=create_window_layout();
    if(!g_blit_params) {
        g_blit_params=make_buffer(sizeof(native_video::BlitUniform),At1VkBufferUsage_Uniform|At1VkBufferUsage_CopyDst);
        post::g_blit_valid=false;
    }
    if(!g_overlay.rect)g_overlay.rect=make_optional_overlay_buffer(16,At1VkBufferUsage_Uniform|At1VkBufferUsage_CopyDst);
    return g_blit_sampler && g_blit_layout && g_overlay.layout && g_window_layout && g_blit_params && g_overlay.rect;
}

void release_surface_programs(SurfacePrograms &program) {
    for(auto handle:{program.blit,program.native_size,program.area,program.window,program.overlay})
        if(handle)at1VkRenderPipelineRelease(handle);
}

bool select_surface_programs() {
    auto program=std::ranges::find(g_surface_programs,g_surface_format,&SurfacePrograms::format);
    if(program==g_surface_programs.end()) {
        const auto started=std::chrono::steady_clock::now();
        if(g_surface_programs.empty() && !prepare_surface_resources())return false;
        auto &pending=g_surface_programs.emplace_back(SurfacePrograms{g_surface_format});
        auto blit=std::async(std::launch::async,[&pending] {
            return create_surface_programs(g_blit_shader,At1VkShaderProgram_Blit,g_blit_layout,pending,
                {{"fs",&SurfacePrograms::blit},{"fs_native_size",&SurfacePrograms::native_size},
                 {"fs_area",&SurfacePrograms::area,"vs_area",true}},false);
        });
        auto window=std::async(std::launch::async,[&pending] {
            return create_surface_programs(g_window_shader,At1VkShaderProgram_WindowUi,g_window_layout,pending,{{"fs",&SurfacePrograms::window}},true);
        });
        const bool overlay=create_surface_programs(g_overlay_shader,At1VkShaderProgram_Overlay,g_overlay.layout,pending,{{"fs",&SurfacePrograms::overlay}},true);
        const bool blit_ready=blit.get(),window_ready=window.get();
        if(!blit_ready || !window_ready || !overlay) {
            release_surface_programs(pending);
            g_surface_programs.pop_back();
            return false;
        }
        std::fprintf(stderr,"[gpu] surface programs=%u prepared in %.2f ms\n",4u+bool(pending.area),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count());
        program=std::prev(g_surface_programs.end());
    }
    g_blit=program->blit;g_native_size_blit=program->native_size;g_area_blit=program->area;
    g_window_pipeline=program->window;g_overlay.pipeline=program->overlay;
    return true;
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu {

SurfaceCapabilities::~SurfaceCapabilities() {at1VkSurfaceCapabilitiesFreeMembers(value_);}

bool SurfaceCapabilities::query() {
        const auto status=at1VkSurfaceGetCapabilities(g_surface,g_device,&value_);
        if (status==At1VkStatus_Success && value_.formatCount && value_.presentModeCount &&
            (value_.usages&At1VkTextureUsage_ColorAttachment)) return true;
        std::fprintf(stderr,"[gpu] surface incompatible: capabilities status=%d formats=%zu presentModes=%zu usages=%llu\n",
            int(status),value_.formatCount,value_.presentModeCount,static_cast<unsigned long long>(value_.usages));
        return false;
    }

} // namespace ps2::renderer::gpu
