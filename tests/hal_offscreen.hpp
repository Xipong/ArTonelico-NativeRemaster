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
    Owned<At1HalInstance, at1HalInstanceRelease> context;
    Owned<At1HalDevice, at1HalDeviceRelease> device;
    std::string name;

    explicit Gpu(std::string_view backend, const At1HalDeviceDescriptor *desc = nullptr) {
        if (backend != "vulkan" && backend != "vulkan-cpu")
            throw std::runtime_error("unsupported Vulkan device selection");
        context.reset(at1HalCreateInstance(nullptr));
        require(bool(context), "initialize Vulkan instance");
        auto descriptor = desc ? *desc : AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        descriptor.preference = backend == "vulkan-cpu" ? At1HalDevicePreference_Software : At1HalDevicePreference_LowPower;
        device.reset(at1HalCreateDevice(context.get(), &descriptor));
        require(bool(device), "create Vulkan device");
        auto info = AT1_HAL_DEVICE_INFO_INIT;
        require(at1HalDeviceGetInfo(device.get(), &info) == At1HalStatus_Success, "Vulkan device identity");
        require(backend != "vulkan-cpu" || info.deviceType == At1HalDeviceType_CPU, "requested software Vulkan device");
        name.assign(info.device.data, info.device.length);
    }

    Owned<At1HalBuffer, at1HalBufferRelease> buffer(std::size_t size, At1HalBufferUsage usage,
                                                    const void *data = nullptr, At1HalMemory memory = At1HalMemory_Device) const {
        auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.memory = data ? At1HalMemory_Upload : memory;
        Owned<At1HalBuffer, at1HalBufferRelease> handle(at1HalDeviceCreateBuffer(device.get(), &desc));
        require(bool(handle), "allocate HAL buffer");
        if (data) {
            auto *mapped = at1HalBufferHostPointer(handle.get());
            require(mapped, "host upload buffer address");
            std::memcpy(mapped, data, size);
            require(at1HalBufferFlush(handle.get(), 0, size), "publish HAL buffer contents");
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
        const auto index = at1HalSubmit(device.get(), 1, &recorded);
        require(index != 0, "submit HAL commands");
        return index;
    }

    void read_buffer(At1HalBuffer source, std::size_t bytes, void *out, At1HalSubmissionIndex producing) const {
        const auto *data = readback_data(source, bytes, producing);
        std::memcpy(out, data, bytes);
    }

    void read_texture(At1HalEncoder encoder, At1HalTexture source, unsigned width, unsigned height,
                      std::uint8_t *out) const {
        const std::uint32_t row = width * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * height;
        auto readback = buffer(bytes, At1HalBufferUsage_CopyDst, nullptr, At1HalMemory_Readback);
        auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = source;
        auto to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer = readback.get();
        to.layout = {0, pitch, height};
        const At1HalExtent3D extent{width, height, 1};
        at1HalEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
        const auto producing = submit(encoder);
        const auto *data = readback_data(readback.get(), bytes, producing);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(out + std::size_t(row) * y, data + std::size_t(pitch) * y, row);
    }

private:
    const std::uint8_t *readback_data(At1HalBuffer source, std::size_t bytes, At1HalSubmissionIndex producing) const {
        require(producing, "readback requires a producing submission");
        at1HalDevicePoll(device.get(), true, &producing);
        require(at1HalBufferInvalidate(source, 0, bytes), "invalidate completed readback");
        const auto *data = static_cast<const std::uint8_t *>(at1HalBufferHostPointer(source));
        require(data, "access HAL readback");
        return data;
    }
};
}
