#pragma once

#include "../../engine/include/at1/hse_source.hpp"
#include "../../engine/include/at1/effect_author.hpp"
#include "ps2/cpu.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>

namespace ps2::at1_native_effect_assets {

struct ImageId {
    std::uint16_t value{}; // Same ID as the HSE actor's image slot, not a slot index.
    bool operator==(const ImageId &) const = default;
};
using ContentVersion = std::array<std::uint8_t, 32>; // SHA-256 of the unmodified TIM source.
struct Key {
    ImageId id;
    ContentVersion version;
    bool operator==(const Key &) const = default;
};
using Image = std::shared_ptr<const ::at1::hse_source::IndexedImage>;
struct Lease {
    Key key;
    Image image;
    std::uint64_t generation{}; // immutable indexed pixels + palette; zero is not a lease
};
struct RgbaLease {
    Key key;
    ::at1::effect_author::Image material; // owned pixels and immutable upload revision
};
inline constexpr std::uint16_t eff1_id = 231, eff2_id = 232;
inline constexpr std::size_t effect_tim2_bytes = 0x4440;
inline constexpr bool authored_tim2(ImageId id) noexcept {
    return id.value == eff1_id || id.value == eff2_id;
}

// One mounted game / EE author thread. Only immutable leases may cross to
// consumers on another thread. Their memory remains valid after release/reset.
// Keys describe source content, not the lifetime of a particular allocation.
class Session {
public:
    // Call at the typed resource's acquisition boundary, never in a draw loop.
    // A valid replacement gets a new key; an unsupported replacement retires
    // the old binding, so lookup cannot silently substitute yesterday's image.
    bool acquire(ImageId id, std::span<const std::uint8_t> source) noexcept;
    bool acquire_tim2(ImageId id, std::span<const std::uint8_t> source) noexcept;
    std::optional<Lease> lookup(ImageId id) const noexcept;
    Image lookup(const Key &key) const noexcept;
    std::optional<RgbaLease> lookup_rgba(ImageId id) const noexcept;
    // The decoded original is not proof of a resident descriptor, runtime
    // uploads, or latched palette contents. The draw author uses resident_tim2.
    std::optional<RgbaLease> resident_tim2(ImageId id) const noexcept;
    void begin_tim2(ImageId, std::uint32_t source, std::uint32_t sp, std::uint32_t ra) noexcept;
    void end_tim2(const Cpu &) noexcept;
    void release(ImageId id) noexcept;
    void reset() noexcept;
private:
    std::map<std::uint16_t, Lease> active_;
    struct Tim2Binding {
        RgbaLease lease;
        std::uint32_t source{}, caller_sp{}, caller_ra{}, backing{};
    };
    std::map<std::uint16_t, Tim2Binding> rgba_;
    std::uint64_t next_revision_ = 1; // never reuse after release/reset
};

Session &session() noexcept;
inline void reset() noexcept {session().reset();}
// Direct callback adapter for the HSE author Feed. context must be a Session*.
// Pure memory lookup: no seek, hash, TIM decode, or alpha/material policy.
Image author_image(void *context, std::uint16_t id) noexcept;

// Retail 2f0a3fe2 AOT-only seams. pre_tim runs at 0x10a3a8 *before* even the
// original TIM parser, not at a later TIM-to-GIF/GS transfer. Authored callers
// 0x10cb08 and 0x19ee00 still hold the source pointer and decoded length.
// foreign_tim is the generated-hook name for their TIM2 alternative at
// 0x10d520; qualified assets now bind rather than just invalidate. retire runs at the
// resource teardown 0x10d0b0, NOT when the parser frees its temporary TIM bytes.
// The original code, transfers and lifetime side effects are untouched.
void pre_tim(const Cpu &) noexcept;
void foreign_tim(const Cpu &) noexcept;
void finish_tim2(const Cpu &) noexcept;
void retire(const Cpu &) noexcept;

// The host must reset the Session after EE is quiesced at game reset, data
// close/reopen and before loading a state. No process-owned cache is restored
// from guest state; until an authored reload, missing images stay unavailable.
} // namespace ps2::at1_native_effect_assets
