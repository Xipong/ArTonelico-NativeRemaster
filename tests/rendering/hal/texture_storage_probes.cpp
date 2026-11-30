#include "../../hal_offscreen.hpp"

#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace hal_test;

template<class T>
void read(std::istream &input, T *data, std::size_t count) {
    require(bool(input.read(reinterpret_cast<char *>(data), count * sizeof(T))), "read texture fixture input");
}

Owned<At1HalBindGroup, at1HalBindGroupRelease> group(const Gpu &gpu,
                                                        At1HalBindGroupLayout layout,
                                                        const At1HalBindGroupEntry *entries,
                                                        std::size_t count) {
    auto desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.entryCount = count;
    desc.entries = entries;
    Owned<At1HalBindGroup, at1HalBindGroupRelease> result(at1HalDeviceCreateBindGroup(gpu.device.get(), &desc));
    require(bool(result), "bind texture fixture inputs");
    return result;
}

int main(int argc, char **argv) try {
    require(argc == 6, "usage: texture-storage-probes BACKEND SHADER ENTRY INPUT OUTPUT");
    const Gpu gpu(argv[1]);
    std::ifstream shader(argv[2], std::ios::binary);
    require(bool(shader), "open production shader");
    const std::string source{std::istreambuf_iterator<char>(shader), {}};
    auto module_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    module_desc.code = text(source);
    const Owned<At1HalShaderModule, at1HalShaderModuleRelease> module(
        at1HalCompileShader(gpu.device.get(), &module_desc));
    require(bool(module), "compile production shader with texture fixture entry point");
    auto pipeline_desc = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module = module.get();
    pipeline_desc.compute.entryPoint = text(argv[3]);
    const Owned<At1HalComputePipeline, at1HalComputePipelineRelease> pipeline(
        at1HalDeviceCreateComputePipeline(gpu.device.get(), &pipeline_desc));
    require(bool(pipeline), "create texture fixture compute pipeline");
    const Owned<At1HalBindGroupLayout, at1HalBindGroupLayoutRelease> input_layout(
        at1HalComputePipelineGetBindGroupLayout(pipeline.get(), 0));
    const Owned<At1HalBindGroupLayout, at1HalBindGroupLayoutRelease> output_layout(
        at1HalComputePipelineGetBindGroupLayout(pipeline.get(), 1));
    require(bool(input_layout) && bool(output_layout), "get texture fixture layouts");
    std::ifstream input(argv[4], std::ios::binary);
    std::ofstream output(argv[5], std::ios::binary);
    require(bool(input) && bool(output), "open texture fixture buffers");
    while (input.peek() != std::char_traits<char>::eof()) {
        std::array<std::uint32_t, 5> header{};
        read(input, header.data(), header.size());
        const auto [setup_words, arena_words, resident_words, pixels, workgroups] = header;
        const std::array<std::uint32_t, 3> lengths{setup_words, arena_words, resident_words};
        const std::array<std::uint32_t, 3> bindings{0, 1, 3};
        std::array<Owned<At1HalBuffer, at1HalBufferRelease>, 3> buffers;
        std::array<At1HalBindGroupEntry, 3> entries;
        std::size_t count = 0;
        for (std::size_t i = 0; i < lengths.size(); ++i) {
            if (lengths[i] == 0) continue;
            std::vector<std::uint32_t> words(lengths[i]);
            read(input, words.data(), words.size());
            buffers[i] = gpu.buffer(words.size() * sizeof(words[0]), At1HalBufferUsage_Storage, words.data());
            entries[count] = AT1_HAL_BIND_GROUP_ENTRY_INIT;
            entries[count].binding = bindings[i];
            entries[count].buffer = buffers[i].get();
            ++count;
        }
        const auto inputs = group(gpu, input_layout.get(), entries.data(), count);
        std::vector<std::uint32_t> result(pixels);
        const auto bytes = result.size() * sizeof(result[0]);
        const auto storage = gpu.buffer(bytes, At1HalBufferUsage_Storage | At1HalBufferUsage_CopySrc);
        const auto readback = gpu.buffer(bytes, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
        auto result_entry = AT1_HAL_BIND_GROUP_ENTRY_INIT;
        result_entry.binding = 3;
        result_entry.buffer = storage.get();
        const auto results = group(gpu, output_layout.get(), &result_entry, 1);
        const Owned<At1HalEncoder, at1HalEncoderRelease> encoder(at1HalBeginEncoding(gpu.device.get(), nullptr));
        require(bool(encoder), "begin texture fixture encoder");
        const Owned<At1HalComputePass, at1HalComputePassRelease> pass(
            at1HalEncoderBeginComputePass(encoder.get(), nullptr));
        require(bool(pass), "begin texture fixture compute pass");
        at1HalComputePassSetPipeline(pass.get(), pipeline.get());
        at1HalComputePassSetBindGroup(pass.get(), 0, inputs.get(), 0, nullptr);
        at1HalComputePassSetBindGroup(pass.get(), 1, results.get(), 0, nullptr);
        at1HalComputePassDispatchWorkgroups(pass.get(), workgroups, 1, 1);
        at1HalComputePassEnd(pass.get());
        at1HalEncoderCopyBufferToBuffer(encoder.get(), storage.get(), 0, readback.get(), 0, bytes);
        gpu.submit(encoder.get());
        gpu.read_buffer(readback.get(), bytes, result.data());
        require(bool(output.write(reinterpret_cast<const char *>(result.data()), bytes)), "write texture readback");
    }
    std::cout << gpu.name << '\n';
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
