#pragma once

#include "at1/vulkan.h"
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace at1::vulkan {

// The logical resource keeps its immutable initialization until a consumer
// submits it. Cancellation of one recording does not transfer that ownership.
class UploadReceipt {
    using Native=std::remove_pointer_t<At1VkUploadReceipt>;
    mutable std::shared_ptr<Native> receipt_;
public:
    UploadReceipt()=default;
    explicit UploadReceipt(At1VkUploadReceipt receipt) : receipt_(receipt,at1VkUploadReceiptRelease) {}
    explicit operator bool() const noexcept { return bool(receipt_); }
    bool pending() const {
        if (!receipt_) return false;
        if (at1VkUploadReceiptPending(receipt_.get())) return true;
        receipt_.reset();
        return false;
    }
    void use(At1VkEncoder encoder) const {
        if (pending() && !at1VkEncoderUseUploadReceipt(encoder,receipt_.get()))
            throw std::runtime_error("cannot attach Vulkan resource initialization");
    }
};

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

    class Capture {
    public:
        explicit Capture(At1VkUploadStream stream) : stream_(stream) {
            if (!at1VkUploadStreamBeginCapture(stream_))
                throw std::runtime_error("cannot capture Vulkan resource initialization");
        }
        Capture(const Capture &)=delete;
        Capture &operator=(const Capture &)=delete;
        ~Capture() {
            if (stream_) {
                const auto receipt=at1VkUploadStreamEndCapture(stream_);
                if (receipt) at1VkUploadReceiptRelease(receipt);
            }
        }
        [[nodiscard]] UploadReceipt seal() {
            const auto receipt=at1VkUploadStreamEndCapture(stream_);
            stream_=nullptr;
            if (!receipt) throw std::runtime_error("cannot seal Vulkan resource initialization");
            return UploadReceipt(receipt);
        }
    private:
        At1VkUploadStream stream_;
    };
    [[nodiscard]] Capture capture() { return Capture(stream_); }
private:
    At1VkUploadStream stream_;
};

} // namespace at1::vulkan
