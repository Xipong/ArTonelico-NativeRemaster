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
        for (std::size_t i = acknowledged_.load(std::memory_order_relaxed); i < size_; ++i) {
            auto &slot = slots_[offset(i)];
            if (slot.frame == frame) {
                slot.receipt.emplace(std::move(receipt));
                last_ack_ = frame;
                acknowledged_.store(i + 1, std::memory_order_release);
                return true;
            }
        }
        return false;
    }

    bool has_acknowledged() const noexcept {
        return acknowledged_.load(std::memory_order_acquire) != 0;
    }

    template<class Consumer>
    void drain(Consumer &&consume) {
        Range retired;
        {
            std::lock_guard lock(mutex_);
            retired = detach(acknowledged_.load(std::memory_order_relaxed));
        }
        std::array<Completion, Capacity> out{};
        std::size_t count = 0;
        for (std::size_t i = 0; i < retired.size; ++i) {
            const auto index = retired.index(i);
            auto &receipt = slots_[index].receipt;
            auto &source = sources_[index];
            if (receipt) {
                out[count++] = {std::unique_ptr<Source, ReleaseSource>{&*source, ReleaseSource{&source}},
                                std::move(*receipt)};
                receipt.reset();
            } else {
                source.reset();
            }
        }
        // The consumer may clear pending sources during a UI handoff; the
        // detached batch remains valid until this callback returns.
        std::forward<Consumer>(consume)(std::span<Completion>{out.data(), count});
    }

    void clear_pending() {
        discard_pending(std::nullopt);
    }
    void reset_timeline(std::uint32_t timeline) {
        discard_pending(timeline);
    }
private:
    struct Slot {
        std::uint64_t frame{};
        std::optional<Receipt> receipt;
    };
    struct Range {
        std::size_t head{}, size{};
        std::size_t index(std::size_t i) const { return (head + i) % Capacity; }
    };
    std::size_t offset(std::size_t n) const { return (head_ + n) % Capacity; }
    // Under mutex_. Only EE reuses detached slots. WSI can immediately ACK
    // the remaining range while EE releases old geometry and input payloads.
    Range detach(std::size_t count) {
        const Range retired{head_, count};
        head_ = offset(count);
        size_ -= count;
        acknowledged_.store(0, std::memory_order_relaxed);
        return retired;
    }
    void discard_pending(std::optional<std::uint32_t> timeline) {
        Range retired;
        {
            std::lock_guard lock(mutex_);
            retired = detach(size_);
            if (timeline) {
                last_ack_ = 0;
                timeline_ = *timeline;
            }
        }
        for (std::size_t i = 0; i < retired.size; ++i) {
            const auto index = retired.index(i);
            slots_[index].receipt.reset();
            sources_[index].reset();
        }
    }

    std::array<std::optional<Source>, Capacity> sources_; // EE-owned
    std::array<Slot, Capacity> slots_{};
    std::size_t head_{}, size_{};
    std::uint64_t last_ack_{};
    std::uint32_t timeline_{};
    std::mutex mutex_;
    std::atomic<std::size_t> acknowledged_{0};
};
} // namespace ps2::at1_input
