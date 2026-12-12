#pragma once

#include "../../engine/include/at1/hse_source.hpp"
#include "ps2/cpu.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>

namespace ps2::at1_native_effect_assets {

struct ImageId {
    std::uint16_t value{}; // Same ID as the HSE actor's image slot, not a slot index.
    bool operator==(const ImageId &) const = default;
};
using ::at1::hse_source::Atlas;
// One mounted game / EE author thread. Only immutable leases may cross to
// consumers on another thread. Their memory remains valid after release/reset.
class Session {
public:
    // Call at the typed resource's acquisition boundary, never in a draw loop.
    // New image content advances the generation; an unsupported replacement retires
    // the old binding, so lookup cannot silently substitute yesterday's image.
    bool acquire(ImageId id, std::span<const std::uint8_t> source) noexcept;
    std::optional<Atlas> lookup(ImageId id) const noexcept;
    void release(ImageId id) noexcept;
    void reset() noexcept;
private:
    std::map<std::uint16_t, Atlas> active_;
    std::uint64_t next_revision_ = 1; // never reuse after release/reset
};

Session &session() noexcept;
inline void reset() noexcept {session().reset();}
// Retail 2f0a3fe2 AOT-only seams. pre_tim runs at 0x10a3a8 *before* even the
// original TIM parser, not at a later TIM-to-GIF/GS transfer. Authored callers
// 0x10cb08 and 0x19ee00 still hold the source pointer and decoded length.
// foreign_tim invalidates an indexed HSE binding at the TIM2 alternative
// (0x10d520); native texture ownership supplies those images. retire runs at the
// resource teardown 0x10d0b0, NOT when the parser frees its temporary TIM bytes.
// The original code, transfers and lifetime side effects are untouched.
void pre_tim(const Cpu &) noexcept;
void foreign_tim(const Cpu &) noexcept;
void retire(const Cpu &) noexcept;

// The host must reset the Session after EE is quiesced at game reset, data
// close/reopen and before loading a state. No process-owned cache is restored
// from guest state; until an authored reload, missing images stay unavailable.
} // namespace ps2::at1_native_effect_assets
