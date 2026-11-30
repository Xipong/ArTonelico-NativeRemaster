#include <webgpu/wgpu.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

WGPUStringView text(const char *s) { return {s, std::strlen(s)}; }

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    if (at1HalAbiVersion() != 1) return 2;
    const bool software = std::strcmp(argv[1], "vulkan-cpu") == 0;
    const bool grouped = argc == 3 && (std::strcmp(argv[2], "grouped") == 0 || std::strcmp(argv[2], "debug") == 0);
    const bool debug = grouped && std::strcmp(argv[2], "debug") == 0;
    if (argc == 3 && !grouped) return 2;
    const bool dx12 = std::strcmp(argv[1], "dx12") == 0;
    auto extras = WGPUInstanceExtras{};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = dx12 ? WGPUInstanceBackend_DX12 : WGPUInstanceBackend_Vulkan;
    extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
    extras.dxcPath = text("./dxcompiler.dll");
    auto instance_desc = WGPU_INSTANCE_DESCRIPTOR_INIT;
    instance_desc.nextInChain = &extras.chain;
    auto instance = wgpuCreateInstance(&instance_desc);
    auto options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.forceFallbackAdapter = software;
    options.backendType = dx12 ? WGPUBackendType_D3D12 : WGPUBackendType_Vulkan;
    WGPUAdapter adapter{};
    auto adapter_cb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    adapter_cb.mode = WGPUCallbackMode_AllowSpontaneous;
    adapter_cb.userdata1 = &adapter;
    adapter_cb.callback = [](WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView, void *out, void *) {
        if (st == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
    };
    wgpuInstanceRequestAdapter(instance, &options, adapter_cb);
    if (!adapter) return 3;
    auto info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success ||
        info.backendType != options.backendType || (!software && info.adapterType == WGPUAdapterType_CPU)) return 4;
    std::fprintf(stderr, "%.*s\n", int(info.device.length), info.device.data);
    wgpuAdapterInfoFreeMembers(info);

    WGPUDevice device{};
    auto device_desc = WGPU_DEVICE_DESCRIPTOR_INIT;
    device_desc.uncapturedErrorCallbackInfo.callback =
        [](WGPUDevice const *, WGPUErrorType, WGPUStringView message, void *, void *) {
            std::fprintf(stderr, "%.*s\n", int(message.length), message.data);
            std::abort();
        };
    auto device_cb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    device_cb.mode = WGPUCallbackMode_AllowSpontaneous;
    device_cb.userdata1 = &device;
    device_cb.callback = [](WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView, void *out, void *) {
        if (st == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
    };
    wgpuAdapterRequestDevice(adapter, &device_desc, device_cb);
    if (!device) return 5;
    auto queue = wgpuDeviceGetQueue(device);
    auto source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = text(grouped ? R"(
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
    auto shader_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shader_desc.nextInChain = &source.chain;
    auto shader = wgpuDeviceCreateShaderModule(device, &shader_desc);
    auto pipeline_desc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module = shader;
    pipeline_desc.compute.entryPoint = text("step");
    WGPUBindGroupLayout layout{};
    WGPUPipelineLayout pipeline_layout{};
    if (grouped) {
        std::array entries{WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
                           WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
        const WGPUBufferBindingType types[] = {WGPUBufferBindingType_ReadOnlyStorage,
            WGPUBufferBindingType_Storage, WGPUBufferBindingType_Uniform};
        for (unsigned i = 0; i < entries.size(); ++i) {
            entries[i].binding = i;
            entries[i].visibility = WGPUShaderStage_Compute;
            entries[i].buffer.type = types[i];
        }
        entries[2].buffer.hasDynamicOffset = true;
        entries[2].buffer.minBindingSize = 4;
        auto desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        desc.entryCount = entries.size();
        desc.entries = entries.data();
        layout = wgpuDeviceCreateBindGroupLayout(device, &desc);
        auto pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pld.bindGroupLayoutCount = 1;
        pld.bindGroupLayouts = &layout;
        pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pld);
        pipeline_desc.layout = pipeline_layout;
    }
    auto pipeline = wgpuDeviceCreateComputePipeline(device, &pipeline_desc);
    WGPUComputePipeline twice{};
    if (grouped) {
        pipeline_desc.compute.entryPoint = text("twice");
        twice = wgpuDeviceCreateComputePipeline(device, &pipeline_desc);
    } else {
        layout = wgpuComputePipelineGetBindGroupLayout(pipeline, 0);
    }
    constexpr unsigned words = 4096, steps = 82, checkpoint = 40;
    constexpr std::uint64_t data_bytes = words * 4;
    constexpr std::uint32_t stride = 256;
    auto buffer_desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    buffer_desc.size = words * 4;
    buffer_desc.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc;
    std::array buffers{wgpuDeviceCreateBuffer(device, &buffer_desc), wgpuDeviceCreateBuffer(device, &buffer_desc)};
    buffer_desc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    buffer_desc.size = grouped ? 2 * data_bytes : data_bytes;
    auto readback = wgpuDeviceCreateBuffer(device, &buffer_desc);
    const auto readback_bytes = buffer_desc.size;
    WGPUBuffer params{};
    if (grouped) {
        buffer_desc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        buffer_desc.size = 2 * stride;
        params = wgpuDeviceCreateBuffer(device, &buffer_desc);
        const std::uint32_t one = 1, three = 3;
        wgpuQueueWriteBuffer(queue, params, 0, &one, sizeof(one));
        wgpuQueueWriteBuffer(queue, params, stride, &three, sizeof(three));
    }
    std::array<WGPUBindGroup, 2> groups{};
    for (unsigned i = 0; i < 2; ++i) {
        std::array entries{WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                           WGPU_BIND_GROUP_ENTRY_INIT};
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
        auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.entryCount = grouped ? 3 : 2;
        desc.entries = entries.data();
        groups[i] = wgpuDeviceCreateBindGroup(device, &desc);
    }
    using Clock = std::chrono::steady_clock;
    for (unsigned trial = 0; trial < 120; ++trial) {
        auto enc = wgpuDeviceCreateCommandEncoder(device, nullptr);
        wgpuCommandEncoderClearBuffer(enc, buffers[0], 0, data_bytes);
        WGPUComputePassEncoder pass{};
        unsigned expected = 0, expected_checkpoint = 0;
        for (unsigned i = 0; i < steps; ++i) {
            if (!pass) {
                pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
                if (debug) wgpuComputePassEncoderInsertDebugMarker(pass, text("general encoder"));
            }
            const bool double_delta = grouped && ((i / 7) & 1);
            const std::uint32_t offset = ((i / 2) & 1) * stride;
            wgpuComputePassEncoderSetPipeline(pass, double_delta ? twice : pipeline);
            wgpuComputePassEncoderSetBindGroup(pass, 0, groups[i & 1],
                                              grouped ? 1 : 0, grouped ? &offset : nullptr);
            wgpuComputePassEncoderDispatchWorkgroups(pass, words / 64, 1, 1);
            expected += grouped ? (offset ? 3 : 1) * (double_delta ? 2 : 1) : 1;
            if (!grouped || i + 1 == checkpoint || i + 1 == steps) {
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                pass = nullptr;
            }
            if (grouped && i + 1 == checkpoint) {
                expected_checkpoint = expected;
                wgpuCommandEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback, 0, data_bytes);
            }
        }
        wgpuCommandEncoderCopyBufferToBuffer(enc, buffers[0], 0, readback,
                                           grouped ? data_bytes : 0, data_bytes);
        auto start = Clock::now();
        auto cmd = wgpuCommandEncoderFinish(enc, nullptr);
        auto finish = Clock::now();
        wgpuQueueSubmit(queue, 1, &cmd);
        bool mapped = false;
        auto map_cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        map_cb.mode = WGPUCallbackMode_AllowSpontaneous;
        map_cb.userdata1 = &mapped;
        map_cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *out, void *) {
            *static_cast<bool *>(out) = status == WGPUMapAsyncStatus_Success;
        };
        wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, readback_bytes, map_cb);
        wgpuDevicePoll(device, true, nullptr);
        if (!mapped) return 6;
        const auto *pixels = static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(readback, 0, readback_bytes));
        if (!pixels) return 7;
        for (unsigned i = 0; i < readback_bytes / sizeof(unsigned); ++i) {
            const unsigned want = grouped && i < words ? expected_checkpoint : expected;
            if (pixels[i] != want) {
                std::fprintf(stderr, "trial %u word %u expected %u got %u\n", trial, i, want, pixels[i]);
                return 8;
            }
        }
        wgpuBufferUnmap(readback);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        std::printf("%u,%lld\n", trial, static_cast<long long>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(finish - start).count()));
    }
    for (auto g : groups) wgpuBindGroupRelease(g);
    wgpuBufferRelease(readback);
    if (params) wgpuBufferRelease(params);
    for (auto b : buffers) wgpuBufferRelease(b);
    if (twice) wgpuComputePipelineRelease(twice);
    if (pipeline_layout) wgpuPipelineLayoutRelease(pipeline_layout);
    wgpuBindGroupLayoutRelease(layout);
    wgpuComputePipelineRelease(pipeline);
    wgpuShaderModuleRelease(shader);
    wgpuQueueRelease(queue);
    wgpuDeviceRelease(device);
    wgpuAdapterRelease(adapter);
    wgpuInstanceRelease(instance);
}
