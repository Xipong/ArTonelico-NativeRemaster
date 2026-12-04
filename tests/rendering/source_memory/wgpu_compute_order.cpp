#include <at1/hal.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

At1HalStringView text(const char *s) { return {s, std::strlen(s)}; }

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    if (at1HalAbiVersion() != 3) return 2;
    const bool software = std::strcmp(argv[1], "vulkan-cpu") == 0;
    const bool grouped = argc == 3 && (std::strcmp(argv[2], "grouped") == 0 || std::strcmp(argv[2], "debug") == 0);
    const bool debug = grouped && std::strcmp(argv[2], "debug") == 0;
    if (argc == 3 && !grouped) return 2;

    auto instance_desc = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
    instance_desc.backends = At1HalInstanceBackend_Vulkan;


    auto instance = at1HalCreateContext(&instance_desc);
    auto options = AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.forceFallbackAdapter = software;
    options.backendType = At1HalBackendType_Vulkan;
    At1HalAdapter adapter{};
    adapter = at1HalSelectAdapter(instance, &options);
    if (!adapter) return 3;
    auto info = AT1_HAL_ADAPTER_INFO_INIT;
    if (at1HalAdapterGetInfo(adapter, &info) != At1HalStatus_Success ||
        info.backendType != options.backendType || (!software && info.adapterType == At1HalAdapterType_CPU)) return 4;
    std::fprintf(stderr, "%.*s\n", int(info.device.length), info.device.data);
    at1HalAdapterInfoFreeMembers(info);

    At1HalDevice device{};
    auto device_desc = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    device_desc.uncapturedErrorCallbackInfo.callback =
        [](At1HalDevice const *, At1HalErrorType, At1HalStringView message, void *) {
            std::fprintf(stderr, "%.*s\n", int(message.length), message.data);
            std::abort();
        };
    device = at1HalOpenDevice(adapter, &device_desc);
    if (!device) return 5;
    auto queue = at1HalDeviceGetQueue(device);
    auto shader_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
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
    auto shader = at1HalCompileShader(device, &shader_desc);
    auto pipeline_desc = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module = shader;
    pipeline_desc.compute.entryPoint = text("step");
    At1HalBindGroupLayout layout{};
    At1HalPipelineLayout pipeline_layout{};
    if (grouped) {
        std::array entries{AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,
                           AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
        const At1HalBufferBindingType types[] = {At1HalBufferBindingType_ReadOnlyStorage,
            At1HalBufferBindingType_Storage, At1HalBufferBindingType_Uniform};
        for (unsigned i = 0; i < entries.size(); ++i) {
            entries[i].binding = i;
            entries[i].visibility = At1HalShaderStage_Compute;
            entries[i].buffer.type = types[i];
        }
        entries[2].buffer.hasDynamicOffset = true;
        entries[2].buffer.minBindingSize = 4;
        auto desc = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        desc.entryCount = entries.size();
        desc.entries = entries.data();
        layout = at1HalDeviceCreateBindGroupLayout(device, &desc);
        auto pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &layout;
        pipeline_layout = at1HalDeviceCreatePipelineLayout(device, &pld);
        pipeline_desc.layout = pipeline_layout;
    }
    auto pipeline = at1HalDeviceCreateComputePipeline(device, &pipeline_desc);
    At1HalComputePipeline twice{};
    if (grouped) {
        pipeline_desc.compute.entryPoint = text("twice");
        twice = at1HalDeviceCreateComputePipeline(device, &pipeline_desc);
    } else {
        layout = at1HalComputePipelineGetBindGroupLayout(pipeline, 0);
    }
    constexpr unsigned words = 4096, steps = 82, checkpoint = 40;
    constexpr std::uint64_t data_bytes = words * 4;
    constexpr std::uint32_t stride = 256;
    auto buffer_desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    buffer_desc.size = words * 4;
    buffer_desc.usage = At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst | At1HalBufferUsage_CopySrc;
    std::array buffers{at1HalDeviceCreateBuffer(device, &buffer_desc), at1HalDeviceCreateBuffer(device, &buffer_desc)};
    buffer_desc.usage = At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead;
    buffer_desc.size = grouped ? 2 * data_bytes : data_bytes;
    auto readback = at1HalDeviceCreateBuffer(device, &buffer_desc);
    const auto readback_bytes = buffer_desc.size;
    At1HalBuffer params{};
    if (grouped) {
        buffer_desc.usage = At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst;
        buffer_desc.size = 2 * stride;
        params = at1HalDeviceCreateBuffer(device, &buffer_desc);
        const std::uint32_t one = 1, three = 3;
        at1HalQueueWriteBuffer(queue, params, 0, &one, sizeof(one));
        at1HalQueueWriteBuffer(queue, params, stride, &three, sizeof(three));
    }
    std::array<At1HalBindGroup, 2> groups{};
    for (unsigned i = 0; i < 2; ++i) {
        std::array entries{AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT,
                           AT1_HAL_BIND_GROUP_ENTRY_INIT};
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
        auto desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.entryCount = grouped ? 3 : 2;
        desc.entries = entries.data();
        groups[i] = at1HalDeviceCreateBindGroup(device, &desc);
    }
    using Clock = std::chrono::steady_clock;
    for (unsigned trial = 0; trial < 120; ++trial) {
        const auto record_start = Clock::now();
        auto enc = at1HalBeginEncoding(device, nullptr);
        at1HalEncoderClearBuffer(enc, buffers[0], 0, data_bytes);
        At1HalComputePass pass{};
        unsigned expected = 0, expected_checkpoint = 0;
        for (unsigned i = 0; i < steps; ++i) {
            if (!pass) {
                pass = at1HalEncoderBeginComputePass(enc, nullptr);
                if (debug) at1HalComputePassInsertDebugMarker(pass, text("general encoder"));
            }
            const bool double_delta = grouped && ((i / 7) & 1);
            const std::uint32_t offset = ((i / 2) & 1) * stride;
            at1HalComputePassSetPipeline(pass, double_delta ? twice : pipeline);
            at1HalComputePassSetBindGroup(pass, 0, groups[i & 1],
                                              grouped ? 1 : 0, grouped ? &offset : nullptr);
            at1HalComputePassDispatchWorkgroups(pass, words / 64, 1, 1);
            expected += grouped ? (offset ? 3 : 1) * (double_delta ? 2 : 1) : 1;
            if (!grouped || i + 1 == checkpoint || i + 1 == steps) {
                at1HalComputePassEnd(pass);
                at1HalComputePassRelease(pass);
                pass = nullptr;
            }
            if (grouped && i + 1 == checkpoint) {
                expected_checkpoint = expected;
                at1HalEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback, 0, data_bytes);
            }
        }
        at1HalEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback,
                                           grouped ? data_bytes : 0, data_bytes);
        const auto finish_start = Clock::now();
        auto cmd = at1HalEncoderFinish(enc, nullptr);
        const auto submit_start = Clock::now();
        at1HalSubmit(queue, 1, &cmd);
        const auto submit_end = Clock::now();
        bool mapped = false;
        auto map_cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        map_cb.userdata1 = &mapped;
        map_cb.callback = [](At1HalMapAsyncStatus status, At1HalStringView, void *out) {
            *static_cast<bool *>(out) = status == At1HalMapAsyncStatus_Success;
        };
        at1HalBufferMapAsync(readback, At1HalMapMode_Read, 0, readback_bytes, map_cb);
        at1HalDevicePoll(device, true, nullptr);
        if (!mapped) return 6;
        const auto *pixels = static_cast<const unsigned *>(at1HalBufferGetConstMappedRange(readback, 0, readback_bytes));
        if (!pixels) return 7;
        for (unsigned i = 0; i < readback_bytes / sizeof(unsigned); ++i) {
            const unsigned want = grouped && i < words ? expected_checkpoint : expected;
            if (pixels[i] != want) {
                std::fprintf(stderr, "trial %u word %u expected %u got %u\n", trial, i, want, pixels[i]);
                return 8;
            }
        }
        at1HalBufferUnmap(readback);
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
        const auto ns = [](Clock::duration duration) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
        };
        std::printf("%u,%lld,%lld,%lld\n", trial, ns(finish_start - record_start),
                    ns(submit_start - finish_start), ns(submit_end - submit_start));
    }
    for (auto g : groups) at1HalBindGroupRelease(g);
    at1HalBufferRelease(readback);
    if (params) at1HalBufferRelease(params);
    for (auto b : buffers) at1HalBufferRelease(b);
    if (twice) at1HalComputePipelineRelease(twice);
    if (pipeline_layout) at1HalPipelineLayoutRelease(pipeline_layout);
    at1HalBindGroupLayoutRelease(layout);
    at1HalComputePipelineRelease(pipeline);
    at1HalShaderModuleRelease(shader);
    at1HalQueueRelease(queue);
    at1HalDeviceRelease(device);
    at1HalAdapterRelease(adapter);
    at1HalContextRelease(instance);
}
