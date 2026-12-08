#pragma once
#include <algorithm>
#include <array>
#include <deque>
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
        std::uint64_t frame{};
    };

    // Only the EE accesses the source payload, including while building a frame.
    Source *submit(std::uint64_t frame, std::size_t limit = Capacity, bool image_can_recover = false) {
        std::size_t index = 0;
        {
            std::lock_guard lock(mutex_);
            if (frame <= last_submitted_) return nullptr;
            if (size_ >= limit || size_ == Capacity) {
                if (image_can_recover) {
                    untracked_.push_back(frame);
                    last_submitted_ = frame;
                }
                return nullptr;
            }
            while (index < Capacity && sources_[index]) ++index;
            if (index == Capacity) return nullptr;
            order_[size_++] = index;
            slots_[index].frame = frame;
            last_submitted_ = frame;
        }
        return &sources_[index].emplace(frame);
    }

    bool acknowledge(std::uint64_t frame, std::uint32_t timeline, Receipt receipt) {
        std::lock_guard lock(mutex_);
        if (timeline != timeline_ || frame <= last_shown_) return false;
        for (std::size_t i = 0; i < size_; ++i) {
            auto &slot = slots_[order_[i]];
            if (slot.frame != frame) continue;
            if (slot.receipt) return false;
            // A dropped queued picture can finish before an older in-flight
            // Present. Only a picture actually shown supersedes its predecessors.
            if (receipt.shown) {
                advance_display(frame);
                displayed_.reset();
            }
            slot.receipt.emplace(std::move(receipt));
            acknowledged_.store(true, std::memory_order_release);
            return true;
        }
        // The native image carries its own immutable action map when EE
        // storage filled before this source. Keep one real display result;
        // only the EE can validate its source against the current menu.
        const auto id = std::lower_bound(untracked_.begin(),untracked_.end(),frame);
        if (id==untracked_.end() || *id!=frame) return false;
        if (receipt.shown) {
            advance_display(frame);
            displayed_.emplace(std::move(receipt));
            acknowledged_.store(true, std::memory_order_release);
        } else {
            untracked_.erase(id);
        }
        return true;
    }

    bool has_acknowledged() const noexcept {
        return acknowledged_.load(std::memory_order_acquire);
    }

    template<class Consumer>
    void drain(Consumer &&consume) {
        Range retired;
        std::optional<Completion> display;
        {
            std::lock_guard lock(mutex_);
            retired = detach(false);
            if (displayed_) {
                display.emplace(Completion{nullptr,std::move(*displayed_),last_shown_});
                displayed_.reset();
            }
        }
        std::array<Completion, Capacity+1> out{};
        std::size_t count = 0;
        for (std::size_t i = 0; i < retired.size; ++i) {
            const auto index = retired.indices[i];
            auto &receipt = slots_[index].receipt;
            auto &source = sources_[index];
            if (receipt) {
                out[count++] = {std::unique_ptr<Source, ReleaseSource>{&*source, ReleaseSource{&source}},
                                std::move(*receipt),slots_[index].frame};
                receipt.reset();
            } else {
                source.reset();
            }
        }
        if (display) out[count++] = std::move(*display);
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
        std::array<std::size_t, Capacity> indices{};
        std::size_t size{};
    };
    // Keep outstanding sources ordered while freeing individually dropped
    // pictures immediately, even when an older Present is still in flight.
    Range detach(bool all) {
        Range retired;
        std::size_t pending = 0;
        for (std::size_t i = 0; i < size_; ++i) {
            const auto index = order_[i];
            const auto &slot = slots_[index];
            if (all || slot.receipt || slot.frame <= last_shown_) retired.indices[retired.size++] = index;
            else order_[pending++] = index;
        }
        size_ = pending;
        acknowledged_.store(false, std::memory_order_relaxed);
        return retired;
    }
    void discard_pending(std::optional<std::uint32_t> timeline) {
        Range retired;
        {
            std::lock_guard lock(mutex_);
            retired = detach(true);
            displayed_.reset();
            untracked_.clear();
            last_shown_ = last_submitted_;
            if (timeline) {
                last_shown_ = last_submitted_ = 0;
                timeline_ = *timeline;
            }
        }
        for (std::size_t i = 0; i < retired.size; ++i) {
            const auto index = retired.indices[i];
            slots_[index].receipt.reset();
            sources_[index].reset();
        }
    }

    std::array<std::optional<Source>, Capacity> sources_; // EE-owned
    std::array<Slot, Capacity> slots_{};
    std::array<std::size_t, Capacity> order_{};
    std::size_t size_{};
    void advance_display(std::uint64_t frame) {
        last_shown_=frame;
        while (!untracked_.empty() && untracked_.front()<=frame) untracked_.pop_front();
    }
    // Only IDs, released by the terminal callback for each native picture.
    // Their lifetime follows the bounded render ring plus pending/in-flight
    // scanouts. The potentially large input snapshots stay at Capacity.
    std::deque<std::uint64_t> untracked_;
    std::uint64_t last_shown_{}, last_submitted_{};
    std::uint32_t timeline_{};
    std::optional<Receipt> displayed_;
    std::mutex mutex_;
    std::atomic<bool> acknowledged_{false};
};
} // namespace ps2::at1_input
