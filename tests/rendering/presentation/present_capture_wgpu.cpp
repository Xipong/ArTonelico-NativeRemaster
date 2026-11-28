// Synthetic Win32 drawable probe. No game, input, music, or desktop switch.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include "gs/gpu/present_capture.hpp"
#include "ps2/native_video.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using ps2::gs::gpu::present_capture::Capture;
using U = std::uint32_t;
std::atomic<unsigned> errors{0};
void require(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
WGPUStringView text(const char *s) { return {s, std::strlen(s)}; }
void message(WGPUStringView m) {
    if (m.data) std::cerr.write(m.data, m.length == WGPU_STRLEN ? std::strlen(m.data) : m.length);
    std::cerr << '\n';
}
template<typename T> struct Reply { T result{}; bool done = false; };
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

        WGPUInstanceExtras extras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.backends = dx12 ? WGPUInstanceBackend_DX12 : WGPUInstanceBackend_Vulkan;
        extras.flags = WGPUInstanceFlag_Validation;
        auto id = WGPU_INSTANCE_DESCRIPTOR_INIT; id.nextInChain = &extras.chain;
        auto instance = wgpuCreateInstance(&id);
        auto wh = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT; wh.hinstance = hinstance; wh.hwnd = hwnd;
        auto sd = WGPU_SURFACE_DESCRIPTOR_INIT; sd.nextInChain = &wh.chain;
        auto surface = wgpuInstanceCreateSurface(instance, &sd);
        require(surface, "wgpuInstanceCreateSurface");
        auto opts = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        opts.compatibleSurface = surface;
        opts.backendType = dx12 ? WGPUBackendType_D3D12 : WGPUBackendType_Vulkan;
        opts.powerPreference = WGPUPowerPreference_HighPerformance;
        Reply<WGPUAdapter> adapter;
        auto ac = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT; ac.mode = WGPUCallbackMode_AllowProcessEvents; ac.userdata1 = &adapter;
        ac.callback = [](WGPURequestAdapterStatus s, WGPUAdapter h, WGPUStringView m, void *p, void *) {
            auto &r = *static_cast<Reply<WGPUAdapter> *>(p);
            if (s == WGPURequestAdapterStatus_Success) r.result = h; else message(m);
            r.done = true;
        };
        wgpuInstanceRequestAdapter(instance, &opts, ac);
        while (!adapter.done) wgpuInstanceProcessEvents(instance);
        require(adapter.result, "surface-compatible adapter unavailable");
        auto info = WGPU_ADAPTER_INFO_INIT;
        require(wgpuAdapterGetInfo(adapter.result, &info) == WGPUStatus_Success && info.backendType == opts.backendType, "adapter type");
        std::cout << "adapter=" << std::string_view(info.device.data, info.device.length) << " backend=" << argv[1] << std::endl;
        wgpuAdapterInfoFreeMembers(info);
        auto caps = WGPU_SURFACE_CAPABILITIES_INIT;
        require(wgpuSurfaceGetCapabilities(surface, adapter.result, &caps) == WGPUStatus_Success && caps.formatCount, "surface capabilities");
        auto format = WGPUTextureFormat_Undefined;
        for (std::size_t i = 0; i < caps.formatCount; ++i) {
            if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
                format = caps.formats[i]; break;
            }
        }
        Capture capture, unsupported;
        unsupported.configure(WGPUTextureUsage_RenderAttachment, format);
        require(!unsupported.armed() && !unsupported.extra_usage(), "no-usage guard");
        capture.configure(caps.usages, format);
        std::cout << "surface_usage=" << caps.usages << " format=" << format << std::endl;
        require(capture.extra_usage() == WGPUTextureUsage_CopySrc, "surface capture unsupported");
        wgpuSurfaceCapabilitiesFreeMembers(caps);

        Reply<WGPUDevice> reply;
        auto dd = WGPU_DEVICE_DESCRIPTOR_INIT;
        dd.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView m, void *, void *) { ++errors; message(m); };
        auto dc = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT; dc.mode = WGPUCallbackMode_AllowProcessEvents; dc.userdata1 = &reply;
        dc.callback = [](WGPURequestDeviceStatus s, WGPUDevice h, WGPUStringView m, void *p, void *) {
            auto &r = *static_cast<Reply<WGPUDevice> *>(p);
            if (s == WGPURequestDeviceStatus_Success) r.result = h; else message(m);
            r.done = true;
        };
        wgpuAdapterRequestDevice(adapter.result, &dd, dc);
        while (!reply.done) wgpuInstanceProcessEvents(instance);
        auto device = reply.result;
        require(device, "device");
        auto queue = wgpuDeviceGetQueue(device);
        auto limits = WGPU_LIMITS_INIT;
        require(wgpuDeviceGetLimits(device, &limits) == WGPUStatus_Success, "device limits");
        auto config = WGPU_SURFACE_CONFIGURATION_INIT;
        config.device = device; config.format = format; config.width = width; config.height = height;
        config.usage = WGPUTextureUsage_RenderAttachment | capture.extra_usage(); config.presentMode = WGPUPresentMode_Fifo;
        wgpuSurfaceConfigure(surface, &config);

        std::ifstream shader(ps2::os::path(argv[2]), std::ios::binary);
        const std::string contents{std::istreambuf_iterator<char>(shader), {}};
        require(!contents.empty(), "blit WGSL");
        auto wgsl = WGPU_SHADER_SOURCE_WGSL_INIT; wgsl.code = {contents.data(), contents.size()};
        auto md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain = &wgsl.chain;
        auto module = wgpuDeviceCreateShaderModule(device, &md);
        auto target = WGPU_COLOR_TARGET_STATE_INIT; target.format = format;
        auto fs = WGPU_FRAGMENT_STATE_INIT; fs.module = module; fs.entryPoint = text("fs"); fs.targets = &target; fs.targetCount = 1;
        auto pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT; pd.vertex.module = module; pd.vertex.entryPoint = text("vs"); pd.fragment = &fs;
        auto pipeline = wgpuDeviceCreateRenderPipeline(device, &pd);
        auto layout = wgpuRenderPipelineGetBindGroupLayout(pipeline, 0);
        const auto rect = ps2::native_video::fit(width, height, false);
        const U blit[8]{sw, sh, 0, 0, 0, U(rect.width), U(rect.height), 0};
        const U marker[8]{1, 1, sw * sh, 0, 0, 11, 9, 0};
        std::vector<U> pixels(std::size_t(sw) * sh + 1, 0xff28a614);
        pixels.back() = 0xff2d17e8;
        auto bd = WGPU_BUFFER_DESCRIPTOR_INIT; bd.size = pixels.size() * 4; bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        auto source = wgpuDeviceCreateBuffer(device, &bd);
        wgpuQueueWriteBuffer(queue, source, 0, pixels.data(), bd.size);
        auto dummy_desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        dummy_desc.size = {1, 1, 1}; dummy_desc.format = WGPUTextureFormat_RGBA8Unorm;
        dummy_desc.usage = WGPUTextureUsage_TextureBinding;
        auto dummy = wgpuDeviceCreateTexture(device, &dummy_desc);
        auto dummy_view = wgpuTextureCreateView(dummy, nullptr);
        auto make_group = [&](const U (&words)[8]) {
            bd.size = sizeof words; bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
            auto uniform = wgpuDeviceCreateBuffer(device, &bd);
            wgpuQueueWriteBuffer(queue, uniform, 0, words, sizeof words);
            WGPUBindGroupEntry be[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
            be[0].buffer = source; be[1].binding = 1; be[1].buffer = uniform;
            be[2].binding = 2; be[2].textureView = dummy_view;
            auto gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT; gd.layout = layout; gd.entryCount = std::size(be); gd.entries = be;
            auto group = wgpuDeviceCreateBindGroup(device, &gd);
            wgpuBufferRelease(uniform);
            return group;
        };
        const auto scene_group = make_group(blit), marker_group = make_group(marker);
        for (const U frame : {41u, 43u, 42u, 42u, 45u}) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            auto image = WGPU_SURFACE_TEXTURE_INIT;
            wgpuSurfaceGetCurrentTexture(surface, &image);
            if (frame == 41) std::cout << "first_acquire=" << image.status << std::endl;
            require(image.texture && (image.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                                      image.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal), "acquire");
            auto view = wgpuTextureCreateView(image.texture, nullptr);
            auto ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT; ca.view = view; ca.loadOp = WGPULoadOp_Clear; ca.storeOp = WGPUStoreOp_Store;
            ca.clearValue = {0, 0, 0, 1};
            auto rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT; rd.colorAttachmentCount = 1; rd.colorAttachments = &ca;
            auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
            auto render = wgpuCommandEncoderBeginRenderPass(encoder, &rd);
            wgpuRenderPassEncoderSetPipeline(render, pipeline);
            auto draw = [&](float x, float y, float w, float h, WGPUBindGroup group) {
                wgpuRenderPassEncoderSetViewport(render, x, y, w, h, 0, 1);
                wgpuRenderPassEncoderSetBindGroup(render, 0, group, 0, nullptr);
                wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
            };
            draw(rect.x, rect.y, rect.width, rect.height, scene_group);
            draw(4, 6, 11, 9, marker_group); // post-scene overlay marker in a bar, not in source pixels
            wgpuRenderPassEncoderEnd(render);
            wgpuRenderPassEncoderRelease(render);
            if (capture.armed()) capture.encode(device, encoder, image.texture, frame, blit, limits.maxBufferSize);
            auto cmd = wgpuCommandEncoderFinish(encoder, nullptr);
            wgpuQueueSubmit(queue, 1, &cmd);
            require(wgpuSurfacePresent(surface) == WGPUStatus_Success, "present");
            if (capture.pending()) capture.complete(device, frame != 43); // explicit rejected-publication control
            wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(encoder);
            wgpuTextureViewRelease(view); wgpuTextureRelease(image.texture);
        }
        wgpuDevicePoll(device, true, nullptr);
        require(!errors, "WGPU validation errors");
        wgpuBindGroupRelease(scene_group); wgpuBindGroupRelease(marker_group);
        wgpuTextureViewRelease(dummy_view); wgpuTextureRelease(dummy);
        wgpuSurfaceUnconfigure(surface); wgpuSurfaceRelease(surface);
        DestroyWindow(hwnd);
        std::cout << "PASS " << argv[1] << " drawable=" << width << 'x' << height << " api_errors=" << errors << '\n';
    } catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
