// Submit uploads that reuse the same GPU buffer, then read each frame's copy.
#include <at1/vulkan.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {
std::atomic<unsigned> errors{};

void require(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", message);
        std::abort();
    }
}

std::uint32_t pattern(unsigned frame, unsigned word) {
    return (frame * 65537u) ^ (word * 2246822519u);
}
}

int main() {
    auto descriptor = AT1_VK_INSTANCE_DESCRIPTOR_INIT;
    descriptor.flags = At1VkInstanceFlag_Validation;
    auto instance = at1VkCreateInstance(&descriptor);
    require(instance, "create Vulkan instance");

    auto options = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    options.uncapturedErrorCallbackInfo.callback = [](At1VkDevice, At1VkErrorType, At1VkStringView, void *) {
        ++errors;
    };
    auto device = at1VkCreateDevice(instance, &options);
    require(device, "create Vulkan device");

    constexpr unsigned frames = 48, bytes = 128 * 1024;
    auto buffer = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    buffer.size = bytes;
    buffer.usage = At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst;
    auto src = at1VkDeviceCreateBuffer(device, &buffer);
    buffer.size = frames * bytes;
    buffer.usage = At1VkBufferUsage_CopyDst;
    buffer.memory = At1VkMemory_Readback;
    auto dst = at1VkDeviceCreateBuffer(device, &buffer);
    require(src && dst, "allocate source and readback buffers");

    std::array<std::uint32_t, bytes / sizeof(std::uint32_t)> data;
    unsigned first_unchecked = 0;
    for (unsigned frame = 0; frame < frames; ++frame) {
        for (unsigned word = 0; word < data.size(); ++word)
            data[word] = pattern(frame, word);
        at1VkUploadBuffer(device, src, 0, data.data(), bytes);
        auto encoder = at1VkBeginEncoding(device);
        require(encoder, "begin encoding");
        at1VkEncoderCopyBufferToBuffer(encoder, src, 0, dst, frame * bytes, bytes);
        auto command = at1VkEncoderFinish(encoder);
        require(command, "finish copy");
        auto fence = at1VkSubmit(device, 1, &command);
        require(fence != 0, "submit copy");
        at1VkCommandBufferRelease(command);
        at1VkEncoderRelease(encoder);

        if ((frame + 1) % 8 == 0) {
            at1VkDevicePoll(device, true, &fence);
            const unsigned offset = first_unchecked * bytes;
            const unsigned length = (frame + 1 - first_unchecked) * bytes;
            require(at1VkBufferInvalidate(dst, offset, length), "invalidate completed readback");
            auto pixels = static_cast<const std::uint32_t *>(at1VkBufferHostPointer(dst));
            require(pixels, "map completed readback");
            for (; first_unchecked <= frame; ++first_unchecked)
                for (unsigned word = 0; word < data.size(); ++word)
                    require(pixels[first_unchecked * data.size() + word] == pattern(first_unchecked, word),
                            "frame content changed or arrived out of order");
        }
    }
    at1VkBufferRelease(dst);
    at1VkBufferRelease(src);
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
    require(errors == 0, "Vulkan reported an error");
}
