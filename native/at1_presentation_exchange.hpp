#pragma once
#include <algorithm>
#include <array>
#include <map>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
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
                    if(!untracked_.empty() && frame-1==untracked_.rbegin()->second)
                        untracked_.rbegin()->second=frame;
                    else untracked_.emplace_hint(untracked_.end(),frame,frame);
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
        // Releasing a previous image may free its immutable action map.
        // Do that after unlocking, just as drain does for source snapshots.
        std::optional<Receipt> displaced;
        const bool shown=receipt.shown;
        bool prune=false;
        {
            std::lock_guard lock(mutex_);
            if (timeline != timeline_ || frame <= last_shown_) return false;
            Slot *tracked=nullptr;
            for(std::size_t i=0;i<size_;++i) {
                auto &slot=slots_[order_[i]];
                if(slot.frame==frame) {tracked=&slot;break;}
            }
            if(tracked) {
                if(tracked->receipt)return false;
                tracked->receipt.emplace(std::move(receipt));
            } else {
                // A missing EE snapshot is recoverable only for a source
                // whose own image was admitted. A dropped receipt is terminal.
                auto run=untracked_.upper_bound(frame);
                if(run==untracked_.begin() || std::prev(run)->second<frame)return false;
                --run;
                if(!shown) {drop(run,frame);return true;}
            }
            if(shown) {
                last_shown_=frame;
                prune=!untracked_.empty() && untracked_.begin()->second<=frame;
                displaced.swap(displayed_);
                if(!tracked)displayed_.emplace(std::move(receipt));
            }
            acknowledged_.store(true,std::memory_order_release);
        }
        if(prune)release_superseded();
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
        Runs discarded;
        std::optional<Receipt> displaced;
        {
            std::lock_guard lock(mutex_);
            retired = detach(true);
            displaced.swap(displayed_);
            discarded.swap(untracked_);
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
    // Monotonic source IDs form contiguous runs while the renderer is
    // stopped. Keep gaps and terminal out-of-order drops exact.
    using Runs=std::map<std::uint64_t,std::uint64_t>;
    Runs untracked_;
    void drop(Runs::iterator run,std::uint64_t frame) {
        const auto [first,last]=*run;
        if(first==last) {untracked_.erase(run);return;}
        if(first==frame) {
            auto node=untracked_.extract(run);
            node.key()=frame+1;
            untracked_.insert(std::move(node));
        } else {
            if(frame!=last)untracked_.emplace_hint(std::next(run),frame+1,last);
            run->second=frame-1;
        }
    }
    void release_superseded() {
        Runs discarded;
        for(;;) {
            std::lock_guard lock(mutex_);
            if(untracked_.empty() || untracked_.begin()->second>last_shown_)return;
            if(untracked_.rbegin()->second<=last_shown_) {
                discarded.swap(untracked_);
                return;
            }
            // Sparse admissions or out-of-order drops can split a long
            // sequence into many runs. Bound each critical section even if
            // a late WSI completion supersedes all but the very last range.
            for(unsigned n=0;n<16 && untracked_.begin()->second<=last_shown_;++n)
                untracked_.erase(untracked_.begin());
        }
    }
    std::uint64_t last_shown_{}, last_submitted_{};
    std::uint32_t timeline_{};
    std::optional<Receipt> displayed_;
    std::mutex mutex_;
    std::atomic<bool> acknowledged_{false};
};
} // namespace ps2::at1_input
