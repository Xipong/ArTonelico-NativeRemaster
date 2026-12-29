// Synthetic Win32 drawable probe. No game, input, music, or desktop switch.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "../../native_pipeline_layout.hpp"
#include <windows.h>
#include "render/gpu/present_capture.hpp"
#include "ps2/native_video.hpp"
#include <atomic>
#include <iostream>
#include <stdexcept>

namespace {
using ps2::renderer::gpu::present_capture::Capture;
using U = std::uint32_t;
std::atomic<unsigned> errors{0};
void require(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
At1VkText text(const char *s) { return {s, std::strlen(s)}; }
void message(At1VkText m) {
    if (m.data) std::cerr.write(m.data, m.length);
    std::cerr << '\n';
}
}

int main(int argc, char **argv) {
    try {
        require(argc == 3, "usage: present_capture_vulkan.exe client-width client-height");

        const U width = std::stoul(argv[1]), height = std::stoul(argv[2]);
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

        auto id = At1VkInstanceDescriptor{};

        id.flags = At1VkInstanceFlag_Validation;
        auto instance = at1VkCreateInstance(&id);
        const At1VkSurfaceDescriptor sd{At1VkNativeSurfaceKind_Win32, hinstance, hwnd, 0};
        auto surface = at1VkCreateSurface(instance, &sd);
        require(surface, "at1VkCreateSurface");

        auto dd = At1VkDeviceDescriptor{};
        dd.surface = surface;
        dd.uncapturedErrorCallbackInfo.callback = [](At1VkDevice , At1VkErrorType, At1VkText m, void *) { ++errors; message(m); };
        auto device = at1VkCreateDevice(instance, &dd);
        require(device, "device");
        auto queue = device;
        auto info = At1VkDeviceInfo{};
        require(at1VkDeviceGetInfo(device, &info) == At1VkStatus_Success, "adapter type");
        std::cout << "adapter=" << std::string_view(info.device.data, info.device.length) << " backend=vulkan" << std::endl;

        auto caps = At1VkSurfaceCapabilities{};
        require(at1VkSurfaceGetCapabilities(surface, device, At1VkTextureFormat_Undefined, &caps) == At1VkStatus_Success,
                "surface capabilities");
        const auto format = caps.format;
        require(format == At1VkTextureFormat_BGRA8Unorm || format == At1VkTextureFormat_RGBA8Unorm, "UNORM capture format");
        Capture capture, unsupported;
        unsupported.configure(At1VkTextureUsage_ColorAttachment, format);
        require(!unsupported.armed() && !unsupported.extra_usage(), "no-usage guard");
        capture.configure(caps.usages, format);
        std::cout << "surface_usage=" << caps.usages << " format=" << format << std::endl;
        require(capture.extra_usage() == At1VkTextureUsage_TransferSrc, "surface capture unsupported");

        auto limits = At1VkLimits{};
        require(at1VkDeviceGetLimits(device, &limits) == At1VkStatus_Success, "device limits");
        auto config = At1VkSurfaceConfiguration{};
        config.device = device; config.format = format; config.width = width; config.height = height;
        config.usage = At1VkTextureUsage_ColorAttachment | capture.extra_usage(); config.presentMode = At1VkPresentMode_Fifo;
        at1VkSurfaceConfigure(surface, &config);

        auto module = at1VkLoadShaderProgram(device, At1VkShaderProgram_Blit);
        require(module, "shipping blit program");
        auto target = At1VkColorTargetState{}; target.format = format;
        auto fs = At1VkFragmentState{}; fs.module = module; fs.entryPoint = text("fs"); fs.targets = &target; fs.targetCount = 1;
        auto pd = At1VkRenderPipelineDescriptor{}; pd.vertex.module = module; pd.vertex.entryPoint = text("vs"); pd.fragment = &fs;
        const vulkan_test::NativePipelineLayout native_layout(device,{{
            vulkan_test::binding(1,At1VkDescriptor_UniformBuffer),
            vulkan_test::binding(2,At1VkDescriptor_SampledImage)}});
        pd.layout=native_layout.value;
        auto pipeline = at1VkDeviceCreateRenderPipeline(device, &pd);
        require(pipeline, "blit pipeline");
        const auto layout = native_layout.groups[0];
        at1VkShaderModuleRelease(module);
        const auto rect = ps2::native_video::fit(width, height, false);
        const ps2::native_video::BlitParams blit{sw, sh, U(rect.width), U(rect.height), 0};
        const ps2::native_video::BlitParams marker{1, 1, 11, 9, 0};
        const std::vector<U> scene_pixels(std::size_t(sw) * sh, 0xff28a614);
        const U marker_pixel = 0xff2d17e8;
        auto make_group = [&](const ps2::native_video::BlitParams &params, const U *pixels, std::size_t bytes) {
            auto td = At1VkTextureDescriptor{};
            td.size = {params.source_width, params.source_height, 1};
            td.format = At1VkTextureFormat_RGBA8Unorm;
            td.usage = At1VkTextureUsage_Sampled | At1VkTextureUsage_TransferDst;
            auto source = at1VkDeviceCreateTexture(device, &td);
            require(source, "blit source texture");
            auto destination = At1VkImageSlice{}; destination.texture = source;
            const At1VkBufferPitch rows{0, td.size.width, td.size.height};
            at1VkUploadTexture(queue, &destination, pixels, bytes, &rows, &td.size);
            auto view = at1VkTextureAddRef(source);
            require(view, "blit source view");
            auto bd = At1VkBufferDescriptor{};
            const auto words=ps2::native_video::blit_uniform(params);
            bd.size = sizeof words; bd.usage = At1VkBufferUsage_Uniform | At1VkBufferUsage_TransferDst;
            auto uniform = at1VkDeviceCreateBuffer(device, &bd);
            require(uniform, "blit uniform");
            at1VkUploadBuffer(queue, uniform, 0, &words, sizeof words);
            At1VkDescriptorSetEntry be[] = {At1VkDescriptorSetEntry{}, At1VkDescriptorSetEntry{}};
            be[0].binding = 1; be[0].buffer = uniform; be[0].size = sizeof words;
            be[1].binding = 2; be[1].textureView = view;
            auto gd = At1VkDescriptorSetDescriptor{}; gd.layout = layout; gd.entryCount = std::size(be); gd.entries = be;
            auto group = at1VkDeviceCreateDescriptorSet(device, &gd);
            at1VkBufferRelease(uniform); at1VkTextureRelease(view); at1VkTextureRelease(source);
            require(group, "blit bind group");
            return group;
        };
        const auto scene_group = make_group(blit, scene_pixels.data(), scene_pixels.size() * sizeof(U));
        const auto marker_group = make_group(marker, &marker_pixel, sizeof marker_pixel);
        for (const U frame : {41u, 43u, 42u, 42u, 45u}) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            auto image = At1VkAcquiredImage{};
            at1VkSurfaceGetCurrentTexture(surface, true, &image);
            if (frame == 41) {
                std::cout << "first_acquire=" << image.status << std::endl;
            }
            require(image.texture && (image.status == At1VkAcquireResult_Ready ||
                                      image.status == At1VkAcquireResult_Suboptimal), "acquire");
            auto view = at1VkTextureAddRef(image.texture);
            auto ca = At1VkRenderPassColorAttachment{}; ca.view = view; ca.loadOp = At1VkLoadOp_Clear; ca.storeOp = At1VkStoreOp_Store;
            ca.clearValue = {0, 0, 0, 1};
            auto rd = At1VkRenderPassDescriptor{}; rd.colorAttachmentCount = 1; rd.colorAttachments = &ca;
            auto encoder = at1VkBeginEncoding(device);
            auto render = at1VkEncoderBeginRenderPass(encoder, &rd);
            at1VkRenderPassSetPipeline(render, pipeline);
            auto draw = [&](float x, float y, float w, float h, At1VkDescriptorSet group) {
                at1VkRenderPassSetViewport(render, x, y, w, h, 0, 1);
                at1VkRenderPassSetDescriptorSet(render, 0, group, 0, nullptr);
                at1VkRenderPassDraw(render, 3, 1, 0, 0);
            };
            draw(rect.x, rect.y, rect.width, rect.height, scene_group);
            draw(4, 6, 11, 9, marker_group); // post-scene overlay marker in a bar, not in source pixels
            at1VkRenderPassEnd(render);
            if (capture.armed()) capture.encode(device, encoder, image.texture, frame, blit, limits.maxBufferSize);
            auto cmd = at1VkEncoderFinish(encoder);
            const auto submission=at1VkSubmit(device, 1, &cmd);
            require(at1VkSurfacePresent(surface) == At1VkStatus_Success, "present");
            if (capture.pending()) capture.complete(device, submission, frame != 43); // explicit rejected-publication control
            at1VkCommandBufferRelease(cmd); at1VkEncoderRelease(encoder);
            at1VkTextureRelease(view); at1VkTextureRelease(image.texture);
        }
        at1VkDevicePoll(device, true, nullptr);
        require(!errors, "Vulkan validation errors");
        at1VkDescriptorSetRelease(scene_group); at1VkDescriptorSetRelease(marker_group);
        at1VkRenderPipelineRelease(pipeline);
        at1VkSurfaceUnconfigure(surface); at1VkSurfaceRelease(surface);
        DestroyWindow(hwnd);
        std::cout << "PASS vulkan drawable=" << width << 'x' << height << " api_errors=" << errors << '\n';
    } catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
