#pragma once

#include <atomic>
#include <memory>

namespace ps2 {

// A single producer publishes only before close. Reverse each detached batch
// on the consumer so the publishing thread never waits for storage.
template<class Job>
class OrderedJobInbox {
    static_assert(std::atomic<Job *>::is_always_lock_free);
    std::atomic<Job *> inbox_{};
    std::atomic<unsigned> wake_{};
    std::atomic<bool> closing_{};

    void signal() noexcept {
        wake_.fetch_add(1,std::memory_order_release);
        wake_.notify_one();
    }

public:
    void post(std::unique_ptr<Job> job) noexcept {
        auto *node=job.release();
        auto *previous=inbox_.load(std::memory_order_relaxed);
        do {node->next=previous;}
        while(!inbox_.compare_exchange_weak(previous,node,std::memory_order_release,std::memory_order_relaxed));
        signal();
    }

    bool closing() const noexcept {return closing_.load(std::memory_order_acquire);}

    void close() noexcept {
        closing_.store(true,std::memory_order_release);
        signal();
    }

    void consume(auto process) noexcept {
        for(;;) {
            const auto ticket=wake_.load(std::memory_order_acquire);
            auto *batch=inbox_.exchange(nullptr,std::memory_order_acquire);
            if(!batch) {
                if(!closing()) {
                    wake_.wait(ticket,std::memory_order_acquire);
                    continue;
                }
                // The producer may have posted its last job between the
                // exchange and close. Acquire close before testing again.
                batch=inbox_.exchange(nullptr,std::memory_order_acquire);
                if(!batch)return;
            }
            Job *ordered=nullptr;
            while(batch) {
                auto *next=batch->next;
                batch->next=ordered;
                ordered=batch;
                batch=next;
            }
            while(ordered) {
                std::unique_ptr<Job> job(ordered);
                ordered=job->next;
                process(*job);
            }
        }
    }
};

} // namespace ps2
