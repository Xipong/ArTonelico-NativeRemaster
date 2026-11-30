#include <at1/hal.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
template<auto Release>
struct ReleaseHandle {
    template<class T> void operator()(T *handle) const { Release(handle); }
};

template<class Handle, auto Release>
using Owned = std::unique_ptr<std::remove_pointer_t<Handle>, ReleaseHandle<Release>>;

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

At1HalStringView text(std::string_view value) {
    return {value.data(), value.size()};
}

struct BlitProbe {
    Owned<At1HalContext, at1HalContextRelease> context;
    Owned<At1HalAdapter, at1HalAdapterRelease> adapter;
    Owned<At1HalDevice, at1HalDeviceRelease> device;
    Owned<At1HalQueue, at1HalQueueRelease> queue;
    std::array<Owned<At1HalRenderPipeline, at1HalRenderPipelineRelease>, 2> pipelines;
    Owned<At1HalTexture, at1HalTextureRelease> placeholder;
    std::string name;

    explicit BlitProbe(const char *shader, const char *prior) {
        auto context_desc = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
        context_desc.backends = At1HalInstanceBackend_Vulkan;
        context.reset(at1HalCreateContext(&context_desc));
        require(bool(context), "cannot initialize Vulkan");
        auto options = AT1_HAL_ADAPTER_OPTIONS_INIT;
        options.backendType = At1HalBackendType_Vulkan;
        options.powerPreference = At1HalPowerPreference_LowPower;
        adapter.reset(at1HalSelectAdapter(context.get(), &options));
        require(bool(adapter), "no Vulkan adapter");
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        require(at1HalAdapterGetInfo(adapter.get(), &info) == At1HalStatus_Success, "adapter identity");
        name.assign(info.device.data, info.device.length);
        at1HalAdapterInfoFreeMembers(info);
        auto desc = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        auto limits = AT1_HAL_LIMITS_INIT;
        limits.maxStorageBufferBindingSize = limits.maxBufferSize = 128ull << 20;
        desc.requiredLimits = &limits;
        device.reset(at1HalOpenDevice(adapter.get(), &desc));
        require(bool(device), "device does not support the source buffer size");
        queue.reset(at1HalDeviceGetQueue(device.get()));
        require(bool(queue), "no queue");
        placeholder = texture({1, 1, 1}, At1HalTextureUsage_TextureBinding);

        const std::array shaders{shader, prior};
        for (std::size_t i = 0; i < shaders.size(); ++i) {
            auto module_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
            module_desc.code = text(shaders[i]);
            Owned<At1HalShaderModule, at1HalShaderModuleRelease> module(
                at1HalCompileShader(device.get(), &module_desc));
            require(bool(module), "blit shader compilation failed");
            auto color = AT1_HAL_COLOR_TARGET_STATE_INIT;
            color.format = At1HalTextureFormat_RGBA8Unorm;
            auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
            fragment.module = module.get();
            fragment.entryPoint = text("fs");
            fragment.targetCount = 1;
            fragment.targets = &color;
            auto pipeline = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
            pipeline.vertex.module = module.get();
            pipeline.vertex.entryPoint = text("vs");
            pipeline.fragment = &fragment;
            pipeline.primitive.topology = At1HalPrimitiveTopology_TriangleList;
            auto &slot = pipelines[i];
            slot.reset(at1HalDeviceCreateRenderPipeline(device.get(), &pipeline));
            require(bool(slot), "blit pipeline creation failed");
        }
    }

    Owned<At1HalTexture, at1HalTextureRelease> texture(At1HalExtent3D size, At1HalTextureUsage usage) {
        auto desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.format = At1HalTextureFormat_RGBA8Unorm;
        Owned<At1HalTexture, at1HalTextureRelease> handle(at1HalDeviceCreateTexture(device.get(), &desc));
        require(bool(handle), "texture allocation failed");
        return handle;
    }

    Owned<At1HalBuffer, at1HalBufferRelease> buffer(std::size_t size, At1HalBufferUsage usage,
                                                    const void *data = nullptr) {
        auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.mappedAtCreation = data != nullptr;
        Owned<At1HalBuffer, at1HalBufferRelease> handle(at1HalDeviceCreateBuffer(device.get(), &desc));
        require(bool(handle), "buffer allocation failed");
        if (data) {
            auto *mapped = at1HalBufferGetMappedRange(handle.get(), 0, size);
            require(mapped, "map blit input");
            std::memcpy(mapped, data, size);
            at1HalBufferUnmap(handle.get());
        }
        return handle;
    }

