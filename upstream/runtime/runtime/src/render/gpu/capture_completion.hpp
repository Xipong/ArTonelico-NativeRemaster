#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace ps2::renderer::gpu {

// Only the submission/render owner visits this registry. CPU observers set a
// request bit on their receipt; a readiness check never enters the driver.
// Weak entries cannot extend the lifetime of an unused captured surface.
template<class Receipt> class CaptureCompletionQueue {
    struct Entry {
        std::uint64_t fence;
        std::weak_ptr<Receipt> value;
    };
    std::vector<Entry> pending_;
public:
    void track(std::uint64_t fence,const std::shared_ptr<Receipt> &receipt) {
        pending_.push_back({fence,receipt});
    }
    void clear() noexcept {pending_.clear();}
    std::size_t size() const noexcept {return pending_.size();}
    template<class Observe> void service(Observe observe) {
        std::uint64_t target{};
        std::erase_if(pending_,[&](const Entry &entry) {
            const auto receipt=entry.value.lock();
            if(!receipt || receipt->cpu_ready())return true;
            if(receipt->completion_requested())target=std::max(target,entry.fence);
            return false;
        });
        if(!target)return;
        const auto completed=observe(target);
        std::erase_if(pending_,[&](const Entry &entry) {
            const auto receipt=entry.value.lock();
            if(!receipt || receipt->cpu_ready())return true;
            return entry.fence<=completed && receipt->completion_requested() && receipt->publish_completed();
        });
    }
};

} // namespace ps2::renderer::gpu
