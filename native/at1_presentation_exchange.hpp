#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <utility>

namespace ps2::at1_input {
// The EE submits in source-frame order and consumes the returned batch before
// submitting again. Render threads acknowledge frame IDs with their own receipts.
template<class Source, class Receipt, std::size_t Capacity>
class PresentationExchange {
    static_assert(Capacity > 0);
public:
    struct Completion {
        Source *source{};
        Receipt receipt{};
    };
    using Batch = std::array<Completion, Capacity>;

    // Only the EE accesses the source payload, including while building a frame.
    Source *submit(std::uint64_t frame, std::size_t limit = Capacity) {
        std::size_t index;
        {
            std::lock_guard lock(mutex_);
            if (size_ >= limit || size_ == Capacity || frame <= last_ack_) return nullptr;
            if (size_ && frame <= slots_[offset(size_ - 1)].frame) return nullptr;
            index = offset(size_++);
            slots_[index].frame = frame;
        }
        return &sources_[index].emplace(frame);
    }

    bool acknowledge(std::uint64_t frame, std::uint32_t timeline, Receipt receipt) {
        std::lock_guard lock(mutex_);
        if (timeline != timeline_ || frame <= last_ack_) return false;
        for (std::size_t i = 0; i < size_; ++i) {
            auto &slot = slots_[offset(i)];
            if (slot.frame == frame) {
                slot.receipt.emplace(std::move(receipt));
                last_ack_ = frame;
                ready_.store(true, std::memory_order_release);
                return true;
            }
        }
        return false;
    }

    bool has_acknowledged() const noexcept {
        return ready_.load(std::memory_order_acquire);
    }

    std::span<Completion> drain(Batch &out) {
        std::lock_guard lock(mutex_);
        std::size_t count = 0;
        while (size_ && slots_[head_].frame <= last_ack_) {
            auto &receipt = slots_[head_].receipt;
            if (receipt) {
                out[count++] = {&*sources_[head_], std::move(*receipt)};
                receipt.reset();
            }
            // An older frame skipped by a monotonic ACK can never complete.
            head_ = offset(1);
            --size_;
        }
        ready_.store(false, std::memory_order_relaxed);
        return {out.data(), count};
    }

    void clear_pending() {
        std::lock_guard lock(mutex_);
        clear_locked();
    }
    void reset_timeline(std::uint32_t timeline) {
        std::lock_guard lock(mutex_);
        clear_locked();
        last_ack_ = 0;
        timeline_ = timeline;
    }
private:
    struct Slot {
        std::uint64_t frame{};
        std::optional<Receipt> receipt;
    };
    std::size_t offset(std::size_t n) const { return (head_ + n) % Capacity; }
    void clear_locked() {
        slots_ = {};
        size_ = head_ = 0;
        ready_.store(false, std::memory_order_relaxed);
    }

    std::array<std::optional<Source>, Capacity> sources_; // EE-owned
    std::array<Slot, Capacity> slots_{};
    std::size_t head_{}, size_{};
    std::uint64_t last_ack_{};
    std::uint32_t timeline_{};
    std::mutex mutex_;
    std::atomic<bool> ready_{false};
};
} // namespace ps2::at1_input
