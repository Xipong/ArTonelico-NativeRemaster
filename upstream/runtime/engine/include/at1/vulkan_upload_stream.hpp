#pragma once

#include "at1/vulkan.h"
#include <stdexcept>

namespace at1::vulkan {

class UploadStream {
public:
    explicit UploadStream(At1VkDevice device) : stream_(at1VkDeviceCreateUploadStream(device)) {
        if (!stream_) throw std::runtime_error("cannot create Vulkan recording upload stream");
    }
    UploadStream(const UploadStream &) = delete;
    UploadStream &operator=(const UploadStream &) = delete;
    ~UploadStream() { at1VkUploadStreamRelease(stream_); }

    class Recording {
    public:
        Recording(At1VkUploadStream stream, At1VkEncoder encoder) : stream_(stream), encoder_(encoder) {
            if (!at1VkUploadStreamEnter(stream_,encoder_))
                throw std::runtime_error("cannot enter Vulkan recording upload stream");
        }
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
        ~Recording() { if (stream_) at1VkUploadStreamLeave(stream_,nullptr); }
        void seal() {
            if (!at1VkUploadStreamLeave(stream_,encoder_))
                throw std::runtime_error("cannot seal Vulkan recording uploads");
            stream_=nullptr;
        }
    private:
        At1VkUploadStream stream_;
        At1VkEncoder encoder_;
    };

    [[nodiscard]] Recording record(At1VkEncoder encoder) { return {stream_,encoder}; }
private:
    At1VkUploadStream stream_;
};

} // namespace at1::vulkan
