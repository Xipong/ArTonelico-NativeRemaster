#pragma once

#include <at1/vulkan.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace vulkan_test {
template<auto Release>
struct ReleaseHandle {
    template<class T> void operator()(T *handle) const { Release(handle); }
};

template<class Handle, auto Release>
using Owned = std::unique_ptr<std::remove_pointer_t<Handle>, ReleaseHandle<Release>>;

inline void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

inline At1VkStringView text(std::string_view value) { return {value.data(), value.size()}; }

inline void copy_to_buffer(At1VkEncoder encoder, At1VkTexture texture, At1VkBuffer buffer,
                           At1VkExtent3D extent, At1VkTexelCopyBufferLayout layout,
                           At1VkTextureAspect aspect = At1VkTextureAspect_Undefined,
                           At1VkOrigin3D origin = {}, unsigned mip = 0) {
    auto from = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture = texture;
    from.aspect = aspect;
    from.origin = origin;
    from.mipLevel = mip;
    auto to = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer = buffer;
    to.layout = layout;
    at1VkEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
}

inline At1VkSubmissionIndex submit_commands(At1VkDevice device, At1VkEncoder encoder,
                                             const char *label = "submit Vulkan commands") {
    Owned<At1VkCommandBuffer, at1VkCommandBufferRelease> commands(at1VkEncoderFinish(encoder));
    require(bool(commands), label);
    const auto recorded = commands.get();
    const auto index = at1VkSubmit(device, 1, &recorded);
    require(index != 0, label);
    return index;
}

struct Gpu {
    Owned<At1VkInstance, at1VkInstanceRelease> context;
    Owned<At1VkDevice, at1VkDeviceRelease> device;
    std::string name;

    explicit Gpu(std::string_view backend, const At1VkDeviceDescriptor *desc = nullptr) {
        if (backend != "vulkan" && backend != "vulkan-cpu")
            throw std::runtime_error("unsupported Vulkan device selection");
        context.reset(at1VkCreateInstance(nullptr));
        require(bool(context), "initialize Vulkan instance");
        auto descriptor = desc ? *desc : AT1_VK_DEVICE_DESCRIPTOR_INIT;
        descriptor.preference = backend == "vulkan-cpu" ? At1VkDevicePreference_Software : At1VkDevicePreference_LowPower;
        device.reset(at1VkCreateDevice(context.get(), &descriptor));
        require(bool(device), "create Vulkan device");
        auto info = AT1_VK_DEVICE_INFO_INIT;
        require(at1VkDeviceGetInfo(device.get(), &info) == At1VkStatus_Success, "Vulkan device identity");
        require(backend != "vulkan-cpu" || info.deviceType == At1VkDeviceType_CPU, "requested software Vulkan device");
        name.assign(info.device.data, info.device.length);
    }

    Owned<At1VkBuffer, at1VkBufferRelease> buffer(std::size_t size, At1VkBufferUsage usage,
                                                    const void *data = nullptr, At1VkMemory memory = At1VkMemory_Device) const {
        auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.memory = data ? At1VkMemory_Upload : memory;
        Owned<At1VkBuffer, at1VkBufferRelease> handle(at1VkDeviceCreateBuffer(device.get(), &desc));
        require(bool(handle), "allocate Vulkan buffer");
        if (data) {
            auto *mapped = at1VkBufferHostPointer(handle.get());
            require(mapped, "host upload buffer address");
            std::memcpy(mapped, data, size);
            require(at1VkBufferFlush(handle.get(), 0, size), "publish Vulkan buffer contents");
        }
        return handle;
    }

    Owned<At1VkTexture, at1VkTextureRelease> texture(At1VkExtent3D size, At1VkTextureFormat format,
                                                         At1VkTextureUsage usage) const {
        auto desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size = size;
        desc.format = format;
        desc.usage = usage;
        Owned<At1VkTexture, at1VkTextureRelease> handle(at1VkDeviceCreateTexture(device.get(), &desc));
        require(bool(handle), "allocate Vulkan texture");
        return handle;
    }

    At1VkSubmissionIndex submit(At1VkEncoder encoder) const {
        return submit_commands(device.get(), encoder);
    }

    void read_buffer(At1VkBuffer source, std::size_t bytes, void *out, At1VkSubmissionIndex producing) const {
        const auto *data = readback_data(source, bytes, producing);
        std::memcpy(out, data, bytes);
    }

    void read_texture(At1VkEncoder encoder, At1VkTexture source, unsigned width, unsigned height,
                      std::uint8_t *out) const {
        const std::uint32_t row = width * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * height;
        auto readback = buffer(bytes, At1VkBufferUsage_CopyDst, nullptr, At1VkMemory_Readback);
        copy_to_buffer(encoder, source, readback.get(), {width, height, 1}, {0, pitch, height});
        const auto producing = submit(encoder);
        const auto *data = readback_data(readback.get(), bytes, producing);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(out + std::size_t(row) * y, data + std::size_t(pitch) * y, row);
    }

private:
    const std::uint8_t *readback_data(At1VkBuffer source, std::size_t bytes, At1VkSubmissionIndex producing) const {
        require(producing, "readback requires a producing submission");
        at1VkDevicePoll(device.get(), true, &producing);
        require(at1VkBufferInvalidate(source, 0, bytes), "invalidate completed readback");
        const auto *data = static_cast<const std::uint8_t *>(at1VkBufferHostPointer(source));
        require(data, "access Vulkan readback");
        return data;
    }
};
}
