#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <utility>

namespace ps2::at1_input {
// The EE owns the source snapshots. Graphics reads published frame IDs and
// sends back receipts. Only graphics callbacks serialize with each other.
template<class Source, class Receipt, std::size_t Capacity>
class PresentationExchange {
    static_assert(Capacity > 0);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    struct ReleaseSource {
        std::optional<Source> *slot{};
        void operator()(Source *) const noexcept { slot->reset(); }
    };
    struct Slot {
        std::atomic<std::uint64_t> frame{};
        std::optional<Source> source;
        std::optional<Receipt> result; // EE only, while draining
    };
    struct Event {
        std::uint64_t frame, generation;
        Receipt receipt;
        Event *next{};
    };
    static_assert(std::atomic<Event *>::is_always_lock_free);

    // Only overflow images need an admission journal. Consecutive IDs occupy
    // one interval even if graphics is stopped for the entire session. A
    // successor closes its predecessor. The graphics reader owns retirement.
    struct Run {
        std::uint64_t first,generation;
        std::atomic<std::uint64_t> last;
        std::atomic<Run *> next{};
        Run(std::uint64_t frame,std::uint64_t epoch):first(frame),generation(epoch),last(frame) {}
    };
    Run *write_=new Run(0,0);
    Run *read_=write_;
    std::uint64_t read_through_{};

    std::array<Slot, Capacity> slots_{};
    std::array<std::size_t, Capacity> order_{};
    std::size_t size_{};
    std::uint64_t last_submitted_{};
    std::atomic<std::uint64_t> generation_{};
    std::atomic<std::uint32_t> timeline_{};

    std::mutex graphics_;
    std::uint64_t observed_generation_{},last_shown_{};
    std::array<std::uint64_t,Capacity> accepted_{};
    using Runs=std::map<std::uint64_t,std::uint64_t>;
    Runs eligible_;
    // Tracked responses survive later shows. Of image-owned responses, only
    // the latest shown image can supply an action map to the next EE drain.
    std::atomic<Event *> tracked_{},image_{};

    void admit_image(std::uint64_t frame) {
        const auto generation=generation_.load(std::memory_order_relaxed);
        if(write_->first && write_->generation==generation && frame-1==write_->last.load(std::memory_order_relaxed)) {
            write_->last.store(frame,std::memory_order_release);
            return;
        }
        auto *previous=write_;
        write_=new Run(frame,generation);
        previous->next.store(write_,std::memory_order_release);
    }
    void collect_admissions(std::uint64_t generation) {
        if(observed_generation_!=generation) {
            observed_generation_=generation;
            eligible_.clear();
            last_shown_=0;
            accepted_.fill(0);
        }
        for(;;) {
            // A run from a concurrent reset belongs to the next observation.
            if(read_->generation>generation)return;
            auto *next=read_->next.load(std::memory_order_acquire);
            const auto last=read_->last.load(std::memory_order_acquire);
            if(read_->first && read_->generation==generation && last>read_through_ && last>last_shown_) {
                const auto first=std::max({read_->first,read_through_+1,last_shown_+1});
                if(!eligible_.empty() && eligible_.rbegin()->second==first-1)
                    eligible_.rbegin()->second=last;
                else eligible_.emplace_hint(eligible_.end(),first,last);
            }
            read_through_=last;
            if(!next)return;
            delete std::exchange(read_,next);
            read_through_=0;
        }
    }
    void drop(Runs::iterator run,std::uint64_t frame) {
        const auto [first,last]=*run;
        if(first==last) {eligible_.erase(run);return;}
        if(first==frame) {
            auto node=eligible_.extract(run);
            node.key()=frame+1;
            eligible_.insert(std::move(node));
        } else {
            if(frame!=last)eligible_.emplace_hint(std::next(run),frame+1,last);
            run->second=frame-1;
        }
    }
    void post_tracked(Event *event) noexcept {
        event->next=tracked_.load(std::memory_order_relaxed);
        while(!tracked_.compare_exchange_weak(event->next,event,std::memory_order_release,std::memory_order_relaxed)) {}
    }
    static void discard_events(Event *event) noexcept {
        while(event) {
            auto *next=event->next;
            delete event;
            event=next;
        }
    }
public:
    struct Completion {
        std::unique_ptr<Source, ReleaseSource> source{};
        Receipt receipt{};
        std::uint64_t frame{};
    };

