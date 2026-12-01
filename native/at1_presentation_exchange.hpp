#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace ps2::at1_input {
// Cross-thread transport only. Record owns source/owner identity; the EE consumer
// retains all admission, freshness, sorting and semantic-handler policy.
// Record has frame (zero means free), acknowledged and success members.
// Caller contract: submit/drain/clear and owner cleanup are serialized on the
// EE thread. Other threads may only acknowledge; they cannot inspect owner state.
template<class Record, std::size_t Capacity>
class PresentationExchange {
    static_assert(Capacity>0);
public:
    // EE: retain the original first-free-slot policy. A full queue is reported
    // to the caller, which decides how to revoke its source-owned surfaces.
    bool submit(const Record &record,std::size_t limit=Capacity) {
        std::lock_guard lock(mutex_);
        if (limit<Capacity && std::size_t(std::ranges::count_if(submitted_,[](const auto &slot){return slot.frame!=0;}))>=limit)
            return false;
        for(auto &slot:submitted_) if(!slot.frame){slot=record;return true;}
        return false;
    }
    // Render thread: never reads guest RAM, resolves owners or runs callbacks.
    // A pointer record can additionally lose source viewport compatibility
    // without turning a successfully presented native UI/keyboard frame into
    // a failed picture. Render completion can revoke, never grant, this proof.
    bool acknowledge(std::uint64_t frame,bool success,bool source_viewport_matches=true,
                     std::uint32_t timeline=0) {
        return acknowledge_with(frame,success,source_viewport_matches,timeline,[](Record &){});
    }
    template<class Update>
    bool acknowledge_with(std::uint64_t frame,bool success,bool source_viewport_matches,
                          std::uint32_t timeline,Update update) {
        std::lock_guard lock(mutex_);
        if(timeline!=timeline_ || frame<=last_ack_)return false;
        for(auto &slot:submitted_) if(slot.frame==frame){
            if constexpr(requires { slot.viewport_matches; })
                slot.viewport_matches=slot.viewport_matches && source_viewport_matches;
            update(slot);
            slot.acknowledged=true;slot.success=success;last_ack_=frame;
            has_acknowledged_.store(true,std::memory_order_release);
            return true;
        }
        return false;
    }
    // EE: test before constructing a potentially large drain buffer.
    bool has_acknowledged() const noexcept {
        return has_acknowledged_.load(std::memory_order_acquire);
    }
    // EE: physical slot order is preserved. Sorting remains the caller's policy.
    std::array<Record,Capacity> drain_acknowledged() {
        std::array<Record,Capacity> ready{};
        std::lock_guard lock(mutex_);
        std::size_t n=0;
        for(auto &slot:submitted_) if(slot.acknowledged){ready[n++]=slot;slot={};}
        has_acknowledged_.store(false,std::memory_order_relaxed);
        return ready;
    }
    // Revocation retires submitted images, NOT the monotonic ACK watermark.
    void clear_pending() {
        std::lock_guard lock(mutex_);
        submitted_={};
        has_acknowledged_.store(false,std::memory_order_relaxed);
    }
    // A machine restore may reuse the same guest frame number. Changing
    // the host timeline atomically fences already queued render callbacks.
    void reset_timeline(std::uint32_t timeline) {
        std::lock_guard lock(mutex_);
        submitted_={};
        has_acknowledged_.store(false,std::memory_order_relaxed);
        last_ack_=0;
        timeline_=timeline;
    }
private:
    std::uint32_t timeline_{};
    std::mutex mutex_;
    std::atomic<bool> has_acknowledged_{false};
    std::array<Record,Capacity> submitted_{};
    std::uint64_t last_ack_{};
};
} // namespace ps2::at1_input
