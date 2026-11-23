// Windowless production scene WGSL offscreen readback with synthetic bindings.
#include <webgpu/wgpu.h>
#include <array>
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr unsigned side = 16, row = 256;
constexpr std::array<unsigned, 6> words{96, 72, 4, 64*25, 64, 512};
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
void message(WGPUStringView s) { std::cerr.write(s.data, s.length) << '\n'; }
WGPUBuffer buffer(WGPUDevice d, unsigned size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size = size; desc.usage = usage;
    return wgpuDeviceCreateBuffer(d, &desc);
}
}

int main(int argc, char **argv) try {
    check(argc == 5, "usage: fixture SHADER INPUT READBACK vulkan|dx12|vulkan-cpu");
    const bool dx12 = std::string(argv[4]) == "dx12";
    const bool software = std::string(argv[4]) == "vulkan-cpu";
    WGPUInstanceExtras extras{};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = dx12 ? WGPUInstanceBackend_DX12 : WGPUInstanceBackend_Vulkan;
    extras.flags = WGPUInstanceFlag_Validation;
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT; id.nextInChain = &extras.chain;
    auto instance = wgpuCreateInstance(&id); check(instance, "instance");
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.backendType = dx12 ? WGPUBackendType_D3D12 : WGPUBackendType_Vulkan;
    options.forceFallbackAdapter = software;
    struct Adapter { WGPUAdapter handle{}; std::atomic<bool> done{}; } adapter;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowProcessEvents; acb.userdata1 = &adapter;
    acb.callback = [](WGPURequestAdapterStatus s, WGPUAdapter a, WGPUStringView m, void *p, void *) {
        auto &r = *static_cast<Adapter *>(p);
        if (s == WGPURequestAdapterStatus_Success) r.handle = a; else message(m);
        r.done = true;
    };
    wgpuInstanceRequestAdapter(instance, &options, acb);
    const auto wait = [&](const auto &r) {
        while (!r.done) { wgpuInstanceProcessEvents(instance); std::this_thread::yield(); }
    };
    wait(adapter); check(adapter.handle, "adapter");
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT; wgpuAdapterGetInfo(adapter.handle, &info);
    check(!software || info.adapterType == WGPUAdapterType_CPU, "expected Vulkan CPU adapter");
    std::cout << "adapter="; std::cout.write(info.device.data, info.device.length);
    std::cout << " backend=" << argv[4] << '\n';
    wgpuAdapterInfoFreeMembers(info);
    const WGPUFeatureName dual_feature = WGPUFeatureName_DualSourceBlending;
    const bool dual = wgpuAdapterHasFeature(adapter.handle, dual_feature);
    std::atomic<unsigned> errors{};
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredFeatureCount = dual; dd.requiredFeatures = dual ? &dual_feature : nullptr;
    dd.uncapturedErrorCallbackInfo.userdata1 = &errors;
    dd.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView m, void *p, void *) {
        ++*static_cast<std::atomic<unsigned> *>(p); message(m);
    };
    struct Device { WGPUDevice handle{}; std::atomic<bool> done{}; } device;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowProcessEvents; dcb.userdata1 = &device;
    dcb.callback = [](WGPURequestDeviceStatus s, WGPUDevice d, WGPUStringView m, void *p, void *) {
        auto &r = *static_cast<Device *>(p);
        if (s == WGPURequestDeviceStatus_Success) r.handle = d; else message(m);
        r.done = true;
    };
    wgpuAdapterRequestDevice(adapter.handle, &dd, dcb);
    wait(device); auto d = device.handle; check(d, "device");
    auto q = wgpuDeviceGetQueue(d);
    std::ifstream shader_file(argv[1], std::ios::binary);
    std::string shader{std::istreambuf_iterator<char>(shader_file), {}};
    check(!shader.empty(), "shader read failed");
    if (dual) shader.insert(0, "enable dual_source_blending;\n");
    else {
        auto b = shader.find("//DUAL_BEGIN"), e = shader.find("//DUAL_END");
        check(b < e && e < shader.size(), "dual feature markers");
        shader.erase(b, e-b);
    }
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT; source.code = {shader.data(), shader.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain = &source.chain;
    auto module = wgpuDeviceCreateShaderModule(d, &md); check(module && !errors, "WGSL module rejected");
    WGPUBindGroupLayoutEntry entries[7]; WGPUBindGroupEntry bindings[7]; WGPUBuffer buffers[6];
    for (unsigned i=0; i<7; ++i) {
        entries[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT; entries[i].binding = i;
        entries[i].visibility = WGPUShaderStage_Fragment;
        bindings[i] = WGPU_BIND_GROUP_ENTRY_INIT; bindings[i].binding = i;
        if (i==6) {
            entries[i].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
            entries[i].texture.viewDimension = WGPUTextureViewDimension_2D;
        } else {
            const bool uniform = i==2;
            if (uniform) entries[i].visibility |= WGPUShaderStage_Vertex;
            entries[i].buffer.type = uniform ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_ReadOnlyStorage;
            bindings[i].size = words[i]*4;
            bindings[i].buffer = buffers[i] = buffer(d, words[i]*4, WGPUBufferUsage_CopyDst |
                                                      (uniform ? WGPUBufferUsage_Uniform : WGPUBufferUsage_Storage));
        }
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT; ld.entryCount = 7; ld.entries = entries;
    auto layout = wgpuDeviceCreateBindGroupLayout(d, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT; pld.bindGroupLayoutCount = 1; pld.bindGroupLayouts = &layout;
    auto pl = wgpuDeviceCreatePipelineLayout(d, &pld);
    WGPUVertexAttribute attrs[6];
    const WGPUVertexFormat formats[]{WGPUVertexFormat_Float32x2,WGPUVertexFormat_Float32,WGPUVertexFormat_Float32x4,
                                    WGPUVertexFormat_Float32x3,WGPUVertexFormat_Float32,WGPUVertexFormat_Uint32};
    const unsigned offsets[]{0,8,12,28,40,44};
    for (unsigned i=0; i<6; ++i) {
        attrs[i] = WGPU_VERTEX_ATTRIBUTE_INIT; attrs[i].format = formats[i]; attrs[i].offset = offsets[i]; attrs[i].shaderLocation = i;
    }
    WGPUVertexBufferLayout vb = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vb.arrayStride = 48; vb.stepMode = WGPUVertexStepMode_Vertex; vb.attributeCount = 6; vb.attributes = attrs;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT; color.format = WGPUTextureFormat_RGBA8Unorm;
    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = module; fs.entryPoint = WGPUStringView{"fs", 2}; fs.targetCount = 1; fs.targets = &color;
    WGPUConstantEntry hc = WGPU_CONSTANT_ENTRY_INIT; hc.key = WGPUStringView{"PC_SCENE_RGBA8", 14};
    fs.constantCount = 1; fs.constants = &hc;
    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.layout = pl; pd.vertex.module = module; pd.vertex.entryPoint = WGPUStringView{"vs", 2};
    pd.vertex.bufferCount = 1; pd.vertex.buffers = &vb; pd.fragment = &fs;
    WGPURenderPipeline pipes[2];
    for (unsigned i=0; i<2; ++i) { hc.value = i; pipes[i] = wgpuDeviceCreateRenderPipeline(d, &pd); }
    check(pipes[0] && pipes[1] && !errors, "production pipeline creation failed");
    const WGPUExtent3D extent{side,side,1};
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D; td.format = color.format; td.size = extent;
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    auto feedback = wgpuDeviceCreateTexture(d, &td);
    bindings[6].textureView = wgpuTextureCreateView(feedback, nullptr);
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
    auto target = wgpuDeviceCreateTexture(d, &td); auto target_view = wgpuTextureCreateView(target, nullptr);
    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT; gd.layout = layout; gd.entryCount = 7; gd.entries = bindings;
    auto group = wgpuDeviceCreateBindGroup(d, &gd);
    auto vertices = buffer(d, 6*48, WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    auto readback = buffer(d, side*row, WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead);
    WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture = target;
    WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = readback; dst.layout.bytesPerRow = row; dst.layout.rowsPerImage = side;
    std::ifstream input(argv[2], std::ios::binary);
    std::ofstream output(argv[3], std::ios::binary);
    const auto read = [&](auto *p, unsigned size) { check(bool(input.read(reinterpret_cast<char *>(p), size)), "fixture packet read"); };
    std::array<char, side*side*4> feedback_data;
    read(feedback_data.data(), feedback_data.size());
    WGPUTexelCopyTextureInfo fb = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; fb.texture = feedback;
    WGPUTexelCopyBufferLayout fb_layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    fb_layout.bytesPerRow = side*4; fb_layout.rowsPerImage = side;
    wgpuQueueWriteTexture(q, &fb, feedback_data.data(), feedback_data.size(), &fb_layout, &extent);
    unsigned cases; read(&cases, 4);
    for (unsigned k=0; k<cases; ++k) {
        unsigned hd; read(&hd, 4); check(hd<=1, "fixture source kind");
        std::array<char, 6*48> v;
        read(v.data(), v.size()); wgpuQueueWriteBuffer(q, vertices, 0, v.data(), v.size());
        for (unsigned i=0; i<6; ++i) {
            std::vector<char> data(words[i]*4); read(data.data(), data.size());
            wgpuQueueWriteBuffer(q, buffers[i], 0, data.data(), data.size());
        }
        auto encoder = wgpuDeviceCreateCommandEncoder(d, nullptr);
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = target_view; ca.loadOp = WGPULoadOp_Clear; ca.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT; rp.colorAttachmentCount = 1; rp.colorAttachments = &ca;
        auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &rp);
        wgpuRenderPassEncoderSetPipeline(pass, pipes[hd]); wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertices, 0, 6*48);
        wgpuRenderPassEncoderDraw(pass, 6, 1, 0, 0); wgpuRenderPassEncoderEnd(pass);
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
        auto command = wgpuCommandEncoderFinish(encoder, nullptr); wgpuQueueSubmit(q, 1, &command);
        struct Map { WGPUMapAsyncStatus status{}; bool done{}; } map;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents; cb.userdata1 = &map;
        cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) { *static_cast<Map *>(p) = {s,true}; };
        wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, side*row, cb);
        wgpuDevicePoll(d, true, nullptr); wgpuInstanceProcessEvents(instance);
        check(map.done && map.status==WGPUMapAsyncStatus_Success && !errors, "offscreen submit/map failed");
        auto data = static_cast<const char *>(wgpuBufferGetConstMappedRange(readback, 0, side*row));
        check(data, "mapped range");
        for (unsigned y=0; y<side; ++y) output.write(data+y*row,side*4);
        wgpuBufferUnmap(readback); wgpuCommandBufferRelease(command);
        wgpuRenderPassEncoderRelease(pass); wgpuCommandEncoderRelease(encoder);
    }
    check(output && input.peek()==EOF && !errors, "offscreen readback file");
    std::cout << "PASS PC scene shader cases=" << cases << " dual=" << dual << " validation_errors=" << errors << '\n';
    return 0;
} catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
