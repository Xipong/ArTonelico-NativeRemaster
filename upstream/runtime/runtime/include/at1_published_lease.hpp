#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace ps2 {

// Publishes one immutable value. The atomic pointer always names a fully
// initialized slot. A stopped reader pins only its slot, and a stopped writer
// owns only its unpublished replacement or the slot it is retiring.
template<class T> class PublishedLease {
    using Lease=std::shared_ptr<const T>;
    struct Slot {
        static constexpr std::uint32_t retired=1u<<31, free=~0u;
        std::atomic<std::uint32_t> pins{free};
        // A retained observer can recognize its exact publication without
        // taking another read pin. Slot addresses are recycled; this version
        // changes under exclusive reservation before any new publication.
        std::atomic<std::uint64_t> revision{};
        Lease value;

        bool reserve() noexcept {
            auto expected=free;
            if(!pins.compare_exchange_strong(expected,retired,std::memory_order_acquire))return false;
            const auto prior=revision.load(std::memory_order_relaxed);
            revision.store(prior==UINT64_MAX ? prior : prior+1,std::memory_order_release);
            return true;
        }
        bool pin() noexcept {
            auto n=pins.load(std::memory_order_relaxed);
            while(n<retired-1) {
                if(pins.compare_exchange_weak(n,n+1,std::memory_order_acquire))return true;
            }
            return false;
        }
        void recycle() noexcept {
            // Exactly one owner reaches retired with no readers. Destruction
            // finishes before this slot can be reserved for another value.
            value.reset();
            pins.store(free,std::memory_order_release);
        }
        void unpin() noexcept {
            if(pins.fetch_sub(1,std::memory_order_acq_rel)==retired+1)recycle();
        }
        void retire() noexcept {
            if(pins.fetch_or(retired,std::memory_order_acq_rel)==0)recycle();
        }
    };
    struct Extra : Slot {Extra *next{};};
    static_assert(std::atomic<Slot *>::is_always_lock_free && std::atomic<std::uint32_t>::is_always_lock_free);
    std::atomic<Slot *> current_{};
    Slot first_;
    std::atomic<Extra *> extra_{};

    Slot *reserve() {
        if(first_.reserve())return &first_;
        auto *head=extra_.load(std::memory_order_acquire);
        for(auto *slot=head;slot;slot=slot->next)if(slot->reserve())return slot;
        // Addresses remain stable until channel destruction. At steady state
        // two slots suffice; grow only when other operations still own them.
        auto *slot=new Extra;
        slot->pins.store(Slot::retired,std::memory_order_relaxed);
        do {slot->next=head;} while(!extra_.compare_exchange_weak(head,slot,std::memory_order_acq_rel));
        return slot;
    }
    void replace(Slot *next) noexcept {
        if(auto *old=current_.exchange(next,std::memory_order_acq_rel))old->retire();
    }
public:
    // Observer operations have one caller at a time. Its immutable value may
    // outlive the channel, but reset it before observing a new channel built
    // at a previous channel's address: slot versions belong to one lifetime.
    class Observer {
        const PublishedLease *channel_{};
        Slot *slot_{};
        std::uint64_t revision_{};
        Lease value_;
        friend class PublishedLease;
    public:
        Observer()=default;
        Observer(const Observer &)=default;
        Observer &operator=(const Observer &)=default;
        Observer(Observer &&other) noexcept
            :channel_(std::exchange(other.channel_,nullptr)),slot_(std::exchange(other.slot_,nullptr)),
             revision_(std::exchange(other.revision_,0)),value_(std::move(other.value_)) {}
        Observer &operator=(Observer &&other) noexcept {
            if(this!=&other) {
                channel_=std::exchange(other.channel_,nullptr);
                slot_=std::exchange(other.slot_,nullptr);
                revision_=std::exchange(other.revision_,0);
                value_=std::move(other.value_);
            }
            return *this;
        }
        const Lease &value() const noexcept {return value_;}
        void reset() noexcept {channel_=nullptr;slot_=nullptr;revision_=0;value_.reset();}
    };
    PublishedLease()=default;
    PublishedLease(const PublishedLease &)=delete;
    PublishedLease &operator=(const PublishedLease &)=delete;
    ~PublishedLease() {
        for(auto *slot=extra_.load(std::memory_order_relaxed);slot;) {
            auto *next=slot->next;delete slot;slot=next;
        }
    }
    void publish(std::nullptr_t) noexcept {replace(nullptr);}
    void publish(Lease value) {publish(std::move(value),[]() noexcept {});}
    template<class Prepared> void publish(Lease value,Prepared prepared) {
        static_assert(noexcept(prepared()));
        Slot *next=nullptr;
        if(value || value.use_count()) {
            next=reserve();
            next->value=std::move(value);
            prepared();
            next->pins.store(0,std::memory_order_release);
        }
        replace(next);
    }
    Lease lease() const noexcept {return lease([]() noexcept {});}

    // The observer owns its immutable snapshot, not a read pin. Writers can
    // retire/reuse any slot even while this value is held. Matching a current
    // slot and its nonsaturated revision is a legal snapshot observation;
    // otherwise acquire the value through the same pinned boundary as lease.
    bool refresh(Observer &observer) const noexcept {
        for(;;) {
            auto *slot=current_.load(std::memory_order_acquire);
            if(!slot) {
                const bool changed=observer.channel_!=this || observer.slot_;
                observer.reset();observer.channel_=this;
                return changed;
            }
            const auto revision=slot->revision.load(std::memory_order_acquire);
            if(observer.channel_==this && observer.slot_==slot &&
               observer.revision_==revision && revision!=UINT64_MAX)return false;
            if(!slot->pin())continue;
            if(slot==current_.load(std::memory_order_acquire)) {
                auto value=slot->value;
                const auto admitted_revision=slot->revision.load(std::memory_order_relaxed);
                slot->unpin();
                observer.channel_=this;observer.slot_=slot;
                observer.revision_=admitted_revision;
                // Retiring the previous snapshot can run owner code. It may
                // not keep a read pin on the new publication while it does.
                observer.value_.swap(value);
                return true;
            }
            slot->unpin();
        }
    }
    template<class Pinned> Lease lease(Pinned pinned) const noexcept {
        static_assert(noexcept(pinned()));
        while(auto *slot=current_.load(std::memory_order_acquire)) {
            if(!slot->pin())continue;
            // A writer may have retired and reused this address before the
            // pin. Never expose a replacement before its publication.
            if(slot==current_.load(std::memory_order_acquire)) {
                pinned();
                auto value=slot->value;
                slot->unpin();
                return value;
            }
            slot->unpin();
        }
        return {};
    }
};

} // namespace ps2
