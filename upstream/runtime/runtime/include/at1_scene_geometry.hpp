#pragma once

#include "at1_native_effect_assets.hpp"
#include "../../engine/include/at1/scene_transport.hpp"
#include "ps2/scratch_revision.hpp"
#include <algorithm>

namespace ps2::at1_scene_geometry {
namespace author = ::at1::effect_author;
namespace assets = at1_native_effect_assets;
namespace transport = ::at1::scene_transport;

enum class Writer { clipped_fan, direct_fan };
struct Source {
    Writer writer;
    assets::ImageId image;
    std::uint32_t display; // original live writer, not a render-target ID
    std::uint8_t material_selector, primitive_selector;
    std::array<std::uint8_t,4> rgba;
};
struct Target {
    transport::Stamp stamp{};
    std::uint64_t color{}, depth{}, writes{};
    explicit operator bool() const noexcept { return stamp && color && depth && writes; }
    bool operator==(const Target &) const = default;
};
struct Binding {
    assets::Lease lease;
    Target target;
    std::uint64_t revision{}; // scoped to the immutable material acquired by the owner
    author::ClipTransform aperture;
    std::uint32_t depth_max{};
    author::Material material;
    bool linear{};
};
struct Fan {
    std::uint32_t bank{}, offset{}, size{};
    std::array<std::uint8_t,16+48*10> bytes{};
    std::array<scratch_revision::LaneSnapshot, (16+48*10)/8> lanes{};
    // EE-only: verify the values actually being sent in the original DMA.
    bool matches_transfer(std::span<const std::uint8_t>) const noexcept;
};
struct Work {
    Source source;
    Target target;
    assets::Key version;
    author::Group group;
    Fan old;
    std::uint32_t depth_max{}; // domain used by the author's homogeneous Z projection
};

// The EE owner binds the original resource lease and effective material from
// the active draw. An offer does not grant permission to remove a raster kick.
// The renderer never reads EE memory; Work owns positions, UVs and image lease.
struct Hooks {
    void *owner{};
    std::optional<Binding> (*bind)(void *,const Source &) noexcept{};
    void (*offer)(void *,Work &&) noexcept{};
};
class Scope {
public:
    explicit Scope(const Hooks &) noexcept;
    ~Scope();
    Scope(const Scope &)=delete;
    Scope &operator=(const Scope &)=delete;
private:
    const Hooks *previous_;
    Hooks hooks_;
};
// Scoped lexically around the original generated call. A yield, depth-limit
// return or foreign nested invocation cannot leave an offer for a later call.
class ClippedInvocation {
public:
    explicit ClippedInvocation(const Cpu &) noexcept;
    ~ClippedInvocation();
    ClippedInvocation(const ClippedInvocation &)=delete;
    ClippedInvocation &operator=(const ClippedInvocation &)=delete;
    void complete(const Cpu &) noexcept;
};
void reserve_clipped_fan(const Cpu &) noexcept;
void before_direct(const Cpu &) noexcept;

// The bus fills this from the actual ordered handoff, after the original
// prefix, not by echoing the producer. write_revision is for the packet bytes;
// Target::writes additionally certifies publication to remaining readers.
struct Position {
    Target target{};
    std::uint64_t invocation{}, transfer{}, write_revision{};
    std::uint32_t bank{}, offset{}, extent{};
    explicit operator bool() const noexcept {
        return target && invocation && transfer && write_revision && bank && extent && !(offset&15u) && !(extent&15u);
    }
    bool operator==(const Position &) const = default;
};
// Prepare only the XYZ3 register-list alternative for one certified final
// GIF fan. The older packet and guest storage remain untouched. Call at the
// replacement boundary with the independently observed current Position; no
// change is authorized by the pre-GIF hook or by queue admission alone.
inline std::optional<std::uint64_t> no_kick_registers(std::span<const std::uint8_t> fan) noexcept {
    if (fan.size()<16) return {};
    const auto u64=[&](unsigned begin) {
        std::uint64_t result{};
        for (unsigned i=0;i<8;++i) result|=std::uint64_t(fan[begin+i])<<(8*i);
        return result;
    };
    const auto tag=u64(0), regs=u64(8), n=tag&0x7fff;
    // Packed final triangle fan: ST, RGBAQ, XYZ2, without implicit state.
    // PRIM still comes from the untouched prefix (retail 157BC0 / 157C88).
    if (n<3 || n>10 || fan.size()!=16+48*n ||
        tag!=((3ull<<60)|0x8000u|n) || (regs&0xfffu)!=0x512u) return {};
    return regs ^ (8ull<<8); // XYZ2 -> XYZ3; preserve unused register-list nibbles
}

template<class Native,class Legacy>
bool replace_at(const Work &work, Position expected, Position current,
                std::span<const std::uint8_t> fan, Native &&native, Legacy &&legacy) {
    // Bound to a complete final fan at a GIF tag boundary. Its TEX0/state
    // prefix must already have executed as before, in the authoritative order.
    if (expected && current==expected && current.target==work.target && current.extent==fan.size() &&
        current.bank==work.old.bank && current.offset==work.old.offset &&
        fan.size()==work.old.size && fan.size()<=work.old.bytes.size() &&
        std::ranges::equal(fan,std::span(work.old.bytes).first(work.old.size))) {
        if (const auto regs=no_kick_registers(fan)) {
            // This callback either atomically records the complete group on
            // the authoritative color+depth target, or does no recording.
            if (native(current.target,work.group)) {
                // Deliver the original payload with only the tag's register
                // list substituted. Retains ST, RGBAQ and vertex assembler.
                legacy(fan,regs);
                return true;
            }
        }
    }
    legacy(fan,std::optional<std::uint64_t>{});
    return false;
}
} // namespace ps2::at1_scene_geometry