    ~PresentationExchange() {
        discard_events(tracked_.load(std::memory_order_relaxed));
        delete image_.load(std::memory_order_relaxed);
        while(read_) {
            auto *next=read_->next.load(std::memory_order_relaxed);
            delete std::exchange(read_,next);
        }
    }
    Source *submit(std::uint64_t frame, std::size_t limit = Capacity, bool image_can_recover = false) {
        if(frame<=last_submitted_)return nullptr;
        if(size_>=limit || size_==Capacity) {
            if(image_can_recover) {
                admit_image(frame);
                last_submitted_=frame;
            }
            return nullptr;
        }
        for(std::size_t i=0;i<Capacity;++i) {
            auto &slot=slots_[i];
            if(slot.source)continue;
            auto &source=slot.source.emplace(frame);
            order_[size_++]=i;
            last_submitted_=frame;
            slot.frame.store(frame,std::memory_order_release);
            return &source;
        }
        return nullptr;
    }
    bool acknowledge(std::uint64_t frame,std::uint32_t timeline,Receipt receipt) {
        std::unique_ptr<Event> displaced;
        std::lock_guard lock(graphics_);
        const auto generation=generation_.load(std::memory_order_acquire);
        collect_admissions(generation);
        if(frame<=last_shown_)return false;
        std::size_t index=0;
        while(index<Capacity && slots_[index].frame.load(std::memory_order_acquire)!=frame)++index;
        auto run=eligible_.end();
        if(index<Capacity) {
            if(accepted_[index]==frame)return false;
        } else {
            run=eligible_.upper_bound(frame);
            if(run==eligible_.begin() || std::prev(run)->second<frame)return false;
            --run;
        }
        if(timeline!=timeline_.load(std::memory_order_acquire) ||
           generation!=generation_.load(std::memory_order_acquire))return false;
        if(index==Capacity && !receipt.shown) {
            drop(run,frame);
            return true;
        }
        auto event=std::unique_ptr<Event>(new Event{frame,generation,std::move(receipt)});
        const bool shown=event->receipt.shown;
        if(shown) {
            last_shown_=frame;
            while(!eligible_.empty() && eligible_.begin()->second<=frame)eligible_.erase(eligible_.begin());
        }
        if(index!=Capacity) {
            accepted_[index]=frame;
            post_tracked(event.release());
            if(shown)displaced.reset(image_.exchange(nullptr,std::memory_order_acq_rel));
        } else displaced.reset(image_.exchange(event.release(),std::memory_order_acq_rel));
        return true;
    }
    bool has_acknowledged() const noexcept {
        return tracked_.load(std::memory_order_acquire) || image_.load(std::memory_order_acquire);
    }

    template<class Consumer>
    void drain(Consumer &&consume) {
        const auto generation=generation_.load(std::memory_order_relaxed);
        // Graphics publishes in acknowledgement order. Taking the image first
        // ensures that every earlier tracked receipt is in this or a prior
        // drain. A later tracked show can supersede this particular image.
        std::unique_ptr<Event> image(image_.exchange(nullptr,std::memory_order_acquire));
        if(image && image->generation!=generation)image.reset();
        std::uint64_t shown=image ? image->frame : 0;
        auto *events=tracked_.exchange(nullptr,std::memory_order_acquire);
        while(events) {
            std::unique_ptr<Event> event(events);
            events=event->next;
            if(event->generation!=generation)continue;
            if(event->receipt.shown)shown=std::max(shown,event->frame);
            for(std::size_t i=0;i<size_;++i) {
                auto &slot=slots_[order_[i]];
                if(slot.frame.load(std::memory_order_relaxed)==event->frame) {
                    slot.result.emplace(std::move(event->receipt));
                    break;
                }
            }
        }
        // A tracked show may arrive between the two exchanges above. Its
        // superseded untracked image can then appear in the following drain.
        ee_shown_=std::max(ee_shown_,shown);
        std::array<Completion,Capacity+1> out{};
        std::size_t count=0,pending=0;
        for(std::size_t i=0;i<size_;++i) {
            auto &slot=slots_[order_[i]];
            const auto frame=slot.frame.load(std::memory_order_relaxed);
            if(!slot.result && frame>ee_shown_) {
                order_[pending++]=order_[i];
                continue;
            }
            slot.frame.store(0,std::memory_order_release);
            if(slot.result) {
                out[count++]={std::unique_ptr<Source,ReleaseSource>{&*slot.source,ReleaseSource{&slot.source}},
                              std::move(*slot.result),frame};
                slot.result.reset();
            } else slot.source.reset();
        }
        size_=pending;
        if(image && image->frame==ee_shown_)out[count++]={nullptr,std::move(image->receipt),image->frame};
        std::forward<Consumer>(consume)(std::span<Completion>{out.data(),count});
    }
    void clear_pending() { discard(std::nullopt); }
    void reset_timeline(std::uint32_t timeline) { discard(timeline); }
private:
    std::uint64_t ee_shown_{};
    void discard(std::optional<std::uint32_t> timeline) {
        for(std::size_t i=0;i<size_;++i)slots_[order_[i]].frame.store(0,std::memory_order_release);
        generation_.fetch_add(1,std::memory_order_release);
        if(timeline) {
            timeline_.store(*timeline,std::memory_order_release);
            last_submitted_=0;
        }
        ee_shown_=0;
        discard_events(tracked_.exchange(nullptr,std::memory_order_acquire));
        delete image_.exchange(nullptr,std::memory_order_acquire);
        for(std::size_t i=0;i<size_;++i)slots_[order_[i]].source.reset();
        size_=0;
    }
};
} // namespace ps2::at1_input
