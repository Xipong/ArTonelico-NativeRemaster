#include "at1_native_effect_assets.hpp"
#include "at1_sha256.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <vector>

namespace ps2::at1_native_effect_assets {
namespace {
constexpr std::size_t tim_size = 66080;
constexpr std::uint32_t descriptors = 0xadeae0, stride = 0x140, count = 0x1055;
std::optional<ImageId> descriptor_id(std::uint64_t descriptor) noexcept {
    if (descriptor < descriptors || (descriptor - descriptors) % stride) return {};
    const auto id = (descriptor - descriptors) / stride;
    if (id >= count) return {};
    return ImageId{static_cast<std::uint16_t>(id)};
}

// The engine's TIM8 reader expects the zero-origin, 256x1 palette layout.
// TIM placement is not image content used by the HSE sampler; normalize the
// placement and any equally-sized single palette rectangle only for decoding.
std::optional<::at1::hse_source::IndexedImage> decode(std::span<const std::uint8_t> bytes) {
    const auto u16 = [&](std::size_t offset) {
        return unsigned(bytes[offset]) | (unsigned(bytes[offset+1]) << 8);
    };
    const auto cw = u16(16), ch = u16(18);
    if (!cw || cw > 256 || !ch || ch > 256 || cw * ch != 256) return {};
    if (cw == 256 && !(u16(12) | u16(14) | u16(536) | u16(538)))
        return ::at1::hse_source::tim8(bytes);
    std::vector<std::uint8_t> canonical(bytes.begin(), bytes.end());
    std::fill_n(canonical.begin()+12, 8, 0);
    canonical[17] = canonical[18] = 1;
    std::fill_n(canonical.begin()+536, 4, 0);
    return ::at1::hse_source::tim8(canonical);
}

bool ram(std::uint32_t address, std::size_t n) noexcept {
    return address && address < kRamSize && n <= kRamSize - address;
}
std::uint32_t ram32(std::uint32_t address) noexcept {
    const auto *p = ram_access_range(address,4);
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
bool overlap(std::uint32_t a, std::size_t n, std::uint32_t b, std::size_t m) noexcept {
    return a < b + m && b < a + n;
}

// Retail source ownership, independent of texture page/CLUT/VRAM addresses.
// Both callers retain their decompressed pointer and the same descriptor as
// saved registers; the old loader writes the decoded byte count to caller sp.
std::optional<ImageId> source_id(const Cpu &c, bool tim2) noexcept {
    for (auto r : {4u, 5u, 6u, 29u, 31u})
        if (c.r[r].d[0] != c.r[r].w[0]) return {};
    const auto ra = c.r[31].w[0];
    const bool from_named = ra == (tim2 ? 0x10cafc : 0x10cb10);
    const bool from_pack = ra == (tim2 ? 0x19edf4 : 0x19ee08);
    if ((!from_named && !from_pack) || c.r[6].w[0] != 3u ||
        c.r[4].d[0] != c.r[from_named ? 18 : 17].d[0] ||
        c.r[5].d[0] != c.r[from_named ? 17 : 16].d[0]) return {};
    const auto descriptor = c.r[5].w[0];
    const auto id = descriptor_id(descriptor);
    if (!id) return {};
    // +0x50 is a reference count (0x10c6a4 decrements it), not a
    // readiness bit. The pack branch sets it before the parser; the
    // named ensure at 0x10cb58 can reach us with zero refs because it
    // only checks +0x52, set by the parser *after* this hook.
    if (from_pack && !ld16(descriptor+0x50)) return {};
    return id;
}
} // namespace

bool Session::acquire(ImageId id, std::span<const std::uint8_t> source) noexcept {
    try {
        if (source.size() == tim_size) {
            const Key key{id, ::at1::identity::sha256(source)};
            if (lookup(key)) return true; // Same revision, preserve its storage.
            if (auto decoded = next_revision_ ? decode(source) : std::nullopt) {
                auto image = std::make_shared<const ::at1::hse_source::IndexedImage>(std::move(*decoded));
                active_.insert_or_assign(id.value, Lease{key, std::move(image), next_revision_});
                ++next_revision_;
                return true;
            }
        }
    } catch (...) {
        // Failure cannot change AOT execution or publish partial resources.
    }
    release(id);
    return false;
}

std::optional<Lease> Session::lookup(ImageId id) const noexcept {
    const auto it = active_.find(id.value);
    if (it == active_.end()) return {};
    return it->second;
}
Image Session::lookup(const Key &key) const noexcept {
    const auto it = active_.find(key.id.value);
    return it != active_.end() && it->second.key == key ? it->second.image : Image{};
}
void Session::release(ImageId id) noexcept { active_.erase(id.value); }
void Session::reset() noexcept { active_.clear(); }
Session &session() noexcept { static Session value; return value; }

Image author_image(void *context, std::uint16_t id) noexcept {
    if (!context) return {};
    const auto lease = static_cast<Session *>(context)->lookup(ImageId{id});
    return lease ? lease->image : Image{};
}

void pre_tim(const Cpu &c) noexcept {
    const auto id = source_id(c, false);
    if (!id) return;
    const auto source = c.r[4].w[0], descriptor = c.r[5].w[0], sp = c.r[29].w[0];
    if (!(sp & 15) && ram(sp, 4) && ram32(sp) == tim_size && ram(source, tim_size) &&
        !overlap(source, tim_size, sp, 4) && !overlap(source, tim_size, descriptor, stride)) {
        session().acquire(*id, {ram_access_range(source,tim_size), tim_size});
    } else {
        session().release(*id);
    }
}
void foreign_tim(const Cpu &c) noexcept {
    // Native texture ownership supplies TIM2 materials. A format replacement
    // must still retire any indexed HSE atlas bound to the same descriptor.
    const auto id=source_id(c,true);
    if (id) session().release(*id);
    else if (const auto d=descriptor_id(c.r[5].d[0]); d && (d->value==231 || d->value==232))
        session().release(*d);
}
void retire(const Cpu &c) noexcept {
    const auto id = c.r[4].d[0];
    // The retail teardown ignores reserved descriptors below 7.
    if (id >= 7 && id < count) session().release(ImageId{static_cast<std::uint16_t>(id)});
}
} // namespace ps2::at1_native_effect_assets
