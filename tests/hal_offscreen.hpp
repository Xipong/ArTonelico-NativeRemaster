#pragma once

#include <at1/hal.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace hal_test {
template<auto Release>
struct ReleaseHandle {
    template<class T> void operator()(T *handle) const { Release(handle); }
};

template<class Handle, auto Release>
using Owned = std::unique_ptr<std::remove_pointer_t<Handle>, ReleaseHandle<Release>>;

inline void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

inline At1HalStringView text(std::string_view value) { return {value.data(), value.size()}; }

struct Gpu {
    Owned<At1HalContext, at1HalContextRelease> context;
    Owned<At1HalAdapter, at1HalAdapterRelease> adapter;
    Owned<At1HalDevice, at1HalDeviceRelease> device;
    Owned<At1HalQueue, at1HalQueueRelease> queue;
    std::string name;

    explicit Gpu(std::string_view backend, const At1HalDeviceDescriptor *desc = nullptr) {
        auto context_desc = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
        auto options = AT1_HAL_ADAPTER_OPTIONS_INIT;
        options.powerPreference = At1HalPowerPreference_LowPower;
        if (backend == "vulkan" || backend == "vulkan-cpu") {
            context_desc.backends = At1HalInstanceBackend_Vulkan;
            options.backendType = At1HalBackendType_Vulkan;
            options.forceFallbackAdapter = backend == "vulkan-cpu";
        } else if (backend == "dx12") {
            context_desc.backends = At1HalInstanceBackend_DX12;
            options.backendType = At1HalBackendType_D3D12;
        } else if (backend == "metal") {
            context_desc.backends = At1HalInstanceBackend_Metal;
            options.backendType = At1HalBackendType_Metal;
        } else {
            throw std::runtime_error("unsupported HAL fixture backend");
        }
        context.reset(at1HalCreateContext(&context_desc));
        require(bool(context), "initialize HAL context");
        adapter.reset(at1HalSelectAdapter(context.get(), &options));
        require(bool(adapter), "select requested HAL adapter");
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        require(at1HalAdapterGetInfo(adapter.get(), &info) == At1HalStatus_Success, "HAL adapter identity");
        name.assign(info.device.data, info.device.length);
        const bool exact = info.backendType == options.backendType;
        at1HalAdapterInfoFreeMembers(info);
        require(exact, "HAL selected the wrong backend");
        device.reset(at1HalOpenDevice(adapter.get(), desc));
        require(bool(device), "open HAL device");
        queue.reset(at1HalDeviceGetQueue(device.get()));
        require(bool(queue), "HAL queue");
    }

    Owned<At1HalBuffer, at1HalBufferRelease> buffer(std::size_t size, At1HalBufferUsage usage,
                                                    const void *data = nullptr) const {
        auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.mappedAtCreation = data != nullptr;
        Owned<At1HalBuffer, at1HalBufferRelease> handle(at1HalDeviceCreateBuffer(device.get(), &desc));
        require(bool(handle), "allocate HAL buffer");
        if (data) {
            auto *mapped = at1HalBufferGetMappedRange(handle.get(), 0, size);
            require(mapped, "map HAL buffer at creation");
            std::memcpy(mapped, data, size);
            at1HalBufferUnmap(handle.get());
        }
        return handle;
    }

    Owned<At1HalTexture, at1HalTextureRelease> texture(At1HalExtent3D size, At1HalTextureFormat format,
                                                         At1HalTextureUsage usage) const {
        auto desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size = size;
        desc.format = format;
        desc.usage = usage;
        Owned<At1HalTexture, at1HalTextureRelease> handle(at1HalDeviceCreateTexture(device.get(), &desc));
        require(bool(handle), "allocate HAL texture");
        return handle;
    }

    At1HalSubmissionIndex submit(At1HalEncoder encoder) const {
        Owned<At1HalCommandBuffer, at1HalCommandBufferRelease> commands(at1HalEncoderFinish(encoder, nullptr));
        require(bool(commands), "finish HAL commands");
        const auto recorded = commands.get();
        const auto index = at1HalSubmit(queue.get(), 1, &recorded);
        require(index != 0, "submit HAL commands");
        return index;
    }

    void read_buffer(At1HalBuffer source, std::size_t bytes, void *out) const {
        const auto *data = map_readback(source, bytes);
        std::memcpy(out, data, bytes);
        at1HalBufferUnmap(source);
    }

    void read_texture(At1HalEncoder encoder, At1HalTexture source, unsigned width, unsigned height,
                      std::uint8_t *out) const {
        const std::uint32_t row = width * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * height;
        auto readback = buffer(bytes, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
        auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = source;
        auto to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer = readback.get();
        to.layout = {0, pitch, height};
        const At1HalExtent3D extent{width, height, 1};
        at1HalEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
        submit(encoder);
        const auto *data = map_readback(readback.get(), bytes);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(out + std::size_t(row) * y, data + std::size_t(pitch) * y, row);
        at1HalBufferUnmap(readback.get());
    }

private:
    const std::uint8_t *map_readback(At1HalBuffer source, std::size_t bytes) const {
        auto status = At1HalMapAsyncStatus_Force32;
        auto callback = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.userdata1 = &status;
        callback.callback = [](At1HalMapAsyncStatus value, At1HalStringView, void *result) {
            *static_cast<At1HalMapAsyncStatus *>(result) = value;
        };
        at1HalBufferMapAsync(source, At1HalMapMode_Read, 0, bytes, callback);
        while (status == At1HalMapAsyncStatus_Force32) at1HalDevicePoll(device.get(), true, nullptr);
        require(status == At1HalMapAsyncStatus_Success, "map HAL readback");
        const auto *data = static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(source, 0, bytes));
        require(data, "access HAL readback");
        return data;
    }
};
}
