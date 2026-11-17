#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>

namespace ps2sound {
// Lifecycle is window-owner only; id() is also read by emulation pacing.
// Ops::open returns a PAUSED output; close must wait for its
// callback to finish. Never invoke this lifecycle from the audio callback.
class OutputDeviceRecovery {
public:
    std::uint32_t id() const { return id_.load(std::memory_order_acquire); }
    template<class Ops> bool start(std::uint64_t now,Ops& ops) {
        stop(ops);enabled_=true;retry_at_=now;last_attempt_=0;return poll(now,ops);
    }
    template<class Ops> bool poll(std::uint64_t now,Ops& ops) {
        if(!enabled_||id_||now<retry_at_)return false;
        last_attempt_=now;retry_at_=later(now,2000);
        const auto opened=ops.open();if(!opened)return false;
        id_=opened;
        // Discard sound accumulated while output was absent before its first
        // callback. The producer and original game transport never restart.
        ops.flush();ops.resume(id_);return true;
    }
    template<class Ops> void removed(std::uint32_t which,bool capture,std::uint64_t now,Ops& ops) {
        if(capture||!id_||which!=id_)return;
        const auto old=id();id_=0;ops.close(old);ops.flush();
        retry_at_=later(now,250); // drain removal events before reusing SDL IDs
    }
    void added(bool capture,std::uint64_t now) {
        if(capture||!enabled_||id_)return;
        retry_at_=std::min(retry_at_,std::max(now,later(last_attempt_,250)));
    }
    template<class Ops> void stop(Ops& ops) {
        enabled_=false;const auto old=id();id_=0;if(old)ops.close(old);
    }
private:
    static std::uint64_t later(std::uint64_t now,std::uint64_t ms) {
        return now>std::numeric_limits<std::uint64_t>::max()-ms?std::numeric_limits<std::uint64_t>::max():now+ms;
    }
    std::atomic<std::uint32_t> id_{};
    std::uint64_t retry_at_{},last_attempt_{};
    bool enabled_{};
};
}
