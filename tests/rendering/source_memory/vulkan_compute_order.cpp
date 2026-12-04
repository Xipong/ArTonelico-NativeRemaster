#include <at1/vulkan.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

At1VkStringView text(const char *s) { return {s, std::strlen(s)}; }

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    const bool software = std::strcmp(argv[1], "vulkan-cpu") == 0;
    const bool grouped = argc == 3 && (std::strcmp(argv[2], "grouped") == 0 || std::strcmp(argv[2], "debug") == 0);
    const bool debug = grouped && std::strcmp(argv[2], "debug") == 0;
    if (argc == 3 && !grouped) return 2;

    auto instance_desc = AT1_VK_INSTANCE_DESCRIPTOR_INIT;

    auto instance = at1VkCreateInstance(&instance_desc);

    At1VkDevice device{};
    auto device_desc = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    device_desc.preference = software ? At1VkDevicePreference_Software : At1VkDevicePreference_HighPerformance;
    device_desc.uncapturedErrorCallbackInfo.callback =
        [](At1VkDevice , At1VkErrorType, At1VkStringView message, void *) {
            std::fprintf(stderr, "%.*s\n", int(message.length), message.data);
            std::abort();
        };
    device = at1VkCreateDevice(instance, &device_desc);
    if (!device) return 5;
    auto info = AT1_VK_DEVICE_INFO_INIT;
    if (at1VkDeviceGetInfo(device, &info) != At1VkStatus_Success ||
        (!software && info.deviceType == At1VkDeviceType_CPU)) return 4;
    std::fprintf(stderr, "%.*s\n", int(info.device.length), info.device.data);

    auto shader_desc = AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
    shader_desc.code = text(grouped ? R"(
@group(0) @binding(0) var<storage, read> a: array<u32>;
@group(0) @binding(1) var<storage, read_write> b: array<u32>;
@group(0) @binding(2) var<uniform> delta: u32;
@compute @workgroup_size(64) fn step(@builtin(global_invocation_id) id: vec3u) {
    b[id.x] = a[id.x] + delta;
}
@compute @workgroup_size(64) fn twice(@builtin(global_invocation_id) id: vec3u) {
    b[id.x] = a[id.x] + 2u * delta;
}
)" : R"(
@group(0) @binding(0) var<storage, read> a: array<u32>;
@group(0) @binding(1) var<storage, read_write> b: array<u32>;
@compute @workgroup_size(64) fn step(@builtin(global_invocation_id) id: vec3u) {
    b[id.x] = a[id.x] + 1u;
}
)");
    auto shader = at1VkCompileShader(device, &shader_desc);
    auto pipeline_desc = AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module = shader;
    pipeline_desc.compute.entryPoint = text("step");
    At1VkDescriptorSetLayout layout{};
    At1VkPipelineLayout pipeline_layout{};
    {
        std::array entries{AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,
                           AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
        const At1VkBindingKind types[] = {At1VkBinding_ReadOnlyStorageBuffer,
            At1VkBinding_StorageBuffer, At1VkBinding_UniformBuffer};
        for (unsigned i = 0; i < entries.size(); ++i) {
            entries[i].binding = i;
            entries[i].visibility = At1VkShaderStage_Compute;
            entries[i].kind = types[i];
        }
        entries[2].hasDynamicOffset = grouped;
        entries[2].minBindingSize = 4;
        auto desc = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        desc.entryCount = grouped ? entries.size() : 2;
        desc.entries = entries.data();
        layout = at1VkDeviceCreateDescriptorSetLayout(device, &desc);
        auto pld = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.descriptorSetLayoutCount = 1;
        pld.descriptorSetLayouts = &layout;
        pipeline_layout = at1VkDeviceCreatePipelineLayout(device, &pld);
        pipeline_desc.layout = pipeline_layout;
    }
    auto pipeline = at1VkDeviceCreateComputePipeline(device, &pipeline_desc);
    At1VkComputePipeline twice{};
    if (grouped) {
        pipeline_desc.compute.entryPoint = text("twice");
        twice = at1VkDeviceCreateComputePipeline(device, &pipeline_desc);
    }
    constexpr unsigned words = 4096, steps = 82, checkpoint = 40;
    constexpr std::uint64_t data_bytes = words * 4;
    constexpr std::uint32_t stride = 256;
    auto buffer_desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    buffer_desc.size = words * 4;
    buffer_desc.usage = At1VkBufferUsage_Storage | At1VkBufferUsage_CopyDst | At1VkBufferUsage_CopySrc;
    std::array buffers{at1VkDeviceCreateBuffer(device, &buffer_desc), at1VkDeviceCreateBuffer(device, &buffer_desc)};
    buffer_desc.usage = At1VkBufferUsage_CopyDst;
    buffer_desc.memory = At1VkMemory_Readback;
    buffer_desc.size = grouped ? 2 * data_bytes : data_bytes;
    auto readback = at1VkDeviceCreateBuffer(device, &buffer_desc);
    const auto readback_bytes = buffer_desc.size;
    At1VkBuffer params{};
    if (grouped) {
        buffer_desc.usage = At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst;
        buffer_desc.memory = At1VkMemory_Device;
        buffer_desc.size = 2 * stride;
        params = at1VkDeviceCreateBuffer(device, &buffer_desc);
        const std::uint32_t one = 1, three = 3;
        at1VkUploadBuffer(device, params, 0, &one, sizeof(one));
        at1VkUploadBuffer(device, params, stride, &three, sizeof(three));
    }
    std::array<At1VkDescriptorSet, 2> groups{};
    for (unsigned i = 0; i < 2; ++i) {
        std::array entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                           AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        for (unsigned j = 0; j < 2; ++j) {
            entries[j].binding = j;
            entries[j].buffer = buffers[i ^ j];
            entries[j].size = data_bytes;
        }
        if (grouped) {
            entries[2].binding = 2;
            entries[2].buffer = params;
            entries[2].size = 4;
        }
        auto desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.entryCount = grouped ? 3 : 2;
        desc.entries = entries.data();
        groups[i] = at1VkDeviceCreateDescriptorSet(device, &desc);
    }
    using Clock = std::chrono::steady_clock;
    for (unsigned trial = 0; trial < 120; ++trial) {
        const auto record_start = Clock::now();
        auto enc = at1VkBeginEncoding(device);
        at1VkEncoderClearBuffer(enc, buffers[0], 0, data_bytes);
        At1VkComputeDispatch dispatch{};
        if (debug) at1VkEncoderInsertDebugMarker(enc,text("native compute sequence"));
        unsigned expected = 0, expected_checkpoint = 0;
        for (unsigned i = 0; i < steps; ++i) {
            const bool double_delta = grouped && ((i / 7) & 1);
            const std::uint32_t offset = ((i / 2) & 1) * stride;
            dispatch.pipeline=double_delta ? twice : pipeline;
            dispatch.sets[0]={groups[i & 1],grouped ? 1u : 0u,grouped ? &offset : nullptr};
            dispatch.workgroups[0]=words / 64;
            dispatch.workgroups[1]=1;
            dispatch.workgroups[2]=1;
            const At1VkComputeUse uses[]{
                {.buffer=buffers[i&1]}, {.buffer=buffers[(i&1)^1],.writable=true}, {.buffer=params}};
            at1VkEncoderDispatch(enc,&dispatch,1,uses,std::size(uses));
            expected += grouped ? (offset ? 3 : 1) * (double_delta ? 2 : 1) : 1;
            if (grouped && i + 1 == checkpoint) {
                expected_checkpoint = expected;
                at1VkEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback, 0, data_bytes);
            }
        }
        at1VkEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback,
                                           grouped ? data_bytes : 0, data_bytes);
        const auto finish_start = Clock::now();
        auto cmd = at1VkEncoderFinish(enc);
        const auto submit_start = Clock::now();
        const auto submitted = at1VkSubmit(device, 1, &cmd);
        const auto submit_end = Clock::now();
        at1VkDevicePoll(device, true, &submitted);
        if (!at1VkBufferInvalidate(readback, 0, readback_bytes)) return 6;
        const auto *pixels = static_cast<const unsigned *>(at1VkBufferHostPointer(readback));
        if (!pixels) return 7;
        for (unsigned i = 0; i < readback_bytes / sizeof(unsigned); ++i) {
            const unsigned want = grouped && i < words ? expected_checkpoint : expected;
            if (pixels[i] != want) {
                std::fprintf(stderr, "trial %u word %u expected %u got %u\n", trial, i, want, pixels[i]);
                return 8;
            }
        }
        at1VkCommandBufferRelease(cmd);
        at1VkEncoderRelease(enc);
        const auto ns = [](Clock::duration duration) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
        };
        std::printf("%u,%lld,%lld,%lld\n", trial, ns(finish_start - record_start),
                    ns(submit_start - finish_start), ns(submit_end - submit_start));
    }
    for (auto g : groups) at1VkDescriptorSetRelease(g);
    at1VkBufferRelease(readback);
    if (params) at1VkBufferRelease(params);
    for (auto b : buffers) at1VkBufferRelease(b);
    if (twice) at1VkComputePipelineRelease(twice);
    if (pipeline_layout) at1VkPipelineLayoutRelease(pipeline_layout);
    at1VkDescriptorSetLayoutRelease(layout);
    at1VkComputePipelineRelease(pipeline);
    at1VkShaderModuleRelease(shader);

    at1VkDeviceRelease(device);

    at1VkInstanceRelease(instance);
}
