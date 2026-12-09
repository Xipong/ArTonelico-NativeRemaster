#pragma once

#include <at1/vulkan.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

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

inline auto make_buffer(At1VkDevice device, std::size_t size, At1VkBufferUsage usage,
                        const void *data = nullptr, At1VkMemory memory = At1VkMemory_Device) {
    auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size = size;
    desc.usage = usage;
    desc.memory = data ? At1VkMemory_Upload : memory;
    Owned<At1VkBuffer, at1VkBufferRelease> handle(at1VkDeviceCreateBuffer(device, &desc));
    require(bool(handle), "allocate Vulkan buffer");
    if (data) {
        auto *mapped = at1VkBufferHostPointer(handle.get());
        require(mapped, "host upload buffer address");
        std::memcpy(mapped, data, size);
        require(at1VkBufferFlush(handle.get(), 0, size), "publish Vulkan buffer contents");
    }
    return handle;
}


inline const std::uint8_t *readback_data(At1VkDevice device, At1VkBuffer buffer, std::size_t bytes,
                                         At1VkSubmissionIndex producing) {
    require(producing && at1VkDevicePoll(device, true, &producing), "wait for readback submission");
    require(at1VkBufferInvalidate(buffer, 0, bytes), "invalidate completed readback");
    const auto *data = static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buffer));
    require(data, "access Vulkan readback");
    return data;
}

// A diagnostic capture is already host-visible. Its producer receipt is the
// only completion proof; reading it never records another copy or submission.
class Readback {
    At1VkDevice device_;
    Owned<At1VkBuffer, at1VkBufferRelease> buffer_;
public:
    Readback(At1VkDevice device,std::size_t bytes)
        : device_(device),buffer_(make_buffer(device,bytes,
            At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc,nullptr,At1VkMemory_Readback)) {}
    At1VkBuffer get() const noexcept { return buffer_.get(); }
    const std::uint8_t *data(std::size_t bytes,At1VkSubmissionIndex producing) const {
        require(bytes && bytes<=at1VkBufferGetSize(get()),"readback byte range");
        return readback_data(device_,get(),bytes,producing);
    }
    bool read(std::size_t bytes,void *output,At1VkSubmissionIndex producing) const {
        if(!output || !bytes || bytes>at1VkBufferGetSize(get()))return false;
        std::memcpy(output,data(bytes,producing),bytes);
        return true;
    }
};

inline bool capture_buffer(At1VkDevice device,At1VkBuffer source,std::size_t bytes,void *output) {
    if(!source || !output || !bytes || bytes>at1VkBufferGetSize(source))return false;
    Readback capture(device,bytes);
    Owned<At1VkEncoder,at1VkEncoderRelease> encoder(at1VkBeginEncoding(device));
    require(bool(encoder),"begin device buffer capture");
    at1VkEncoderCopyBufferToBuffer(encoder.get(),source,0,capture.get(),0,bytes);
    return capture.read(bytes,output,submit_commands(device,encoder.get()));
}

inline void copy_rows(void *output, const std::uint8_t *source, unsigned row, unsigned pitch, unsigned height) {
    auto *bytes = static_cast<std::uint8_t *>(output);
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(bytes + std::size_t(row) * y, source + std::size_t(pitch) * y, row);
}

template<class Pixel>
struct AttachmentPixels {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const AttachmentPixels &) const = default;
};

template<class Pixel>
AttachmentPixels<Pixel> read_attachments(At1VkDevice device, At1VkEncoder encoder, unsigned width,
                                         unsigned height, At1VkTexture color, At1VkTexture depth = nullptr) {
    static_assert(sizeof(Pixel) == 4 && sizeof(float) == 4);
    const auto row = width * sizeof(Pixel);
    const auto pitch = (width * 4 + 255) & ~255u;
    const auto plane = std::size_t(pitch) * height;
    const auto bytes = depth ? 2 * plane : plane;
    const Readback buffer(device, bytes);
    const At1VkExtent3D extent{width, height, 1};
    copy_to_buffer(encoder, color, buffer.get(), extent, {0, pitch, height});
    if (depth)
        copy_to_buffer(encoder, depth, buffer.get(), extent, {plane, pitch, height}, At1VkTextureAspect_DepthOnly);
    const auto *data = buffer.data(bytes, submit_commands(device, encoder));
    AttachmentPixels<Pixel> pixels;
    pixels.color.resize(std::size_t(width) * height);
    copy_rows(pixels.color.data(), data, row, pitch, height);
    if (depth) {
        pixels.depth.resize(pixels.color.size());
        copy_rows(pixels.depth.data(), data + plane, row, pitch, height);
    }
    return pixels;
}

struct DiagnosticDevice {
    std::atomic_uint errors{};
    Owned<At1VkInstance, at1VkInstanceRelease> instance;
    Owned<At1VkDevice, at1VkDeviceRelease> device;

    DiagnosticDevice() {
        instance.reset(at1VkCreateInstance(nullptr));
        require(bool(instance), "initialize Vulkan instance");
        auto desc = AT1_VK_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1 = &errors;
        desc.uncapturedErrorCallbackInfo.callback = [](At1VkDevice, At1VkErrorType, At1VkStringView message, void *data) {
            ++*static_cast<std::atomic_uint *>(data);
            std::cerr.write(message.data, message.length) << '\n';
        };
        device.reset(at1VkCreateDevice(instance.get(), &desc));
        require(bool(device), "create Vulkan device");
    }
};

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

    auto buffer(std::size_t size, At1VkBufferUsage usage, const void *data = nullptr,
                At1VkMemory memory = At1VkMemory_Device) const {
        return make_buffer(device.get(), size, usage, data, memory);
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
        const auto *data = readback_data(device.get(), source, bytes, producing);
        std::memcpy(out, data, bytes);
    }

    void read_texture(At1VkEncoder encoder, At1VkTexture source, unsigned width, unsigned height,
                      std::uint8_t *out) const {
        const std::uint32_t row = width * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * height;
        const Readback readback(device.get(), bytes);
        copy_to_buffer(encoder, source, readback.get(), {width, height, 1}, {0, pitch, height});
        const auto producing = submit(encoder);
        const auto *data = readback.data(bytes, producing);
        copy_rows(out, data, row, pitch, height);
    }
};
}
