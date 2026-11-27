#include "at1_native_effect_assets.hpp"
#include "at1_model_sha256.hpp"
#include "../../engine/include/at1/textured_effect_source.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <vector>

namespace ps2::at1_native_effect_assets {
namespace {
constexpr std::size_t tim_size = 66080;
constexpr std::uint32_t descriptors = 0xadeae0, stride = 0x140, count = 0x1055;
constexpr std::array<ContentVersion,2> tim2_versions{{
    {0x52,0x8f,0x7f,0xd3,0x17,0xdc,0xef,0x00,0x03,0xef,0xb9,0x2c,0x82,0xbe,0x4f,0x3a,
     0x51,0x64,0xfc,0xc1,0xd6,0xd5,0x35,0x74,0x37,0xc2,0xb3,0x47,0x02,0xb4,0xb5,0xbc},
    {0x56,0x57,0x2a,0x29,0xb6,0x11,0x9f,0x5e,0x29,0x3f,0x25,0x9b,0x9a,0x07,0xce,0x52,
     0x93,0x7b,0x10,0x3b,0x94,0x5d,0xc8,0xc9,0xfd,0x18,0x9b,0xf8,0x3a,0xcc,0xad,0x56},
}};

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
    const auto *p = PS2_RAM + address;
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
bool descriptor_ready(std::uint32_t d) noexcept {
    return (ram32(d+0x52)&0xffffu)==1;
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
    if (from_pack && !(PS2_RAM[descriptor+0x50] | PS2_RAM[descriptor+0x51])) return {};
    return id;
}
} // namespace

bool Session::acquire(ImageId id, std::span<const std::uint8_t> source) noexcept {
    rgba_.erase(id.value);
    try {
        if (source.size() == tim_size) {
            const Key key{id, ::at1::model_resource::detail::sha256(source)};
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

bool Session::acquire_tim2(ImageId id, std::span<const std::uint8_t> source) noexcept {
    active_.erase(id.value);
    if (authored_tim2(id) && source.size()==effect_tim2_bytes) {
        try {
            const Key key{id, ::at1::model_resource::detail::sha256(source)};
            if (auto old=lookup_rgba(id); old && old->key==key) return true;
            if (next_revision_ && key.version==tim2_versions[id.value-eff1_id]) {
                if (auto image=::at1::textured_effect_source::decode_tim2_bilinear_material(source,id.value,next_revision_)) {
                    rgba_.insert_or_assign(id.value,Tim2Binding{{key,std::move(*image)}});
                    ++next_revision_;
                    return true;
                }
            }
        } catch (...) {
            // An unsuccessful replacement cannot keep the previous binding active.
        }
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
std::optional<RgbaLease> Session::lookup_rgba(ImageId id) const noexcept {
    const auto it=rgba_.find(id.value);
    return it==rgba_.end() ? std::optional<RgbaLease>{} : it->second.lease;
}

std::optional<RgbaLease> Session::resident_tim2(ImageId id) const noexcept {
    const auto it=rgba_.find(id.value);
    if (it==rgba_.end() || !it->second.backing) return {};
    const auto d=descriptors+stride*id.value;
    if (!descriptor_ready(d) || ram32(d+0x54)!=it->second.backing) return {};
    return it->second.lease;
}

void Session::begin_tim2(ImageId id, std::uint32_t source, std::uint32_t sp, std::uint32_t ra) noexcept {
    // A real reload is another lifetime even when the file and address repeat.
    release(id);
    const auto d=descriptors+stride*id.value;
    if (!authored_tim2(id) || (sp&15) || !ram(sp,4) || ram32(sp)!=effect_tim2_bytes ||
        (source&15) || !ram(source,effect_tim2_bytes) || overlap(source,effect_tim2_bytes,sp,4) ||
        overlap(source,effect_tim2_bytes,d,stride) || !acquire_tim2(id,{PS2_RAM+source,effect_tim2_bytes})) return;
    auto &entry=rgba_.find(id.value)->second;
    entry.source=source;
    entry.caller_sp=sp;
    entry.caller_ra=ra;
}

void Session::end_tim2(const Cpu &c) noexcept {
    // Common parser epilogue (success and error), before the 80-byte frame is popped.
    const auto sp=c.r[29].d[0];
    if (!sp || (sp&15) || sp>kRamSize-80) return;
    const auto saved=static_cast<std::uint32_t>(sp)+72;
    if (ram32(saved+4)) return;
    const auto caller=ram32(saved);
    for (const ImageId id : {ImageId{eff1_id},ImageId{eff2_id}}) {
        const auto it=rgba_.find(id.value);
        if (it==rgba_.end()) continue;
        auto &e=it->second;
        if (!e.source || sp+80!=e.caller_sp || caller!=e.caller_ra) continue;
        const auto d=descriptors+stride*id.value;
        const auto backing=ram32(d+0x54);
        if (c.r[2].d[0]!=1 || c.r[21].d[0]!=1 || c.r[22].d[0]!=3 || c.r[16].d[0]!=d+stride ||
            c.r[19].d[0]!=e.source || !descriptor_ready(d) || (backing&15) ||
            !ram(backing,effect_tim2_bytes) || overlap(backing,effect_tim2_bytes,d,stride) ||
            ::at1::model_resource::detail::sha256({PS2_RAM+backing,effect_tim2_bytes})!=e.lease.key.version) {
            rgba_.erase(it);
            continue;
        }
        e.backing=backing;
        e.source=e.caller_sp=e.caller_ra=0;
    }
}
void Session::release(ImageId id) noexcept { active_.erase(id.value); rgba_.erase(id.value); }
void Session::reset() noexcept { active_.clear(); rgba_.clear(); }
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
        session().acquire(*id, {PS2_RAM+source, tim_size});
    } else {
        session().release(*id);
    }
}
void foreign_tim(const Cpu &c) noexcept {
    const auto id=source_id(c,true);
    if (id) session().begin_tim2(*id,c.r[4].w[0],c.r[29].w[0],c.r[31].w[0]);
    else if (const auto d=descriptor_id(c.r[5].d[0]); d && authored_tim2(*d)) session().release(*d);
}
void finish_tim2(const Cpu &c) noexcept { session().end_tim2(c); }
void retire(const Cpu &c) noexcept {
    const auto id = c.r[4].d[0];
    // The retail teardown ignores reserved descriptors below 7.
    if (id >= 7 && id < count) session().release(ImageId{static_cast<std::uint16_t>(id)});
}
} // namespace ps2::at1_native_effect_assets
