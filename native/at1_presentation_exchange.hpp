#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace ps2::at1_input {
// The EE submits in source-frame order and consumes drained sources before
// submitting again. Render threads acknowledge frame IDs with their own receipts.
template<class Source, class Receipt, std::size_t Capacity>
class PresentationExchange {
    static_assert(Capacity > 0);
    // A drained source stays in its existing EE-owned storage only for the
    // consumer callback. No heap allocation or copy of the snapshot.
    struct ReleaseSource {
        std::optional<Source> *slot{};
        void operator()(Source *) const noexcept { slot->reset(); }
    };
public:
    struct Completion {
        std::unique_ptr<Source, ReleaseSource> source{};
        Receipt receipt{};
    };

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

    template<class Consumer>
    void drain(Consumer &&consume) {
        std::array<Completion, Capacity> out{};
        std::size_t count = 0;
        {
            std::lock_guard lock(mutex_);
            while (size_ && slots_[head_].frame <= last_ack_) {
                auto &receipt = slots_[head_].receipt;
                auto &source = sources_[head_];
                if (receipt) {
                    out[count++] = {std::unique_ptr<Source, ReleaseSource>{&*source, ReleaseSource{&source}},
                                    std::move(*receipt)};
                    receipt.reset();
                } else {
                    // A frame skipped by a monotonic ACK can never complete.
                    source.reset();
                }
                head_ = offset(1);
                --size_;
            }
            ready_.store(false, std::memory_order_relaxed);
        }
        // The consumer may clear pending sources during a UI handoff; the
        // detached batch remains valid until this callback returns.
        std::forward<Consumer>(consume)(std::span<Completion>{out.data(), count});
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
        // Only queued slots belong to clear_pending. Drained sources are
        // owned by their active callback and must not be invalidated here.
        while (size_) {
            sources_[head_].reset();
            slots_[head_] = {};
            head_ = offset(1);
            --size_;
        }
        head_ = 0;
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
