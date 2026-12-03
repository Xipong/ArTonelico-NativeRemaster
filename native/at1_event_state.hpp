#pragma once

#include "at1/event.hpp"
#include "ps2/fpu.hpp"
#include <array>
#include <cstdint>

namespace ps2::at1_event_vm {

// opcode 0xF0 historically carried one shared latch and halfword accumulator.
// Several readiness modes advance the cursor without clearing this latch.
struct WaitSlot {
    std::uint64_t clock{};
    std::uint64_t deadline{};
    std::uint16_t remaining{};
    bool active{};
    bool frame_pending{};

    bool begin(std::uint32_t argument) noexcept {
        if (active) return false;
        active = true;
        remaining = static_cast<std::uint16_t>(argument);
        return true;
    }

    void clear() noexcept {
        active = false;
        frame_pending = false;
    }

    bool frame() noexcept {
        if (!frame_pending) {
            const auto left = static_cast<std::int16_t>(std::uint16_t(remaining - 1));
            if (left <= 0) return true;
            deadline = clock + std::uint16_t(left);
            frame_pending = true;
            return false;
        }
        return ++clock == deadline;
    }

    // If skip or a nested script changes the consumer, the shared counter
    // still contains the value at the last authored attempt.
    void leave_frame() noexcept {
        if (!frame_pending) return;
        remaining = static_cast<std::uint16_t>(deadline - clock);
        frame_pending = false;
    }

    bool timed_out() noexcept {
        if (!remaining) return false;
        return static_cast<std::int16_t>(--remaining) <= 0;
    }
};

enum class OverlayLayer : std::uint8_t { foreground, world, background };

struct Overlay {
    std::uint32_t current{}, target{}, velocity{};
    std::array<std::uint32_t, 3> color{};
    bool colored{};
    bool queued{};

    void snap(std::uint32_t value) noexcept {
        current = target = fp::cvt_s_w(value);
        velocity = 0;
        colored = false;
    }

    bool animate(std::uint32_t& fcr, std::uint32_t value, std::int32_t duration) noexcept {
        target = fp::cvt_s_w(value);
        const auto difference = static_cast<std::int32_t>(fp::cvt_w_s(fp::ee::sub(fcr, target, current)));
        const auto rate = difference / (duration > 0 ? duration : 1);
        constexpr std::uint32_t one = 0x3f800000;
        velocity = rate ? fp::cvt_s_w(static_cast<std::uint32_t>(rate)) :
                         difference > 0 ? one : one | fp::kSign;
        queued = true;
        return rate != 0;
    }

    bool running() const noexcept { return fp::key(velocity) != fp::key(0); }

    int tick(std::uint32_t& fcr) noexcept {
        if (queued) {
            queued = false;
            return 6;
        }
        if (!running()) return 10;
        current = fp::ee::add(fcr, current, velocity);
        const auto value = fp::key(current), end = fp::key(target);
        const bool negative = fp::key(velocity) < fp::key(0);
        const bool reached = negative ? value < end : value > end;
        // The authored comparison is strict. Landing exactly on the target
        // still needs one game step before the wait can complete.
        if (!reached) return negative ? 23 : 25;
        current = target;
        velocity = 0;
        return negative ? 29 : 30;
    }
};

struct EventContext {
    WaitSlot wait;
    std::array<Overlay, 3> overlays{};
    std::array<std::uint32_t, ::at1::event::label_slots> labels{};
    std::uint32_t label_words{}, branch_selector{};
    std::uint8_t progressing{};
    int thread{};

    Overlay& overlay(OverlayLayer layer) noexcept { return overlays[unsigned(layer)]; }

    void refresh(OverlayLayer layer) noexcept {
        const auto bit = std::uint8_t(1u << unsigned(layer));
        if (overlay(layer).running()) progressing |= bit;
        else progressing &= std::uint8_t(~bit);
    }
};

} // namespace ps2::at1_event_vm
