#include "../../vulkan_offscreen.hpp"
#include "../../native_pipeline_layout.hpp"
#include "native_texture_cache.hpp"

#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace vulkan_test;
using namespace ps2::renderer::gpu::hw;

template<class T>
void read(std::istream &input, T *data, std::size_t count) {
    require(bool(input.read(reinterpret_cast<char *>(data), count * sizeof(T))), "read texture fixture input");
}

Owned<At1VkDescriptorSet, at1VkDescriptorSetRelease> group(const Gpu &gpu,
                                                        At1VkDescriptorSetLayout layout,
                                                        const At1VkDescriptorSetEntry *entries,
                                                        std::size_t count) {
    auto desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.entryCount = count;
    desc.entries = entries;
    Owned<At1VkDescriptorSet, at1VkDescriptorSetRelease> result(at1VkDeviceCreateDescriptorSet(gpu.device.get(), &desc));
    require(bool(result), "bind texture fixture inputs");
    return result;
}

int main(int argc, char **argv) try {
    require(argc == 6, "usage: texture-storage-probes BACKEND SHADER ENTRY INPUT OUTPUT");
    auto device_desc=AT1_VK_DEVICE_DESCRIPTOR_INIT;

    const Gpu gpu(argv[1],&device_desc);
    require(at1VkDeviceHasFeature(gpu.device.get(),At1VkFeatureName_TextureCompressionBC), "BC texture support");
    TextureDecoder decoded;
    require(decoded.init(gpu.device.get()),"initialize native sampled texture cache");
    std::ifstream shader(argv[2], std::ios::binary);
    require(bool(shader), "open production shader");
    const std::string source{std::istreambuf_iterator<char>(shader), {}};
    auto module_desc = AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
    module_desc.code = text(source);
    const Owned<At1VkShaderModule, at1VkShaderModuleRelease> module(
        at1VkCompileShader(gpu.device.get(), &module_desc));
    require(bool(module), "compile production shader with texture fixture entry point");
    auto pipeline_desc = AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module = module.get();
    pipeline_desc.compute.entryPoint = text(argv[3]);
    const NativePipelineLayout native_layout(gpu.device.get(),{
        {buffer_binding(0,At1VkBinding_ReadOnlyStorageBuffer),image_binding(4,At1VkBinding_FloatImage),sampler_binding(5)},
        {buffer_binding(3,At1VkBinding_StorageBuffer)}});
    pipeline_desc.layout=native_layout.value;
    const Owned<At1VkComputePipeline, at1VkComputePipelineRelease> pipeline(
        at1VkDeviceCreateComputePipeline(gpu.device.get(), &pipeline_desc));
    require(bool(pipeline), "create texture fixture compute pipeline");
    const auto input_layout=native_layout.groups[0],output_layout=native_layout.groups[1];
    std::ifstream input(argv[4], std::ios::binary);
    std::ofstream output(argv[5], std::ios::binary);
    require(bool(input) && bool(output), "open texture fixture buffers");
    while (input.peek() != std::char_traits<char>::eof()) {
        std::array<std::uint32_t,8> header{};
        read(input,header.data(),header.size());
        const auto [setup_words,arena_words,format,width,height,texture_words,pixels,workgroups]=header;
        require(setup_words>=60 && arena_words>0 && format>=1 && format<=5,"invalid texture fixture descriptor");
        std::vector<std::uint32_t> setup(setup_words),arena(arena_words),image(texture_words);
        read(input,setup.data(),setup.size());
        read(input,arena.data(),arena.size());
        read(input,image.data(),image.size());
        const auto setups=gpu.buffer(setup.size()*4,At1VkBufferUsage_Storage,setup.data());
        auto hd=std::make_shared<at1::hd::Image>();
        hd->width=width;hd->height=height;hd->format=format;hd->blocks=std::move(image);
        const auto texture=decoded.acquire_replacement(hd,source_texture_has_alpha_test(setup.data()));
        require(texture && texture->texture,"create sampled replacement texture view");
        At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
            AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=0;entries[0].buffer=setups.get();
        entries[1].binding=4;entries[1].textureView=texture->texture;
        entries[2].binding=5;entries[2].sampler=decoded.sampler(setup.data());
        const auto inputs = group(gpu, input_layout, entries,std::size(entries));
        std::vector<std::uint32_t> result(pixels);
        const auto bytes = result.size() * sizeof(result[0]);
        const auto storage = gpu.buffer(bytes, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc);
        const auto readback = gpu.buffer(bytes, At1VkBufferUsage_CopyDst, nullptr, At1VkMemory_Readback);
        auto result_entry = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        result_entry.binding = 3;
        result_entry.buffer = storage.get();
        const auto results = group(gpu, output_layout, &result_entry, 1);
        const Owned<At1VkEncoder, at1VkEncoderRelease> encoder(at1VkBeginEncoding(gpu.device.get()));
        require(bool(encoder), "begin texture fixture encoder");
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline.get();
        dispatch.sets[0]={inputs.get(),0,nullptr};
        dispatch.sets[1]={results.get(),0,nullptr};
        dispatch.workgroups[0]=workgroups;
        dispatch.workgroups[1]=1;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.buffer=setups.get()}, {.image=texture->texture},
            {.buffer=storage.get(),.writable=true}};
        at1VkEncoderDispatch(encoder.get(),&dispatch,1,uses,std::size(uses));

        at1VkEncoderCopyBufferToBuffer(encoder.get(), storage.get(), 0, readback.get(), 0, bytes);
        const auto producing = gpu.submit(encoder.get());
        gpu.read_buffer(readback.get(), bytes, result.data(), producing);
        require(bool(output.write(reinterpret_cast<const char *>(result.data()), bytes)), "write texture readback");
    }
    std::cout << gpu.name << '\n';
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