    void render(const void *fields, const std::uint32_t (&params)[8], bool prior,
                const std::uint32_t *scissor, std::uint8_t *out) {
        const auto sw = params[0], sh = params[1];
        const auto blend = params[4], w = params[5], h = params[6], flags = params[7];
        const std::size_t field_bytes = std::size_t(sw) * sh * 4;
        const At1HalExtent3D size{w, h, 1};
        auto source = buffer(field_bytes * 2, At1HalBufferUsage_Storage, fields);
        auto params_gpu = buffer(sizeof params, At1HalBufferUsage_Uniform, params);
        const auto pipeline = pipelines[prior].get();
        Owned<At1HalBindGroupLayout, at1HalBindGroupLayoutRelease> layout(
            at1HalRenderPipelineGetBindGroupLayout(pipeline, 0));
        require(bool(layout), "blit bind group layout");
        const bool native = (flags & 0x20000000u) != 0;
        Owned<At1HalTexture, at1HalTextureRelease> uploaded;
        if (native) {
            require(!blend, "native scene test uses one field");
            const At1HalExtent3D source_size{sw, sh, 1};
            uploaded = texture(source_size, At1HalTextureUsage_CopyDst | At1HalTextureUsage_TextureBinding);
            auto destination = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            destination.texture = uploaded.get();
            const At1HalTexelCopyBufferLayout rows{0, sw * 4, sh};
            at1HalQueueWriteTexture(queue.get(), &destination, fields, field_bytes, &rows, &source_size);
        }
        Owned<At1HalTextureView, at1HalTextureViewRelease> source_view(
            at1HalTextureCreateView(native ? uploaded.get() : placeholder.get(), nullptr));
        require(bool(source_view), "blit input view");
        std::array<At1HalBindGroupEntry, 3> entries;
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            entries[i] = AT1_HAL_BIND_GROUP_ENTRY_INIT;
            entries[i].binding = i;
        }
        entries[0].buffer = source.get();
        entries[1].buffer = params_gpu.get();
        entries[2].textureView = source_view.get();
        auto group_desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        group_desc.layout = layout.get();
        group_desc.entryCount = entries.size();
        group_desc.entries = entries.data();
        Owned<At1HalBindGroup, at1HalBindGroupRelease> group(
            at1HalDeviceCreateBindGroup(device.get(), &group_desc));
        require(bool(group), "blit bind group creation");

        auto target = texture(size, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
        Owned<At1HalTextureView, at1HalTextureViewRelease> target_view(
            at1HalTextureCreateView(target.get(), nullptr));
        Owned<At1HalEncoder, at1HalEncoderRelease> encoder(at1HalBeginEncoding(device.get(), nullptr));
        require(target_view && encoder, "offscreen blit view and encoder");
        auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target_view.get();
        color.loadOp = At1HalLoadOp_Clear;
        color.storeOp = At1HalStoreOp_Store;
        auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachments = &color;
        desc.colorAttachmentCount = 1;
        {
            Owned<At1HalRenderPass, at1HalRenderPassRelease> pass(
                at1HalEncoderBeginRenderPass(encoder.get(), &desc));
            require(bool(pass), "begin blit pass");
            at1HalRenderPassSetPipeline(pass.get(), pipeline);
            at1HalRenderPassSetBindGroup(pass.get(), 0, group.get(), 0, nullptr);
            if (scissor)
                at1HalRenderPassSetScissorRect(pass.get(), scissor[0], scissor[1], scissor[2], scissor[3]);
            at1HalRenderPassDraw(pass.get(), 3, 1, 0, 0);
            at1HalRenderPassEnd(pass.get());
        }

        const std::uint32_t row = w * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * h;
        auto readback = buffer(bytes, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
        auto src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = target.get();
        auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = readback.get();
        dst.layout = {0, pitch, h};
        at1HalEncoderCopyTextureToBuffer(encoder.get(), &src, &dst, &size);
        Owned<At1HalCommandBuffer, at1HalCommandBufferRelease> commands(at1HalEncoderFinish(encoder.get(), nullptr));
        require(bool(commands), "finish blit pass and copy");
        const auto recorded = commands.get();
        require(at1HalSubmit(queue.get(), 1, &recorded) != 0, "submit blit");
        auto status = At1HalMapAsyncStatus_Force32;
        auto callback = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.userdata1 = &status;
        callback.callback = [](At1HalMapAsyncStatus value, At1HalStringView, void *result) {
            *static_cast<At1HalMapAsyncStatus *>(result) = value;
        };
        at1HalBufferMapAsync(readback.get(), At1HalMapMode_Read, 0, bytes, callback);
        while (status == At1HalMapAsyncStatus_Force32) at1HalDevicePoll(device.get(), true, nullptr);
        require(status == At1HalMapAsyncStatus_Success, "map blit results");
        const auto *data = static_cast<const std::uint8_t *>(
            at1HalBufferGetConstMappedRange(readback.get(), 0, bytes));
        require(data, "read blit results");
        for (std::uint32_t y = 0; y < h; ++y)
            std::memcpy(out + std::size_t(row) * y, data + std::size_t(pitch) * y, row);
        at1HalBufferUnmap(readback.get());
    }
};

std::string error;
}

extern "C" {
BlitProbe *blit_open(const char *shader, const char *prior) {
    try { return new BlitProbe(shader, prior); }
    catch (const std::exception &e) { error = e.what(); return nullptr; }
}
void blit_close(BlitProbe *probe) { delete probe; }
const char *blit_adapter(BlitProbe *probe) { return probe->name.c_str(); }
const char *blit_error() { return error.c_str(); }
int blit_read(BlitProbe *probe, const void *fields, const std::uint32_t (*params)[8],
              int prior, const std::uint32_t *scissor, std::uint8_t *out) {
    try { probe->render(fields, *params, prior != 0, scissor, out); return 1; }
    catch (const std::exception &e) { error = e.what(); return 0; }
}
}
