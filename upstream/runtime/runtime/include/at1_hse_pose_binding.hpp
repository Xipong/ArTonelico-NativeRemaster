#pragma once

#include "../../engine/include/at1/hse_pose_2d.hpp"
#include "at1_native_effect_assets.hpp"
#include "ps2/fpu.hpp"
#include <bit>
#include <cmath>
#include <cstring>

namespace ps2::at1_hse_pose_binding {
namespace src = ::at1::hse_source;
namespace geom = ::at1::hse_geometry;
namespace native = ::at1::hse_pose_2d;
namespace assets = at1_native_effect_assets;
namespace model = ::at1::effect_author;

// Retail JP 2f0a3fe2, unit_0009.cpp entry 146, label before the 144-byte
// prologue. $a0 = HSE component (not the enclosing actor), $sp = caller
// SP, $ra = full return from original JAL. c.pc is not a label witness.
// Full ELF/AOT authentication belongs to the hook installer; both hashes
// and original entry/return instructions are exercised by the JP fixture.
inline constexpr std::uint32_t entry_pc=0x126328;
inline constexpr std::uint32_t entry_word=0x27bdff70;
inline constexpr std::uint32_t jal_word=0x0c0498ca;
// Direct JALs outside the separate 0x17xxxx effect graph. This is an ABI
// allowlist, not proof that every invoking pass targets the main scene.
inline constexpr std::array<std::uint32_t,15> direct_returns{
    0x117fe0,0x1253bc,0x129e58,0x12a364,0x12f990,0x180624,0x18bc60,0x1c77ec,
    0x1db7f0,0x2cbd34,0x2e9690,0x2e96e0,0x306f68,0x32316c,0x329b94};

enum class Refusal { none, entry, scene, inactive, actor, style, hse_owner, hse_payload, image, geometry, allocation };

struct Bound {
    model::Group group;
    std::vector<assets::Key> image_keys; // aligned with group.images; independent of VRAM placement
    src::Pose pose; // retained cel/group, part order/offsets after the source's disabled-slot filtering
    src::Opacity opacity;
    std::uint64_t draw_order;
    std::uint32_t caller, actor; // provenance only, not valid dereference/lifetime tokens
    std::uint16_t resource_id, fog;
    std::int16_t animation, cel;
    std::uint8_t blend_selector, clut_selector;
    std::int32_t actor_depth, authored_depth;
};
struct Result {
    std::optional<Bound> value;
    Refusal refusal{};
};

namespace detail {
struct Ram {
    std::span<const std::uint8_t> bytes;
    std::span<const std::uint8_t> get(std::uint64_t address,std::size_t size) const noexcept {
        if (!address || address>=bytes.size() || size>bytes.size()-address) return {};
        return bytes.subspan(static_cast<std::size_t>(address),size);
    }
    template<class T> T get(std::uint64_t address) const noexcept {
        const auto v=get(address,sizeof(T));
        T out{};
        if (!v.empty()) std::memcpy(&out,v.data(),sizeof(T)); // target and host are little-endian
        return out;
    }
};

inline bool loaded_pose(Ram ram, std::uint16_t id, std::uint32_t table, unsigned animation,
                        std::span<const std::uint8_t> &payload, Refusal &error) noexcept {
    // Retail 0x125db4 -> 0x12a828 uses this owner registry. 0x12ae30
    // fills the descriptor, copies counts, fixes part pointers and roots
    // each source allocation in the fourth word of its registry slot.
    constexpr std::uint32_t registry=0xc265e0;
    if (!table || (table&15) || id>=414) return false;
    std::uint32_t owner=0;
    for (unsigned i=0;i<32;++i) {
        const auto slot=registry+20*i;
        if (ram.get<std::uint32_t>(slot+4)!=table) continue;
        if (owner || ram.get<std::uint16_t>(slot)!=id) return false;
        owner=slot;
    }
    if (!owner) return false;
    const auto count=ram.get<std::uint16_t>(owner+16);
    const auto arena=ram.get<std::uint32_t>(owner+8), allocations=ram.get<std::uint32_t>(owner+12);
    if (animation>=count || count>49 || (arena&15) || (allocations&15) ||
        ram.get(table,count*20u).empty() || ram.get(arena,count*648u).empty() || ram.get(allocations,count*4u).empty()) return false;
    const auto desc=table+20u*animation, row=arena+648u*animation;
    const auto start=ram.get<std::uint32_t>(allocations+4u*animation);
    if (!start || (start&15) || ram.get<std::uint32_t>(desc+4)!=std::uint64_t(start)+12 ||
        ram.get<std::uint32_t>(desc+12)!=row+516 || ram.get<std::uint32_t>(desc+16)!=row+4) return false;

    error=Refusal::hse_payload;
    const auto head=ram.get(start,12);
    if (head.empty() || head[0]!='H' || head[1]!='S' || head[2]!='E') return false;
    const unsigned cels=head[3], groups=head[4], commands=unsigned(head[8])|(unsigned(head[9])<<8);
    if (!cels || cels>commands || commands>128 || !groups || groups>127 ||
        cels!=ram.get<std::uint8_t>(desc) || groups!=ram.get<std::uint8_t>(desc+8) ||
        commands!=ram.get<std::uint16_t>(row+644)) return false;
    const unsigned counts_at=12+((10*commands+3)&~3u), parts_at=counts_at+((groups+3)&~3u);
    const auto counts=ram.get(std::uint64_t(start)+counts_at,groups);
    if (counts.empty() || !std::ranges::equal(counts,ram.get(row+516,groups))) return false;
    unsigned parts=0;
    for (unsigned i=0;i<groups;++i) {
        if (counts[i]>127 || ram.get<std::uint32_t>(row+4+4*i)!=std::uint64_t(start)+parts_at+28u*parts) return false;
        parts+=counts[i];
    }
    payload=ram.get(start,parts_at+28u*parts);
    return !payload.empty();
}

inline std::optional<native::Blend> material(std::uint8_t selector, const native::Scene &scene) noexcept {
    using Blend=native::Blend;
    // Selector 1 emits no ALPHA; 3 emits 0x48 (Cs*As+Cd) on context 0,
    // then restores selector 1 (0x44). Other ALPHA operators are not
    // represented here; never fall back to an approximate blend.
    if (selector==3) return Blend::additive;
    if (selector==1 && scene.inherited_blend &&
        (*scene.inherited_blend==Blend::source_over || *scene.inherited_blend==Blend::additive))
        return scene.inherited_blend;
    return {};
}

inline std::optional<std::int32_t> depth(std::int32_t z, bool fixed) noexcept {
    if (fixed) return z;
    if (z<=0) return {};
    // 0x12645c..0x1264c0, constants at 0xa76e08/0xa76e0c. Keep EE
    // rounding at each step and the signed fixed conversion before <<4.
    constexpr std::uint32_t origin=0x47000000, scale=0xc2fc6633;
    std::uint32_t status=0;
    const auto input=fp::cvt_s_w(static_cast<std::uint32_t>(z));
    const auto distance=fp::ee::sub(status,input,origin);
    const auto product=fp::ee::mul(status,distance,scale);
    const auto numerator=fp::ee::add(status,product,origin);
    const auto projected=fp::ee::div(status,numerator,input);
    const auto result=fp::cvt_w_s(projected);
    if (result>0xfffff) return {}; // no signed saturation or 24-bit XYZF wrap
    return static_cast<std::int32_t>(result*16);
}
} // namespace detail

// Call synchronously at the pinned entry only with exact main-EE RAM and a
// resolved main-scene state. The optional trig feed must be read-only and
// reproduce retail samples; no host libm or nested EE execution in a hook.
// This read-only result never authorizes a skip (nor does "inactive"). A
// future owner must atomically insert the whole list at its original ordering
// point, preserve legacy writer/flush, CLUT/residency, ALPHA restore and
// continuation effects, and prove target state and pixel equivalence.
inline Result bind_entry(const Cpu &c, std::span<const std::uint8_t> ee_ram,
        const native::Scene &scene, const assets::Session &session, geom::Trig trig = {}) noexcept {
    const auto reject=[](Refusal r) -> Result { return {{},r}; };
    constexpr std::size_t ram_size=32u<<20;
    const detail::Ram ram{ee_ram};
    const auto actor=c.r[4].w[0], sp=c.r[29].w[0], ra=c.r[31].w[0];
    if (ee_ram.size()!=ram_size || c.r[4].d[0]!=actor || c.r[29].d[0]!=sp || c.r[31].d[0]!=ra ||
        (sp&15) || sp<144 || ram.get(sp-144,144).empty() ||
        std::ranges::find(direct_returns,ra)==direct_returns.end() ||
        ram.get<std::uint32_t>(ra-8)!=jal_word || ram.get<std::uint32_t>(entry_pc)!=entry_word)
        return reject(Refusal::entry);
    if (!native::valid_scene(scene)) return reject(Refusal::scene);
    if ((actor&7) || ram.get(actor,152).empty()) return reject(Refusal::actor);
    const auto rgba=ram.get<std::array<std::uint8_t,4>>(actor+116);
    const auto sx=ram.get<float>(actor+140), sy=ram.get<float>(actor+144);
    const auto animation=ram.get<std::int16_t>(actor+124), cel=ram.get<std::int16_t>(actor+126);
    if (!rgba[3] || sx==0 || sy==0 || animation<0) return reject(Refusal::inactive);
    if (!std::isnormal(sx) || !std::isnormal(sy) || cel<0) return reject(Refusal::actor);
    const auto fog=ram.get<std::uint16_t>(actor+120);
    const auto clut=ram.get<std::uint8_t>(actor+130), blend=ram.get<std::uint8_t>(actor+131);
    const auto paint=detail::material(blend,scene);
    // 0x10e194 puts +130 in TEXCLUT.COV, not TEST. The shared material
    // has no non-default palette window or color fog; even full intensity
    // fog has a fixed-point rounding step in the legacy fragment path.
    if (!paint || clut || fog!=255) return reject(Refusal::style);
    const auto flags=ram.get<std::uint32_t>(actor+148);
    const bool fixed=flags&16;
    const auto z=ram.get<std::int32_t>(actor+16);
    const auto authored_z=detail::depth(z,fixed);
    const auto x=ram.get<std::int16_t>(actor+12), y=ram.get<std::int16_t>(actor+14);
    const native::Placement placement{{fixed ? geom::Origin{x,y} : geom::origin_2d(x,y),sx,sy,
        ram.get<std::int16_t>(actor+132),bool(flags&2),bool(flags&4)},authored_z.value_or(-1),rgba,*paint};
    if (!native::valid_placement(scene,placement)) return reject(Refusal::geometry);

    try {
        const auto id=ram.get<std::uint16_t>(actor+122);
        std::span<const std::uint8_t> payload;
        auto reason=Refusal::hse_owner;
        if (!detail::loaded_pose(ram,id,ram.get<std::uint32_t>(actor+8),animation,payload,reason)) return reject(reason);
        auto slots=ram.get<std::array<std::int16_t,32>>(actor+52);
        const auto original=slots;
        for (auto &slot:slots) if (slot<0) slot=0; // parse, then discard exactly the skipped parts
        auto pose=src::pose(payload,cel,slots);
        if (!pose) return reject(Refusal::hse_payload);
        std::erase_if(pose->parts,[&](const auto &part) { return original[(part.flags>>14)&31]<0; });
        if (pose->parts.empty()) return reject(Refusal::inactive);
        std::vector<model::Image> images;
        std::vector<assets::Key> keys;
        for (const auto &part:pose->parts) {
            if (std::ranges::find(images,part.image,&model::Image::ordinal)!=images.end()) continue;
            const auto lease=session.lookup(assets::ImageId{part.image});
            if (!lease) return reject(Refusal::image);
            images.push_back({part.image,lease->image,0,scene.linear}); // immutable pointer is the native cache identity
            keys.push_back(lease->key);
        }
        auto group=native::assemble(*pose,scene,placement,std::move(images),trig);
        if (!group) return reject(Refusal::geometry);
        return {Bound{std::move(*group),std::move(keys),std::move(*pose),scene.opacity,scene.draw_order,
                      ra,actor,id,fog,animation,cel,blend,clut,z,*authored_z},Refusal::none};
    } catch (...) {
        return reject(Refusal::allocation);
    }
}
} // namespace ps2::at1_hse_pose_binding
