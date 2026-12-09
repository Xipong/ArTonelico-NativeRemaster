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

    // One admission journal per owner/timeline. Consecutive overflow IDs
    // extend one run, including while graphics is stopped. A published
    // successor closes its predecessor. Only the graphics reader advances it.
    using Runs=std::map<std::uint64_t,std::uint64_t>;
    struct ImageAdmissions {
        struct Run {
            const std::uint64_t first;
            std::atomic<std::uint64_t> last;
            std::atomic<Run *> next{};
            explicit Run(std::uint64_t frame):first(frame),last(frame) {}
        };
        explicit ImageAdmissions(std::uint64_t epoch,std::uint64_t frame)
            :generation(epoch),write(new Run(frame)),read(write) {}
        const std::uint64_t generation;
        Run *write,*read;
        std::uint64_t through{};
        Runs eligible; // graphics only
        ~ImageAdmissions() {
            while(read) {
                auto *next=read->next.load(std::memory_order_relaxed);
                delete std::exchange(read,next);
            }
        }
        void admit(std::uint64_t frame) {
            if(frame-1==write->last.load(std::memory_order_relaxed)) {
                write->last.store(frame,std::memory_order_release);
            } else {
                auto *previous=write;
                write=new Run(frame);
                previous->next.store(write,std::memory_order_release);
            }
        }
        void collect(std::uint64_t frame,std::uint64_t shown) {
            // A receipt observes its own source. Future admissions can remain
            // in their original journal while graphics processes older frames.
            while(read->first<=frame) {
                auto *next=read->next.load(std::memory_order_acquire);
                const auto last=std::min(frame,read->last.load(std::memory_order_acquire));
                if(last>through && last>shown) {
                    const auto first=std::max({read->first,through+1,shown+1});
                    if(!eligible.empty() && eligible.rbegin()->second==first-1)
                        eligible.rbegin()->second=last;
                    else eligible.emplace_hint(eligible.end(),first,last);
                }
                through=std::max(through,last);
                if(last==frame || !next)return;
                delete std::exchange(read,next);
                through=0;
            }
        }
        void drop(Runs::iterator run,std::uint64_t frame) {
            const auto [first,last]=*run;
            if(first==last) {eligible.erase(run);return;}
            if(first==frame) {
                auto node=eligible.extract(run);
                node.key()=frame+1;
                eligible.insert(std::move(node));
            } else {
                if(frame!=last)eligible.emplace_hint(std::next(run),frame+1,last);
                run->second=frame-1;
            }
        }
    };
    // EE removes the publication before inspecting this single graphics
    // reader's hazard pointer. A stopped reader can protect just its current
    // journal. All other cancelled generations, including their sparse maps,
    // are reclaimed by the EE without waiting for another acknowledgement.
    std::unique_ptr<ImageAdmissions> admissions_,retired_;
    std::atomic<ImageAdmissions *> published_{},reading_{};
    struct ReadAdmissions {
        std::atomic<ImageAdmissions *> &hazard;
        ImageAdmissions *value;
        explicit ReadAdmissions(PresentationExchange &owner):hazard(owner.reading_),value(owner.published_.load()) {
            if(!value)return;
            hazard.store(value);
            if(value!=owner.published_.load()) {
                hazard.store(nullptr);
                value=nullptr;
            }
        }
        ~ReadAdmissions() {if(value)hazard.store(nullptr);}
    };
    void discard_admissions() {
        published_.store(nullptr);
        const auto *reading=reading_.load();
        if(retired_.get()!=reading)retired_.reset();
        if(admissions_ && admissions_.get()==reading)retired_=std::move(admissions_);
        else admissions_.reset();
    }
    std::array<Slot, Capacity> slots_{};
    std::array<std::size_t, Capacity> order_{};
    std::size_t size_{};
    std::uint64_t last_submitted_{};
    std::atomic<std::uint64_t> generation_{};
    std::atomic<std::uint32_t> timeline_{};

    std::mutex graphics_;
    std::uint64_t observed_generation_{},last_shown_{};
    std::array<std::uint64_t,Capacity> accepted_{};
    // Tracked responses survive later shows. Of image-owned responses, only
    // the latest shown image can supply an action map to the next EE drain.
    std::atomic<Event *> tracked_{},image_{};

    void admit_image(std::uint64_t frame) {
        if(admissions_)admissions_->admit(frame);
        else {
            admissions_=std::make_unique<ImageAdmissions>(generation_.load(std::memory_order_relaxed),frame);
            published_.store(admissions_.get());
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
    }
    Source *submit(std::uint64_t frame, std::size_t limit = Capacity, bool image_can_recover = false) {
        if(retired_ && retired_.get()!=reading_.load())retired_.reset();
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
        if(observed_generation_!=generation) {
            observed_generation_=generation;
            last_shown_=0;
            accepted_.fill(0);
        }
        if(frame<=last_shown_)return false;
        std::size_t index=0;
        while(index<Capacity && slots_[index].frame.load(std::memory_order_acquire)!=frame)++index;
        const ReadAdmissions pin(*this);
        auto *images=pin.value;
        if(images && images->generation!=generation)images=nullptr;
        typename Runs::iterator run;
        if(index<Capacity) {
            if(accepted_[index]==frame)return false;
        } else {
            if(!images)return false;
            images->collect(frame,last_shown_);
            run=images->eligible.upper_bound(frame);
            if(run==images->eligible.begin() || std::prev(run)->second<frame)return false;
            --run;
        }
        if(timeline!=timeline_.load(std::memory_order_acquire) ||
           generation!=generation_.load(std::memory_order_acquire))return false;
        if(index==Capacity && !receipt.shown) {
            images->drop(run,frame);
            return true;
        }
        auto event=std::unique_ptr<Event>(new Event{frame,generation,std::move(receipt)});
        const bool shown=event->receipt.shown;
        if(shown) {
            last_shown_=frame;
            if(images) {
                if(index!=Capacity)images->collect(frame,frame);
                while(!images->eligible.empty() && images->eligible.begin()->second<=frame)
                    images->eligible.erase(images->eligible.begin());
            }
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
        discard_admissions();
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
