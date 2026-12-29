// Windowless production native shader offscreen readback with synthetic bindings.
#include <at1/vulkan.h>
#include <at1/texture_sampling.hpp>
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
constexpr unsigned setup_words = 44;
constexpr std::array<unsigned, 3> words{2 * setup_words, 1, 4};
constexpr std::array<unsigned,8> slots{0,1,2,4,5,6,7,8};
void check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
void message(At1VkText s) { std::cerr.write(s.data, s.length) << '\n'; }
At1VkBuffer buffer(At1VkDevice d, unsigned size, At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
    At1VkBufferDescriptor desc = At1VkBufferDescriptor{};
    desc.size=size;desc.usage=usage;desc.memory=memory;
    return at1VkDeviceCreateBuffer(d, &desc);
}
}

int main(int argc, char **argv) try {
    check(argc==4, "usage: fixture INPUT READBACK vulkan|vulkan-cpu");

    const bool software = std::string(argv[3]) == "vulkan-cpu";
    auto id = At1VkInstanceDescriptor{};

    id.flags = At1VkInstanceFlag_Validation;
    auto instance = at1VkCreateInstance(&id); check(instance, "instance");

    std::atomic<unsigned> errors{};
    At1VkDeviceDescriptor dd = At1VkDeviceDescriptor{};
    dd.preference = software ? At1VkDevicePreference_Software : At1VkDevicePreference_HighPerformance;
    dd.uncapturedErrorCallbackInfo.context = &errors;
    dd.uncapturedErrorCallbackInfo.callback = [](At1VkDevice , At1VkErrorType, At1VkText m, void *p) {
        ++*static_cast<std::atomic<unsigned> *>(p); message(m);
    };
    auto d = at1VkCreateDevice(instance, &dd); check(d, "device");
    At1VkDeviceInfo info = At1VkDeviceInfo{}; at1VkDeviceGetInfo(d, &info);
    check(!software || info.deviceType == At1VkDeviceType_CPU, "expected Vulkan CPU adapter");
    std::cout << "adapter="; std::cout.write(info.device.data, info.device.length);
    std::cout << " backend=" << argv[3] << '\n';

    const auto vertex_module=at1VkLoadShaderProgram(d,At1VkShaderProgram_RasterUtility);
    const auto fragment_module=at1VkLoadShaderProgram(d,At1VkShaderProgram_RasterMaterial);
    check(vertex_module && fragment_module && !errors,"prepared raster programs rejected");
    At1VkDescriptorSetLayoutEntry entries[slots.size()]; At1VkDescriptorSetEntry bindings[slots.size()];
    At1VkBuffer buffers[words.size()];
    for (unsigned i=0; i<slots.size(); ++i) {
        entries[i] = At1VkDescriptorSetLayoutEntry{}; entries[i].binding = slots[i];
        entries[i].visibility = At1VkShaderStage_Fragment;
        bindings[i] = At1VkDescriptorSetEntry{}; bindings[i].binding = slots[i];
        if(slots[i]==5) {
            entries[i].type=At1VkDescriptor_Sampler;
        } else if (i>=words.size()) {
            entries[i].type=At1VkDescriptor_SampledImage;
        } else {
            const bool uniform = i==2;
            if (uniform) entries[i].visibility |= At1VkShaderStage_Vertex;
            entries[i].type = uniform ? At1VkDescriptor_UniformBuffer : At1VkDescriptor_StorageBuffer;
            bindings[i].size = words[i]*4;
            bindings[i].buffer = buffers[i] = buffer(d, words[i]*4, At1VkBufferUsage_TransferDst |
                                                      (uniform ? At1VkBufferUsage_Uniform : At1VkBufferUsage_Storage));
        }
    }
    At1VkDescriptorSetLayoutDescriptor ld = At1VkDescriptorSetLayoutDescriptor{}; ld.entryCount = slots.size(); ld.entries = entries;
    auto layout = at1VkDeviceCreateDescriptorSetLayout(d, &ld);
    At1VkPipelineLayoutDescriptor pld = At1VkPipelineLayoutDescriptor{}; pld.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t); pld.descriptorSetLayoutCount = 1; pld.descriptorSetLayouts = &layout;
    auto pl = at1VkDeviceCreatePipelineLayout(d, &pld);
    At1VkVertexAttribute attrs[6];
    const At1VkTextureFormat formats[]{At1VkTextureFormat_RG32Float,At1VkTextureFormat_R32Float,At1VkTextureFormat_RGBA32Float,
                                    At1VkTextureFormat_RGB32Float,At1VkTextureFormat_R32Float,At1VkTextureFormat_R32Uint};
    const unsigned offsets[]{0,8,12,28,40,44};
    for (unsigned i=0; i<6; ++i) {
        attrs[i] = At1VkVertexAttribute{}; attrs[i].format = formats[i]; attrs[i].offset = offsets[i]; attrs[i].shaderLocation = i;
    }
    At1VkVertexBufferLayout vb = At1VkVertexBufferLayout{};
    vb.arrayStride = 48; vb.stepMode = At1VkVertexStepMode_Vertex; vb.attributeCount = 6; vb.attributes = attrs;
    At1VkColorTargetState colors[]{At1VkColorTargetState{}, At1VkColorTargetState{}};
    colors[0].format = At1VkTextureFormat_RGBA8Unorm;
    colors[1].format = At1VkTextureFormat_R32Uint;
    At1VkFragmentState fs = At1VkFragmentState{};
    fs.module = fragment_module; fs.entryPoint = At1VkText{"fs", 2}; fs.targetCount = std::size(colors); fs.targets = colors;
    At1VkRenderPipelineDescriptor pd = At1VkRenderPipelineDescriptor{};
    pd.layout = pl; pd.vertex.module = vertex_module; pd.vertex.entryPoint = At1VkText{"vs", 2};
    pd.vertex.bufferCount = 1; pd.vertex.buffers = &vb; pd.fragment = &fs;
    pd.nativeRaster=true;
    const auto program=at1VkDeviceCreateRenderPipeline(d,&pd);
    at1VkShaderModuleRelease(fragment_module);at1VkShaderModuleRelease(vertex_module);
    check(program,"native raster program creation failed");
    At1VkRenderPipeline pipes[2][2]{};
    for(unsigned mips:{0u,1u})for(unsigned i:{0u,1u}) {
        At1VkRasterMaterialState material{};
        material.parameters[0]=mips;
        material.parameters[2]=i;material.parameters[15]=4;
        material.depthCompare=At1VkCompareFunction_Always;
        material.colorCount=std::size(colors);material.colors=colors;
        pipes[mips][i]=at1VkCreateRasterMaterial(program,&material);
        check(pipes[mips][i] && !errors, "production pipeline creation failed");
    }
    at1VkRenderPipelineRelease(program);
    const At1VkImageSize extent{side,side,1};
    At1VkTextureDescriptor td = At1VkTextureDescriptor{};
    td.format = colors[0].format; td.size = extent;
    td.usage = At1VkTextureUsage_Sampled | At1VkTextureUsage_TransferDst;
    auto feedback = at1VkDeviceCreateTexture(d, &td);
    bindings[5].textureView=bindings[6].textureView=at1VkTextureAddRef(feedback);
    td.format = colors[1].format;
    auto previous_depth = at1VkDeviceCreateTexture(d, &td);
    bindings[7].textureView=at1VkTextureAddRef(previous_depth);
    td.usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_TransferSrc;
    auto exact_depth = at1VkDeviceCreateTexture(d, &td);
    auto exact_depth_view = at1VkTextureAddRef(exact_depth);
    td.format = colors[0].format;
    auto target = at1VkDeviceCreateTexture(d, &td); auto target_view = at1VkTextureAddRef(target);
    At1VkDescriptorSetDescriptor gd = At1VkDescriptorSetDescriptor{};
    gd.layout = layout; gd.entryCount = slots.size(); gd.entries = bindings;

    auto vertices = buffer(d, 6*48, At1VkBufferUsage_Vertex | At1VkBufferUsage_TransferDst);
    auto readback = buffer(d, side*row, At1VkBufferUsage_TransferDst,At1VkMemory_Readback);
    At1VkImageSlice src = At1VkImageSlice{}; src.texture = target;
    At1VkBufferSlice dst = At1VkBufferSlice{};
    dst.buffer = readback; dst.layout.rowLength = row/4; dst.layout.imageHeight = side;
    std::ifstream input(argv[1], std::ios::binary);
    std::ofstream output(argv[2], std::ios::binary);
    const auto read = [&](auto *p, unsigned size) { check(bool(input.read(reinterpret_cast<char *>(p), size)), "fixture packet read"); };
    std::array<char, side*side*4> feedback_data;
    read(feedback_data.data(), feedback_data.size());
    At1VkImageSlice fb = At1VkImageSlice{}; fb.texture = feedback;
    At1VkBufferPitch fb_layout = At1VkBufferPitch{};
    fb_layout.rowLength = side; fb_layout.imageHeight = side;
    at1VkUploadTexture(d, &fb, feedback_data.data(), feedback_data.size(), &fb_layout, &extent);
    unsigned cases; read(&cases, 4);
    for (unsigned k=0; k<cases; ++k) {
        unsigned hd; read(&hd, 4); check(hd<=1, "fixture source kind");
        unsigned source_side;
        read(&source_side, 4);
        unsigned af; read(&af,4); check(af==0 || af==1 || af==8,"mip profile");
        bindings[5].textureView=bindings[6].textureView;
        At1VkTexture source{};
        At1VkTexture source_view{};
        if (source_side) {
            check(source_side <= 40, "fixture source extent");
            const At1VkImageSize source_extent{source_side, source_side, 1};
            auto source_desc = At1VkTextureDescriptor{};
            source_desc.size = source_extent;
            source_desc.format = At1VkTextureFormat_RGBA8Unorm;
            source_desc.usage = At1VkTextureUsage_Sampled | At1VkTextureUsage_TransferDst;
            source = at1VkDeviceCreateTexture(d, &source_desc);
            source_view = at1VkTextureAddRef(source);
            auto source_copy = At1VkImageSlice{};
            source_copy.texture = source;
            auto source_layout = At1VkBufferPitch{};
            source_layout.rowLength = source_side;
            source_layout.imageHeight = source_side;
            std::vector<char> image(source_side * source_side * 4);
            read(image.data(), image.size());
            at1VkUploadTexture(d, &source_copy, image.data(), image.size(), &source_layout, &source_extent);
            bindings[5].textureView=source_view;
        }
        std::array<char, 6*48> v;
        read(v.data(), v.size()); at1VkUploadBuffer(d, vertices, 0, v.data(), v.size());
        std::array<std::uint32_t,words[0]> setups;
        read(setups.data(),sizeof setups);
        at1VkUploadBuffer(d,buffers[0],0,setups.data(),sizeof setups);
        for(unsigned i=1;i<words.size();++i) {
            std::vector<char> data(words[i]*4);read(data.data(),data.size());
            at1VkUploadBuffer(d,buffers[i],0,data.data(),data.size());
        }
        const At1VkImageSize image_extent{8,8,1};
        auto image_desc=At1VkTextureDescriptor{};
        image_desc.size=image_extent;
        image_desc.mipLevelCount=af ? 4u : 1u;
        image_desc.format=At1VkTextureFormat_RGBA8Unorm;
        image_desc.usage=At1VkTextureUsage_Sampled|At1VkTextureUsage_TransferDst;
        const auto image=at1VkDeviceCreateTexture(d,&image_desc);
        bindings[3].textureView=at1VkTextureAddRef(image);
        std::array<std::uint32_t,64> image_texels;
        read(image_texels.data(),sizeof image_texels);
        // Distinct lower levels make the selected LOD observable in the actual fragment output.
        std::array<std::uint32_t,16> green;green.fill(0x8000ff00u);
        std::array<std::uint32_t,4> blue;blue.fill(0x80ff0000u);
        const std::array<std::uint32_t,1> yellow{0x8000ffffu};
        at1::texture_sampling::RgbaMips chain(8,8,image_desc.mipLevelCount);
        check(chain.bind(0,image_texels) && (!af || (chain.bind(1,green) && chain.bind(2,blue) &&
              chain.bind(3,yellow))) && chain.upload(d,image),"upload sample levels");
        const unsigned repeat_axes=(setups[setup_words+7]&(1u<<26)) ? 1u : 3u;
        bindings[4].sampler=at1::texture_sampling::create_sampler(d,repeat_axes,true,af);
        check(bindings[4].sampler,"fixture sampler");
        const auto case_group=at1VkDeviceCreateDescriptorSet(d,&gd);
        check(case_group,"case source bind group");
        auto encoder = at1VkBeginEncoding(d);
        At1VkRenderPassColorAttachment attachments[]{At1VkRenderPassColorAttachment{},
                                                      At1VkRenderPassColorAttachment{}};
        attachments[0].view = target_view; attachments[1].view = exact_depth_view;
        for (auto &a : attachments) {
            a.loadOp = At1VkLoadOp_Clear;
            a.storeOp = At1VkStoreOp_Store;
        }
        At1VkRenderPassDescriptor rp = At1VkRenderPassDescriptor{};
        rp.colorAttachmentCount = std::size(attachments); rp.colorAttachments = attachments;
        auto pass = at1VkEncoderBeginRenderPass(encoder, &rp);
        at1VkRenderPassSetPipeline(pass, pipes[af!=0][hd]); at1VkRenderPassSetDescriptorSet(pass, 0, case_group, 0, nullptr);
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
        at1VkEncoderRelease(encoder);
        at1VkDescriptorSetRelease(case_group);
        at1VkSamplerRelease(bindings[4].sampler);
        at1VkTextureRelease(bindings[3].textureView);
        at1VkTextureRelease(image);
        if (source) {
            at1VkTextureRelease(source_view);
            at1VkTextureRelease(source);
        }
    }
    check(output && input.peek()==EOF && !errors, "offscreen readback file");
    std::cout << "PASS PC scene shader cases=" << cases << " validation_errors=" << errors << '\n';
    return 0;
} catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
