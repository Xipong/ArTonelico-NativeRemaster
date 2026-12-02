// Synthetic Win32 drawable probe. No game, input, music, or desktop switch.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include "render/gpu/present_capture.hpp"
#include "ps2/native_video.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using ps2::renderer::gpu::present_capture::Capture;
using U = std::uint32_t;
std::atomic<unsigned> errors{0};
void require(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
At1HalStringView text(const char *s) { return {s, std::strlen(s)}; }
void message(At1HalStringView m) {
    if (m.data) std::cerr.write(m.data, m.length == AT1_HAL_STRLEN ? std::strlen(m.data) : m.length);
    std::cerr << '\n';
}
}

int main(int argc, char **argv) {
    try {
        require(argc == 5, "usage: present_capture_wgpu.exe dx12|vulkan blit.wgsl client-width client-height");
        const bool dx12 = std::string_view(argv[1]) == "dx12";
        const U width = std::stoul(argv[3]), height = std::stoul(argv[4]);
        constexpr U sw = 2560, sh = 1792;
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto hinstance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{}; wc.hInstance = hinstance; wc.lpszClassName = L"At1PresentProbe"; wc.lpfnWndProc = DefWindowProcW;
        require(RegisterClassW(&wc), "RegisterClassW");
        const auto hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"AT1 GPU fixture", WS_POPUP,
                                          0, 0, width, height, nullptr, nullptr, hinstance, nullptr);
        require(hwnd, "CreateWindowExW");
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        RECT client{};
        require(GetClientRect(hwnd, &client) && U(client.right) == width && U(client.bottom) == height, "client size");

        auto id = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
        id.backends = dx12 ? At1HalInstanceBackend_DX12 : At1HalInstanceBackend_Vulkan;
        id.flags = At1HalInstanceFlag_Validation;
        auto instance = at1HalCreateContext(&id);
        const At1HalSurfaceDescriptor sd{At1HalNativeSurfaceKind_Win32, hinstance, hwnd, 0};
        auto surface = at1HalCreateSurface(instance, &sd);
        require(surface, "at1HalCreateSurface");
        auto opts = AT1_HAL_ADAPTER_OPTIONS_INIT;
        opts.compatibleSurface = surface;
        opts.backendType = dx12 ? At1HalBackendType_D3D12 : At1HalBackendType_Vulkan;
        opts.powerPreference = At1HalPowerPreference_HighPerformance;
        const auto adapter = at1HalSelectAdapter(instance, &opts);
        require(adapter, "surface-compatible adapter unavailable");
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        require(at1HalAdapterGetInfo(adapter, &info) == At1HalStatus_Success && info.backendType == opts.backendType, "adapter type");
        std::cout << "adapter=" << std::string_view(info.device.data, info.device.length) << " backend=" << argv[1] << std::endl;
        at1HalAdapterInfoFreeMembers(info);
        auto caps = AT1_HAL_SURFACE_CAPABILITIES_INIT;
        require(at1HalSurfaceGetCapabilities(surface, adapter, &caps) == At1HalStatus_Success && caps.formatCount, "surface capabilities");
        auto format = At1HalTextureFormat_Undefined;
        for (std::size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == At1HalTextureFormat_BGRA8Unorm || caps.formats[i] == At1HalTextureFormat_RGBA8Unorm) {
                format = caps.formats[i]; break;
            }
        }
        Capture capture, unsupported;
        unsupported.configure(At1HalTextureUsage_RenderAttachment, format);
        require(!unsupported.armed() && !unsupported.extra_usage(), "no-usage guard");
        capture.configure(caps.usages, format);
        std::cout << "surface_usage=" << caps.usages << " format=" << format << std::endl;
        require(capture.extra_usage() == At1HalTextureUsage_CopySrc, "surface capture unsupported");
        at1HalSurfaceCapabilitiesFreeMembers(caps);

        auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType, At1HalStringView m, void *) { ++errors; message(m); };
        auto device = at1HalOpenDevice(adapter, &dd);
        require(device, "device");
        auto queue = at1HalDeviceGetQueue(device);
        auto limits = AT1_HAL_LIMITS_INIT;
        require(at1HalDeviceGetLimits(device, &limits) == At1HalStatus_Success, "device limits");
        auto config = AT1_HAL_SURFACE_CONFIGURATION_INIT;
        config.device = device; config.format = format; config.width = width; config.height = height;
        config.usage = At1HalTextureUsage_RenderAttachment | capture.extra_usage(); config.presentMode = At1HalPresentMode_Fifo;
        at1HalSurfaceConfigure(surface, &config);

        std::ifstream shader(ps2::os::path(argv[2]), std::ios::binary);
        const std::string contents{std::istreambuf_iterator<char>(shader), {}};
        require(!contents.empty(), "blit WGSL");
        auto md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {contents.data(), contents.size()};
        auto module = at1HalCompileShader(device, &md);
        auto target = AT1_HAL_COLOR_TARGET_STATE_INIT; target.format = format;
        auto fs = AT1_HAL_FRAGMENT_STATE_INIT; fs.module = module; fs.entryPoint = text("fs"); fs.targets = &target; fs.targetCount = 1;
        auto pd = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT; pd.vertex.module = module; pd.vertex.entryPoint = text("vs"); pd.fragment = &fs;
        auto pipeline = at1HalDeviceCreateRenderPipeline(device, &pd);
        require(pipeline, "blit pipeline");
        auto layout = at1HalRenderPipelineGetBindGroupLayout(pipeline, 0);
        require(layout, "blit bind group layout");
        at1HalShaderModuleRelease(module);
        const auto rect = ps2::native_video::fit(width, height, false);
        const U blit[8]{sw, sh, 0, 0, 0, U(rect.width), U(rect.height), 0};
        const U marker[8]{1, 1, 0, 0, 0, 11, 9, 0};
        const std::vector<U> scene_pixels(std::size_t(sw) * sh, 0xff28a614);
        const U marker_pixel = 0xff2d17e8;
        auto make_group = [&](const U (&words)[8], const U *pixels, std::size_t bytes) {
            auto td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            td.size = {words[0], words[1], 1};
            td.format = At1HalTextureFormat_RGBA8Unorm;
            td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
            auto source = at1HalDeviceCreateTexture(device, &td);
            require(source, "blit source texture");
            auto destination = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; destination.texture = source;
            const At1HalTexelCopyBufferLayout rows{0, 4 * td.size.width, td.size.height};
            at1HalQueueWriteTexture(queue, &destination, pixels, bytes, &rows, &td.size);
            auto view = at1HalTextureCreateView(source, nullptr);
            require(view, "blit source view");
            auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
            bd.size = sizeof words; bd.usage = At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst;
            auto uniform = at1HalDeviceCreateBuffer(device, &bd);
            require(uniform, "blit uniform");
            at1HalQueueWriteBuffer(queue, uniform, 0, words, sizeof words);
            At1HalBindGroupEntry be[] = {AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT};
            be[0].binding = 1; be[0].buffer = uniform; be[0].size = sizeof words;
            be[1].binding = 2; be[1].textureView = view;
            auto gd = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT; gd.layout = layout; gd.entryCount = std::size(be); gd.entries = be;
            auto group = at1HalDeviceCreateBindGroup(device, &gd);
            at1HalBufferRelease(uniform); at1HalTextureViewRelease(view); at1HalTextureRelease(source);
            require(group, "blit bind group");
            return group;
        };
        const auto scene_group = make_group(blit, scene_pixels.data(), scene_pixels.size() * sizeof(U));
        const auto marker_group = make_group(marker, &marker_pixel, sizeof marker_pixel);
        for (const U frame : {41u, 43u, 42u, 42u, 45u}) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            auto image = AT1_HAL_SURFACE_TEXTURE_INIT;
            at1HalSurfaceGetCurrentTexture(surface, true, &image);
            if (frame == 41) {
                std::cout << "first_acquire=" << image.status << std::endl;
                if (dx12) {
                    require(image.texture, "first DX12 acquire");
                    at1HalTextureRelease(image.texture);
                    // Dropping an unused image leaves its frame slot available.
                    at1HalSurfaceGetCurrentTexture(surface, false, &image);
                }
            }
            require(image.texture && (image.status == At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                                      image.status == At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal), "acquire");
            auto view = at1HalTextureCreateView(image.texture, nullptr);
            auto ca = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT; ca.view = view; ca.loadOp = At1HalLoadOp_Clear; ca.storeOp = At1HalStoreOp_Store;
            ca.clearValue = {0, 0, 0, 1};
            auto rd = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT; rd.colorAttachmentCount = 1; rd.colorAttachments = &ca;
            auto encoder = at1HalBeginEncoding(device, nullptr);
            auto render = at1HalEncoderBeginRenderPass(encoder, &rd);
            at1HalRenderPassSetPipeline(render, pipeline);
            auto draw = [&](float x, float y, float w, float h, At1HalBindGroup group) {
                at1HalRenderPassSetViewport(render, x, y, w, h, 0, 1);
                at1HalRenderPassSetBindGroup(render, 0, group, 0, nullptr);
                at1HalRenderPassDraw(render, 3, 1, 0, 0);
            };
            draw(rect.x, rect.y, rect.width, rect.height, scene_group);
            draw(4, 6, 11, 9, marker_group); // post-scene overlay marker in a bar, not in source pixels
            at1HalRenderPassEnd(render);
            at1HalRenderPassRelease(render);
            if (capture.armed()) capture.encode(device, encoder, image.texture, frame, blit, limits.maxBufferSize);
            auto cmd = at1HalEncoderFinish(encoder, nullptr);
            at1HalSubmit(queue, 1, &cmd);
            require(at1HalSurfacePresent(surface) == At1HalStatus_Success, "present");
            if (capture.pending()) capture.complete(device, frame != 43); // explicit rejected-publication control
            at1HalCommandBufferRelease(cmd); at1HalEncoderRelease(encoder);
            at1HalTextureViewRelease(view); at1HalTextureRelease(image.texture);
        }
        at1HalDevicePoll(device, true, nullptr);
        require(!errors, "WGPU validation errors");
        at1HalBindGroupRelease(scene_group); at1HalBindGroupRelease(marker_group);
        at1HalBindGroupLayoutRelease(layout); at1HalRenderPipelineRelease(pipeline);
        at1HalSurfaceUnconfigure(surface); at1HalSurfaceRelease(surface);
        DestroyWindow(hwnd);
        std::cout << "PASS " << argv[1] << " drawable=" << width << 'x' << height << " api_errors=" << errors << '\n';
    } catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
