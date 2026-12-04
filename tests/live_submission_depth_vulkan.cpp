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
    auto descriptor = AT1_HAL_INSTANCE_DESCRIPTOR_INIT;
    descriptor.flags = At1HalInstanceFlag_Validation;
    auto instance = at1HalCreateInstance(&descriptor);
    require(instance, "create Vulkan instance");

    auto options = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    options.uncapturedErrorCallbackInfo.callback = [](At1HalDevice, At1HalErrorType, At1HalStringView, void *) {
        ++errors;
    };
    auto device = at1HalCreateDevice(instance, &options);
    require(device, "create Vulkan device");

    constexpr unsigned frames = 48, bytes = 128 * 1024;
    auto buffer = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    buffer.size = bytes;
    buffer.usage = At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst;
    auto src = at1HalDeviceCreateBuffer(device, &buffer);
    buffer.size = frames * bytes;
    buffer.usage = At1HalBufferUsage_CopyDst;
    buffer.memory = At1HalMemory_Readback;
    auto dst = at1HalDeviceCreateBuffer(device, &buffer);
    require(src && dst, "allocate source and readback buffers");

    std::array<std::uint32_t, bytes / sizeof(std::uint32_t)> data;
    unsigned first_unchecked = 0;
    for (unsigned frame = 0; frame < frames; ++frame) {
        for (unsigned word = 0; word < data.size(); ++word)
            data[word] = pattern(frame, word);
        at1HalUploadBuffer(device, src, 0, data.data(), bytes);
        auto encoder = at1HalBeginEncoding(device);
        require(encoder, "begin encoding");
        at1HalEncoderCopyBufferToBuffer(encoder, src, 0, dst, frame * bytes, bytes);
        auto command = at1HalEncoderFinish(encoder);
        require(command, "finish copy");
        auto fence = at1HalSubmit(device, 1, &command);
        require(fence != 0, "submit copy");
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);

        if ((frame + 1) % 8 == 0) {
            at1HalDevicePoll(device, true, &fence);
            const unsigned offset = first_unchecked * bytes;
            const unsigned length = (frame + 1 - first_unchecked) * bytes;
            require(at1HalBufferInvalidate(dst, offset, length), "invalidate completed readback");
            auto pixels = static_cast<const std::uint32_t *>(at1HalBufferHostPointer(dst));
            require(pixels, "map completed readback");
            for (; first_unchecked <= frame; ++first_unchecked)
                for (unsigned word = 0; word < data.size(); ++word)
                    require(pixels[first_unchecked * data.size() + word] == pattern(first_unchecked, word),
                            "frame content changed or arrived out of order");
        }
    }
    at1HalBufferRelease(dst);
    at1HalBufferRelease(src);
    at1HalDeviceRelease(device);
    at1HalInstanceRelease(instance);
    require(errors == 0, "Vulkan reported an error");
}
