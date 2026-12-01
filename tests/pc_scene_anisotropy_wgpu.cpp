// Windowless production scene WGSL offscreen readback with synthetic bindings.
#include <at1/hal.h>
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
constexpr std::array<unsigned, 3> words{120, 72, 4};
constexpr std::array<unsigned,8> slots{0,1,2,4,5,6,7,8};
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
void message(At1HalStringView s) { std::cerr.write(s.data, s.length) << '\n'; }
At1HalBuffer buffer(At1HalDevice d, unsigned size, At1HalBufferUsage usage) {
    At1HalBufferDescriptor desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    desc.size = size; desc.usage = usage;
    return at1HalDeviceCreateBuffer(d, &desc);
}
}

int main(int argc, char **argv) try {
    check(argc==5, "usage: fixture SHADER INPUT READBACK vulkan|dx12|vulkan-cpu");
    const bool dx12 = std::string(argv[4]) == "dx12";
    const bool software = std::string(argv[4]) == "vulkan-cpu";
    auto id = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
    id.backends = dx12 ? At1HalInstanceBackend_DX12 : At1HalInstanceBackend_Vulkan;
    id.flags = At1HalInstanceFlag_Validation;
    auto instance = at1HalCreateContext(&id); check(instance, "instance");
    At1HalAdapterOptions options = AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.backendType = dx12 ? At1HalBackendType_D3D12 : At1HalBackendType_Vulkan;
    options.forceFallbackAdapter = software;
    auto adapter = at1HalSelectAdapter(instance, &options);
    check(adapter, "adapter");
    At1HalAdapterInfo info = AT1_HAL_ADAPTER_INFO_INIT; at1HalAdapterGetInfo(adapter, &info);
    check(!software || info.adapterType == At1HalAdapterType_CPU, "expected Vulkan CPU adapter");
    std::cout << "adapter="; std::cout.write(info.device.data, info.device.length);
    std::cout << " backend=" << argv[4] << '\n';
    at1HalAdapterInfoFreeMembers(info);
    std::atomic<unsigned> errors{};
    At1HalDeviceDescriptor dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    dd.uncapturedErrorCallbackInfo.userdata1 = &errors;
    dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType, At1HalStringView m, void *p) {
        ++*static_cast<std::atomic<unsigned> *>(p); message(m);
    };
    auto d = at1HalOpenDevice(adapter, &dd); check(d, "device");
    auto q = at1HalDeviceGetQueue(d);
    std::ifstream shader_file(argv[1], std::ios::binary);
    std::string shader{std::istreambuf_iterator<char>(shader_file), {}};
    check(!shader.empty(), "shader read failed");
    At1HalShaderModuleDescriptor md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = {shader.data(), shader.size()};
    auto module = at1HalCompileShader(d, &md); check(module && !errors, "WGSL module rejected");
    At1HalBindGroupLayoutEntry entries[slots.size()]; At1HalBindGroupEntry bindings[slots.size()];
    At1HalBuffer buffers[words.size()];
    for (unsigned i=0; i<slots.size(); ++i) {
        entries[i] = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT; entries[i].binding = slots[i];
        entries[i].visibility = At1HalShaderStage_Fragment;
        bindings[i] = AT1_HAL_BIND_GROUP_ENTRY_INIT; bindings[i].binding = slots[i];
        if(slots[i]==5) {
            entries[i].sampler.type=At1HalSamplerBindingType_Filtering;
        } else if (i>=words.size()) {
            entries[i].texture.sampleType=slots[i]==8 ? At1HalTextureSampleType_Uint :
                slots[i]==4 ? At1HalTextureSampleType_Float : At1HalTextureSampleType_UnfilterableFloat;
            entries[i].texture.viewDimension = At1HalTextureViewDimension_2D;
        } else {
            const bool uniform = i==2;
            if (uniform) entries[i].visibility |= At1HalShaderStage_Vertex;
            entries[i].buffer.type = uniform ? At1HalBufferBindingType_Uniform : At1HalBufferBindingType_ReadOnlyStorage;
            bindings[i].size = words[i]*4;
            bindings[i].buffer = buffers[i] = buffer(d, words[i]*4, At1HalBufferUsage_CopyDst |
                                                      (uniform ? At1HalBufferUsage_Uniform : At1HalBufferUsage_Storage));
        }
    }
    At1HalBindGroupLayoutDescriptor ld = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT; ld.entryCount = slots.size(); ld.entries = entries;
    auto layout = at1HalDeviceCreateBindGroupLayout(d, &ld);
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT; pld.bindGroupLayoutCount = 1; pld.bindGroupLayouts = &layout;
    auto pl = at1HalDeviceCreatePipelineLayout(d, &pld);
    At1HalVertexAttribute attrs[6];
    const At1HalVertexFormat formats[]{At1HalVertexFormat_Float32x2,At1HalVertexFormat_Float32,At1HalVertexFormat_Float32x4,
                                    At1HalVertexFormat_Float32x3,At1HalVertexFormat_Float32,At1HalVertexFormat_Uint32};
    const unsigned offsets[]{0,8,12,28,40,44};
    for (unsigned i=0; i<6; ++i) {
        attrs[i] = AT1_HAL_VERTEX_ATTRIBUTE_INIT; attrs[i].format = formats[i]; attrs[i].offset = offsets[i]; attrs[i].shaderLocation = i;
    }
    At1HalVertexBufferLayout vb = AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
    vb.arrayStride = 48; vb.stepMode = At1HalVertexStepMode_Vertex; vb.attributeCount = 6; vb.attributes = attrs;
    At1HalColorTargetState colors[]{AT1_HAL_COLOR_TARGET_STATE_INIT, AT1_HAL_COLOR_TARGET_STATE_INIT};
    colors[0].format = At1HalTextureFormat_RGBA8Unorm;
    colors[1].format = At1HalTextureFormat_R32Uint;
    At1HalFragmentState fs = AT1_HAL_FRAGMENT_STATE_INIT;
    fs.module = module; fs.entryPoint = At1HalStringView{"fs", 2}; fs.targetCount = std::size(colors); fs.targets = colors;
    auto constant=AT1_HAL_CONSTANT_ENTRY_INIT;
    constant.key={"PC_SCENE_RGBA8",14};
    fs.constantCount=1;fs.constants=&constant;
    At1HalRenderPipelineDescriptor pd = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.layout = pl; pd.vertex.module = module; pd.vertex.entryPoint = At1HalStringView{"vs", 2};
    pd.vertex.bufferCount = 1; pd.vertex.buffers = &vb; pd.fragment = &fs;
    At1HalRenderPipeline pipes[2];
    for (unsigned i=0; i<2; ++i) { constant.value=i; pipes[i] = at1HalDeviceCreateRenderPipeline(d, &pd); }
    check(pipes[0] && pipes[1] && !errors, "production pipeline creation failed");
    const At1HalExtent3D extent{side,side,1};
    At1HalTextureDescriptor td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.format = colors[0].format; td.size = extent;
    td.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
    auto feedback = at1HalDeviceCreateTexture(d, &td);
    bindings[5].textureView=bindings[6].textureView=at1HalTextureCreateView(feedback,nullptr);
    td.format = colors[1].format;
    auto previous_depth = at1HalDeviceCreateTexture(d, &td);
    bindings[7].textureView=at1HalTextureCreateView(previous_depth,nullptr);
    td.usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc;
    auto exact_depth = at1HalDeviceCreateTexture(d, &td);
    auto exact_depth_view = at1HalTextureCreateView(exact_depth, nullptr);
    td.format = colors[0].format;
    auto target = at1HalDeviceCreateTexture(d, &td); auto target_view = at1HalTextureCreateView(target, nullptr);
    At1HalBindGroupDescriptor gd = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout = layout; gd.entryCount = slots.size(); gd.entries = bindings;

    auto vertices = buffer(d, 6*48, At1HalBufferUsage_Vertex | At1HalBufferUsage_CopyDst);
    auto readback = buffer(d, side*row, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    At1HalTexelCopyTextureInfo src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture = target;
    At1HalTexelCopyBufferInfo dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = readback; dst.layout.bytesPerRow = row; dst.layout.rowsPerImage = side;
    std::ifstream input(argv[2], std::ios::binary);
    std::ofstream output(argv[3], std::ios::binary);
    const auto read = [&](auto *p, unsigned size) { check(bool(input.read(reinterpret_cast<char *>(p), size)), "fixture packet read"); };
    std::array<char, side*side*4> feedback_data;
    read(feedback_data.data(), feedback_data.size());
    At1HalTexelCopyTextureInfo fb = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; fb.texture = feedback;
    At1HalTexelCopyBufferLayout fb_layout = AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    fb_layout.bytesPerRow = side*4; fb_layout.rowsPerImage = side;
    at1HalQueueWriteTexture(q, &fb, feedback_data.data(), feedback_data.size(), &fb_layout, &extent);
    unsigned cases; read(&cases, 4);
    for (unsigned k=0; k<cases; ++k) {
        unsigned hd; read(&hd, 4); check(hd<=1, "fixture source kind");
        unsigned source_side;
        read(&source_side, 4);
        bindings[5].textureView=bindings[6].textureView;
        At1HalTexture source{};
        At1HalTextureView source_view{};
        if (source_side) {
            check(source_side <= 40, "fixture source extent");
            const At1HalExtent3D source_extent{source_side, source_side, 1};
            auto source_desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            source_desc.size = source_extent;
            source_desc.format = At1HalTextureFormat_RGBA8Unorm;
            source_desc.usage = At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopyDst;
            source = at1HalDeviceCreateTexture(d, &source_desc);
            source_view = at1HalTextureCreateView(source, nullptr);
            auto source_copy = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            source_copy.texture = source;
            auto source_layout = AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            source_layout.bytesPerRow = source_side * 4;
            source_layout.rowsPerImage = source_side;
            std::vector<char> image(source_side * source_side * 4);
            read(image.data(), image.size());
            at1HalQueueWriteTexture(q, &source_copy, image.data(), image.size(), &source_layout, &source_extent);
            bindings[5].textureView=source_view;
        }
        std::array<char, 6*48> v;
        read(v.data(), v.size()); at1HalQueueWriteBuffer(q, vertices, 0, v.data(), v.size());
        std::array<std::uint32_t,120> setups;
        read(setups.data(),sizeof setups);
        at1HalQueueWriteBuffer(q,buffers[0],0,setups.data(),sizeof setups);
        for(unsigned i=1;i<words.size();++i) {
            std::vector<char> data(words[i]*4);read(data.data(),data.size());
            at1HalQueueWriteBuffer(q,buffers[i],0,data.data(),data.size());
        }
        const At1HalExtent3D image_extent{8,8,1};
        auto image_desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        image_desc.size=image_extent;
        image_desc.format=At1HalTextureFormat_RGBA8Unorm;
        image_desc.usage=At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
        const auto image=at1HalDeviceCreateTexture(d,&image_desc);
        bindings[3].textureView=at1HalTextureCreateView(image,nullptr);
        std::array<std::uint32_t,64> image_texels;
        read(image_texels.data(),sizeof image_texels);
        auto copy=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        copy.texture=image;
        const auto image_layout=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        at1HalQueueWriteTexture(q,&copy,image_texels.data(),sizeof image_texels,&image_layout,&image_extent);
        auto sampler=AT1_HAL_SAMPLER_DESCRIPTOR_INIT;
        sampler.minFilter=sampler.magFilter=At1HalFilterMode_Linear;
        sampler.addressModeU=At1HalAddressMode_Repeat;
        sampler.addressModeV=setups[67]&(1u<<26) ? At1HalAddressMode_ClampToEdge : At1HalAddressMode_Repeat;
        bindings[4].sampler=at1HalDeviceCreateSampler(d,&sampler);
        const auto case_group=at1HalDeviceCreateBindGroup(d,&gd);
        check(case_group,"case source bind group");
        auto encoder = at1HalBeginEncoding(d, nullptr);
        At1HalRenderPassColorAttachment attachments[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                      AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        attachments[0].view = target_view; attachments[1].view = exact_depth_view;
        for (auto &a : attachments) {
            a.loadOp = At1HalLoadOp_Clear;
            a.storeOp = At1HalStoreOp_Store;
        }
        At1HalRenderPassDescriptor rp = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = std::size(attachments); rp.colorAttachments = attachments;
        auto pass = at1HalEncoderBeginRenderPass(encoder, &rp);
        at1HalRenderPassSetPipeline(pass, pipes[hd]); at1HalRenderPassSetBindGroup(pass, 0, case_group, 0, nullptr);
        at1HalRenderPassSetVertexBuffer(pass, 0, vertices, 0, 6*48);
        at1HalRenderPassDraw(pass, 6, 1, 0, 0); at1HalRenderPassEnd(pass);
        at1HalEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
        auto command = at1HalEncoderFinish(encoder, nullptr); at1HalSubmit(q, 1, &command);
        struct Map { At1HalMapAsyncStatus status{}; bool done{}; } map;
        At1HalBufferMapCallbackInfo cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.userdata1 = &map;
        cb.callback = [](At1HalMapAsyncStatus s, At1HalStringView, void *p) { *static_cast<Map *>(p) = {s,true}; };
        at1HalBufferMapAsync(readback, At1HalMapMode_Read, 0, side*row, cb);
        at1HalDevicePoll(d, true, nullptr);
        check(map.done && map.status==At1HalMapAsyncStatus_Success && !errors, "offscreen submit/map failed");
        auto data = static_cast<const char *>(at1HalBufferGetConstMappedRange(readback, 0, side*row));
        check(data, "mapped range");
        for (unsigned y=0; y<side; ++y) output.write(data+y*row,side*4);
        at1HalBufferUnmap(readback); at1HalCommandBufferRelease(command);
        at1HalRenderPassRelease(pass); at1HalEncoderRelease(encoder);
        at1HalBindGroupRelease(case_group);
        at1HalSamplerRelease(bindings[4].sampler);
        at1HalTextureViewRelease(bindings[3].textureView);
        at1HalTextureRelease(image);
        if (source) {
            at1HalTextureViewRelease(source_view);
            at1HalTextureRelease(source);
        }
    }
    check(output && input.peek()==EOF && !errors, "offscreen readback file");
    std::cout << "PASS PC scene shader cases=" << cases << " validation_errors=" << errors << '\n';
    return 0;
} catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
