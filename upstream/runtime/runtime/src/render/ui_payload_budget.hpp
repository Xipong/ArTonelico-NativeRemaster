#pragma once

#include <atomic>
#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ps2::renderer::queue {

// The limit accounts for retained payload bytes, not a number of canvases.
// One producer reserves a complete publication at once; consumers can only
// release it. Reused allocations in that publication cannot become free
// while the producer holds their leases, so exclude them from exclusive
// oversized admission. Otherwise a single large composite can wait on itself.
class UiPayloadBudget {
    static constexpr std::uint64_t waiter=std::uint64_t{1}<<63;
    const std::uint64_t limit_;
    std::atomic<std::uint64_t> used_{};

    void release(std::uint64_t bytes) noexcept {
        if(bytes && (used_.fetch_sub(bytes,std::memory_order_release)&waiter))
            used_.notify_one();
    }
public:
    explicit UiPayloadBudget(std::uint64_t limit) : limit_(limit) {
        if(!limit || limit>=waiter)throw std::invalid_argument("invalid UI payload budget");
    }
    UiPayloadBudget(const UiPayloadBudget &)=delete;
    UiPayloadBudget &operator=(const UiPayloadBudget &)=delete;
    std::uint64_t used() const noexcept {
        return used_.load(std::memory_order_acquire)&~waiter;
    }

    class Credit {
        UiPayloadBudget *budget_{};
        std::uint64_t bytes_{};
        void release() noexcept {
            if(budget_)budget_->release(bytes_);
            budget_=nullptr;bytes_=0;
        }
    public:
        Credit()=default;
        Credit(Credit &&other) noexcept
            :budget_(std::exchange(other.budget_,nullptr)),bytes_(std::exchange(other.bytes_,0)) {}
        Credit &operator=(Credit &&other) noexcept {
            if(this!=&other) {
                release();
                budget_=std::exchange(other.budget_,nullptr);
                bytes_=std::exchange(other.bytes_,0);
            }
            return *this;
        }
        Credit(const Credit &)=delete;
        Credit &operator=(const Credit &)=delete;
        ~Credit(){release();}
        std::uint64_t bytes() const noexcept {return bytes_;}
        // Split an already reserved batch. No allocation or wait here.
        void adopt(UiPayloadBudget &budget,std::uint64_t bytes) noexcept {
            assert(!budget_);
            if(bytes) {budget_=&budget;bytes_=bytes;}
        }
    };

    template<class Pressure>
    void reserve(std::uint64_t fresh,std::uint64_t reused,Pressure &&pressure) {
        if(!fresh)return;
        if(fresh>=waiter || reused>=waiter-fresh)
            throw std::overflow_error("UI payload size overflow");
        const auto available=[&](std::uint64_t state) {
            const auto used=state&~waiter;
            assert(used>=reused);
            return used==reused || (used<=limit_ && fresh<=limit_-used);
        };
        auto seen=used_.load(std::memory_order_acquire);
        if(!available(seen)) {
            // Publish every older marker before waiting on unrelated owners.
            // Keep the diagnostic scope across the entire real pressure wait.
            pressure([&] {
                seen=used_.fetch_or(waiter,std::memory_order_acq_rel)|waiter;
                while(!available(seen)) {
                    used_.wait(seen,std::memory_order_acquire);
                    seen=used_.load(std::memory_order_acquire);
                }
                used_.fetch_and(~waiter,std::memory_order_relaxed);
            });
        }
        // Only this producer increases the counter. Consumers can only make
        // additional room between the availability check and the reservation.
        used_.fetch_add(fresh,std::memory_order_relaxed);
    }
};

} // namespace ps2::renderer::queue
