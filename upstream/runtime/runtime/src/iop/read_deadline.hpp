#pragma once

#include "kernel.hpp"
#include "ps2/state.hpp"

namespace ps2::iop::kernel {

// A staged installed read is observable at the guest drive deadline, even
// when the host finishes early or a checkpoint recreates the backing read.
class DiscReadDeadline {
public:
    static DiscReadDeadline after(std::uint64_t cycles) {
        const auto clock = now();
        if (cycles > UINT64_MAX - clock) throw std::runtime_error("disc read clock overflow");
        DiscReadDeadline result;
        result.at_ = clock + cycles;
        return result;
    }

    bool due() const { return now() >= at_; }

    void state(ps2::state::Stream &stream, std::uint64_t duration, std::uint32_t first_version) {
        // Legacy pending reads have no timing information and become
        // eligible at the next original service boundary.
        std::uint64_t remaining = 0;
        if (stream.format_version >= first_version) {
            if (stream.saving()) {
                const auto clock = now();
                if (at_ > clock) remaining = at_ - clock;
            }
            stream.pod(remaining);
        }
        if (stream.loading()) {
            if (remaining > duration) throw std::runtime_error("invalid pending disc read deadline");
            *this = after(remaining);
        }
    }

private:
    std::uint64_t at_{};
};

}
