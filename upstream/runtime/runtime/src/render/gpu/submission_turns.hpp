#pragma once

#include <array>
#include <cstddef>

namespace ps2::renderer::gpu {

// The two recorders share one ordered GPU queue. Remember both requests
// across saturation, including a peer denied the last credit while the
// first waiter still owns it. A caller withdraws when its work stops.
class SubmissionTurns {
public:
    enum class Work { source, visual };

    bool admit(Work work, unsigned free) {
        const auto index = static_cast<std::size_t>(work);
        if (!free || (free == 1 && waiting_[1-index] && first_ != work)) {
            if (!waiting_[1-index]) first_ = work;
            waiting_[index] = true;
            return false;
        }
        cancel(work);
        return true;
    }

    void cancel(Work work) {
        const auto index = static_cast<std::size_t>(work);
        waiting_[index] = false;
        if (waiting_[1-index]) first_ = work == Work::source ? Work::visual : Work::source;
    }

private:
    std::array<bool,2> waiting_{};
    Work first_ = Work::source;
};

} // namespace ps2::renderer::gpu
