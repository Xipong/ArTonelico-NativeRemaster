// Windowless production scene WGSL offscreen readback with synthetic bindings.
#include <at1/vulkan.h>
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
constexpr std::array<unsigned, 3> words{120, 1, 4};
constexpr std::array<unsigned,8> slots{0,1,2,4,5,6,7,8};
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
void message(At1VkStringView s) { std::cerr.write(s.data, s.length) << '\n'; }
At1VkBuffer buffer(At1VkDevice d, unsigned size, At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
    At1VkBufferDescriptor desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size=size;desc.usage=usage;desc.memory=memory;
    return at1VkDeviceCreateBuffer(d, &desc);
}
}

int main(int argc, char **argv) try {
    check(argc==5, "usage: fixture SHADER INPUT READBACK vulkan|vulkan-cpu");

    const bool software = std::string(argv[4]) == "vulkan-cpu";
    auto id = AT1_VK_INSTANCE_DESCRIPTOR_INIT;

    id.flags = At1VkInstanceFlag_Validation;
    auto instance = at1VkCreateInstance(&id); check(instance, "instance");

    std::atomic<unsigned> errors{};
    At1VkDeviceDescriptor dd = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    dd.preference = software ? At1VkDevicePreference_Software : At1VkDevicePreference_HighPerformance;
    dd.uncapturedErrorCallbackInfo.userdata1 = &errors;
    dd.uncapturedErrorCallbackInfo.callback = [](At1VkDevice , At1VkErrorType, At1VkStringView m, void *p) {
        ++*static_cast<std::atomic<unsigned> *>(p); message(m);
    };
    auto d = at1VkCreateDevice(instance, &dd); check(d, "device");
    At1VkDeviceInfo info = AT1_VK_DEVICE_INFO_INIT; at1VkDeviceGetInfo(d, &info);
    check(!software || info.deviceType == At1VkDeviceType_CPU, "expected Vulkan CPU adapter");
    std::cout << "adapter="; std::cout.write(info.device.data, info.device.length);
    std::cout << " backend=" << argv[4] << '\n';

    std::ifstream shader_file(argv[1], std::ios::binary);
    std::string shader{std::istreambuf_iterator<char>(shader_file), {}};
    check(!shader.empty(), "shader read failed");
    At1VkShaderModuleDescriptor md = AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = {shader.data(), shader.size()};
    auto module = at1VkCompileShader(d, &md); check(module && !errors, "WGSL module rejected");
    At1VkDescriptorSetLayoutEntry entries[slots.size()]; At1VkDescriptorSetEntry bindings[slots.size()];
    At1VkBuffer buffers[words.size()];
    for (unsigned i=0; i<slots.size(); ++i) {
        entries[i] = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT; entries[i].binding = slots[i];
        entries[i].visibility = At1VkShaderStage_Fragment;
        bindings[i] = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT; bindings[i].binding = slots[i];
        if(slots[i]==5) {
            entries[i].kind=At1VkBinding_FilteringSampler;
        } else if (i>=words.size()) {
            entries[i].kind=slots[i]==8 ? At1VkBinding_UintImage :
                slots[i]==4 ? At1VkBinding_FloatImage : At1VkBinding_UnfilterableFloatImage;
            entries[i].viewDimension = At1VkTextureViewDimension_2D;
        } else {
            const bool uniform = i==2;
            if (uniform) entries[i].visibility |= At1VkShaderStage_Vertex;
            entries[i].kind = uniform ? At1VkBinding_UniformBuffer : At1VkBinding_ReadOnlyStorageBuffer;
            bindings[i].size = words[i]*4;
            bindings[i].buffer = buffers[i] = buffer(d, words[i]*4, At1VkBufferUsage_CopyDst |
                                                      (uniform ? At1VkBufferUsage_Uniform : At1VkBufferUsage_Storage));
        }
    }
    At1VkDescriptorSetLayoutDescriptor ld = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT; ld.entryCount = slots.size(); ld.entries = entries;
    auto layout = at1VkDeviceCreateDescriptorSetLayout(d, &ld);
    At1VkPipelineLayoutDescriptor pld = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT; pld.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t); pld.descriptorSetLayoutCount = 1; pld.descriptorSetLayouts = &layout;
    auto pl = at1VkDeviceCreatePipelineLayout(d, &pld);
    At1VkVertexAttribute attrs[6];
    const At1VkVertexFormat formats[]{At1VkVertexFormat_Float32x2,At1VkVertexFormat_Float32,At1VkVertexFormat_Float32x4,
                                    At1VkVertexFormat_Float32x3,At1VkVertexFormat_Float32,At1VkVertexFormat_Uint32};
    const unsigned offsets[]{0,8,12,28,40,44};
    for (unsigned i=0; i<6; ++i) {
        attrs[i] = AT1_VK_VERTEX_ATTRIBUTE_INIT; attrs[i].format = formats[i]; attrs[i].offset = offsets[i]; attrs[i].shaderLocation = i;
    }
    At1VkVertexBufferLayout vb = AT1_VK_VERTEX_BUFFER_LAYOUT_INIT;
    vb.arrayStride = 48; vb.stepMode = At1VkVertexStepMode_Vertex; vb.attributeCount = 6; vb.attributes = attrs;
    At1VkColorTargetState colors[]{AT1_VK_COLOR_TARGET_STATE_INIT, AT1_VK_COLOR_TARGET_STATE_INIT};
    colors[0].format = At1VkTextureFormat_RGBA8Unorm;
    colors[1].format = At1VkTextureFormat_R32Uint;
    At1VkFragmentState fs = AT1_VK_FRAGMENT_STATE_INIT;
    fs.module = module; fs.entryPoint = At1VkStringView{"fs", 2}; fs.targetCount = std::size(colors); fs.targets = colors;
    At1VkRenderPipelineDescriptor pd = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.layout = pl; pd.vertex.module = module; pd.vertex.entryPoint = At1VkStringView{"vs", 2};
    pd.vertex.bufferCount = 1; pd.vertex.buffers = &vb; pd.fragment = &fs;
    pd.nativeRaster=true;
    const auto program=at1VkDeviceCreateRenderPipeline(d,&pd);
    check(program,"native raster program creation failed");
    At1VkRenderPipeline pipes[2];
    for(unsigned i=0;i<2;++i) {
        At1VkRasterMaterialState material{};
        material.parameters[2]=i;material.parameters[15]=4;
        material.depthCompare=At1VkCompareFunction_Always;
        material.colorCount=std::size(colors);material.colors=colors;
        pipes[i]=at1VkCreateRasterMaterial(program,&material);
    }
    at1VkRenderPipelineRelease(program);
    check(pipes[0] && pipes[1] && !errors, "production pipeline creation failed");
    const At1VkExtent3D extent{side,side,1};
    At1VkTextureDescriptor td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.format = colors[0].format; td.size = extent;
    td.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst;
    auto feedback = at1VkDeviceCreateTexture(d, &td);
    bindings[5].textureView=bindings[6].textureView=at1VkTextureCreateView(feedback);
    td.format = colors[1].format;
    auto previous_depth = at1VkDeviceCreateTexture(d, &td);
    bindings[7].textureView=at1VkTextureCreateView(previous_depth);
    td.usage = At1VkTextureUsage_RenderAttachment | At1VkTextureUsage_CopySrc;
    auto exact_depth = at1VkDeviceCreateTexture(d, &td);
    auto exact_depth_view = at1VkTextureCreateView(exact_depth);
    td.format = colors[0].format;
    auto target = at1VkDeviceCreateTexture(d, &td); auto target_view = at1VkTextureCreateView(target);
    At1VkDescriptorSetDescriptor gd = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    gd.layout = layout; gd.entryCount = slots.size(); gd.entries = bindings;

    auto vertices = buffer(d, 6*48, At1VkBufferUsage_Vertex | At1VkBufferUsage_CopyDst);
    auto readback = buffer(d, side*row, At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    At1VkTexelCopyTextureInfo src = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture = target;
    At1VkTexelCopyBufferInfo dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = readback; dst.layout.bytesPerRow = row; dst.layout.rowsPerImage = side;
    std::ifstream input(argv[2], std::ios::binary);
    std::ofstream output(argv[3], std::ios::binary);
    const auto read = [&](auto *p, unsigned size) { check(bool(input.read(reinterpret_cast<char *>(p), size)), "fixture packet read"); };
    std::array<char, side*side*4> feedback_data;
    read(feedback_data.data(), feedback_data.size());
    At1VkTexelCopyTextureInfo fb = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT; fb.texture = feedback;
    At1VkTexelCopyBufferLayout fb_layout = AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    fb_layout.bytesPerRow = side*4; fb_layout.rowsPerImage = side;
    at1VkUploadTexture(d, &fb, feedback_data.data(), feedback_data.size(), &fb_layout, &extent);
    unsigned cases; read(&cases, 4);
    for (unsigned k=0; k<cases; ++k) {
        unsigned hd; read(&hd, 4); check(hd<=1, "fixture source kind");
        unsigned source_side;
        read(&source_side, 4);
        bindings[5].textureView=bindings[6].textureView;
        At1VkTexture source{};
        At1VkTextureView source_view{};
        if (source_side) {
            check(source_side <= 40, "fixture source extent");
            const At1VkExtent3D source_extent{source_side, source_side, 1};
            auto source_desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
            source_desc.size = source_extent;
            source_desc.format = At1VkTextureFormat_RGBA8Unorm;
            source_desc.usage = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst;
            source = at1VkDeviceCreateTexture(d, &source_desc);
            source_view = at1VkTextureCreateView(source);
            auto source_copy = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
            source_copy.texture = source;
            auto source_layout = AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            source_layout.bytesPerRow = source_side * 4;
            source_layout.rowsPerImage = source_side;
            std::vector<char> image(source_side * source_side * 4);
            read(image.data(), image.size());
            at1VkUploadTexture(d, &source_copy, image.data(), image.size(), &source_layout, &source_extent);
            bindings[5].textureView=source_view;
        }
        std::array<char, 6*48> v;
        read(v.data(), v.size()); at1VkUploadBuffer(d, vertices, 0, v.data(), v.size());
        std::array<std::uint32_t,120> setups;
        read(setups.data(),sizeof setups);
        at1VkUploadBuffer(d,buffers[0],0,setups.data(),sizeof setups);
        for(unsigned i=1;i<words.size();++i) {
            std::vector<char> data(words[i]*4);read(data.data(),data.size());
            at1VkUploadBuffer(d,buffers[i],0,data.data(),data.size());
        }
        const At1VkExtent3D image_extent{8,8,1};
        auto image_desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        image_desc.size=image_extent;
        image_desc.format=At1VkTextureFormat_RGBA8Unorm;
        image_desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
        const auto image=at1VkDeviceCreateTexture(d,&image_desc);
        bindings[3].textureView=at1VkTextureCreateView(image);
        std::array<std::uint32_t,64> image_texels;
        read(image_texels.data(),sizeof image_texels);
        auto copy=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        copy.texture=image;
        const auto image_layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        at1VkUploadTexture(d,&copy,image_texels.data(),sizeof image_texels,&image_layout,&image_extent);
        auto sampler=AT1_VK_SAMPLER_DESCRIPTOR_INIT;
        sampler.minFilter=sampler.magFilter=At1VkFilterMode_Linear;
        sampler.addressModeU=At1VkAddressMode_Repeat;
        sampler.addressModeV=setups[67]&(1u<<26) ? At1VkAddressMode_ClampToEdge : At1VkAddressMode_Repeat;
        bindings[4].sampler=at1VkDeviceCreateSampler(d,&sampler);
        const auto case_group=at1VkDeviceCreateDescriptorSet(d,&gd);
        check(case_group,"case source bind group");
        auto encoder = at1VkBeginEncoding(d);
        At1VkRenderPassColorAttachment attachments[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                      AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        attachments[0].view = target_view; attachments[1].view = exact_depth_view;
        for (auto &a : attachments) {
            a.loadOp = At1VkLoadOp_Clear;
            a.storeOp = At1VkStoreOp_Store;
        }
        At1VkRenderPassDescriptor rp = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = std::size(attachments); rp.colorAttachments = attachments;
        auto pass = at1VkEncoderBeginRenderPass(encoder, &rp);
        at1VkRenderPassSetPipeline(pass, pipes[hd]); at1VkRenderPassSetDescriptorSet(pass, 0, case_group, 0, nullptr);
        at1VkRenderPassSetVertexBuffer(pass, 0, vertices, 0, 6*48);
        at1VkRenderPassDraw(pass, 6, 1, 0, 0); at1VkRenderPassEnd(pass);
        at1VkEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
        auto command=at1VkEncoderFinish(encoder);
        const auto producing=at1VkSubmit(d,1,&command);check(producing,"offscreen submit failed");
        at1VkDevicePoll(d,true,&producing);
        check(at1VkBufferInvalidate(readback,0,side*row) && !errors,"invalidate offscreen readback");
        const auto data=static_cast<const char *>(at1VkBufferHostPointer(readback));
        check(data,"readback pointer");
        for(unsigned y=0;y<side;++y)output.write(data+y*row,side*4);
        at1VkCommandBufferRelease(command);
        at1VkRenderPassRelease(pass); at1VkEncoderRelease(encoder);
        at1VkDescriptorSetRelease(case_group);
        at1VkSamplerRelease(bindings[4].sampler);
        at1VkTextureViewRelease(bindings[3].textureView);
        at1VkTextureRelease(image);
        if (source) {
            at1VkTextureViewRelease(source_view);
            at1VkTextureRelease(source);
        }
    }
    check(output && input.peek()==EOF && !errors, "offscreen readback file");
    std::cout << "PASS PC scene shader cases=" << cases << " validation_errors=" << errors << '\n';
    return 0;
} catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
