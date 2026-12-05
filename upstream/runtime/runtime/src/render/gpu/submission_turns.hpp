#pragma once

#include <optional>

namespace ps2::renderer::gpu {

// Both recorders use one ordered queue. If its last free slot is repeatedly
// taken by the same caller, a ready peer could otherwise starve indefinitely.
class SubmissionTurns {
public:
    enum class Work { source, visual };

    bool admit(Work work, unsigned free) {
        if (!free) {
            if (!waiting_) waiting_=work;
            return false;
        }
        if (free==1 && waiting_ && *waiting_!=work) return false;
        cancel(work);
        return true;
    }

    void cancel(Work work) {
        if (waiting_==work) waiting_.reset();
    }
private:
    std::optional<Work> waiting_;
};

} // namespace ps2::renderer::gpu
