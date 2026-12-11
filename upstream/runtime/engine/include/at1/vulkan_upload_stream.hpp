#pragma once

#include "at1/vulkan.h"
#include <stdexcept>
#include <utility>

namespace at1::vulkan {

// The logical resource keeps its immutable initialization until a consumer
// submits it. Cancellation of one recording does not transfer that ownership.
class UploadReceipt {
    // The native receipt already has shared ownership. Keep that owner
    // directly instead of allocating a second control block per resource.
    mutable At1VkUploadReceipt receipt_{};
public:
    UploadReceipt()=default;
    explicit UploadReceipt(At1VkUploadReceipt receipt) noexcept : receipt_(receipt) {}
    UploadReceipt(const UploadReceipt &other) noexcept : receipt_(other.receipt_) {
        if(receipt_)at1VkUploadReceiptAddRef(receipt_);
    }
    UploadReceipt(UploadReceipt &&other) noexcept : receipt_(std::exchange(other.receipt_,nullptr)) {}
    UploadReceipt &operator=(UploadReceipt other) noexcept {
        std::swap(receipt_,other.receipt_);return *this;
    }
    ~UploadReceipt() {if(receipt_)at1VkUploadReceiptRelease(receipt_);}
    explicit operator bool() const noexcept { return receipt_!=nullptr; }
    bool pending() const {
        if (!receipt_) return false;
        if (at1VkUploadReceiptPending(receipt_)) return true;
        at1VkUploadReceiptRelease(std::exchange(receipt_,nullptr));
        return false;
    }
    void use(At1VkEncoder encoder) const {
        if (pending() && !at1VkEncoderUseUploadReceipt(encoder,receipt_))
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
            if (!receipt) throw std::runtime_error("cannot seal Vulkan resource initialization");
            stream_=nullptr;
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
