#pragma once

// Private authored-effect census. No renderer admission, no writes to EE RAM,
// no replacement of the original FX/GIF path. One owner: the EE thread.
#include "at1_material_origin_census.hpp"
#include "at1_late_material_owner.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "../../engine/include/at1/textured_effect_source.hpp"

namespace ps2::at1_pipe_material_census {
namespace census = at1_material_origin_census;
using census::number;
using Word4 = std::array<std::uint32_t, 4>;
inline constexpr unsigned tim_size = 0x4440, descriptors = 0xadeae0, stride = 0x140;
inline constexpr unsigned source_layout = 30128, fx_layout = 105856, fx_owner = 0xa7a7c4;
inline constexpr unsigned record_size = 80, source_count = 60, fx_count = 50;

struct Source {
    std::uint16_t image;
    std::uint32_t branch;
    census::Hash digest;
};
inline constexpr std::array<Source, 2> sources{{
    {263, 0x2fb4b0, {0x06,0xd9,0x01,0xb6,0xc8,0x5e,0x8d,0x4c,0x57,0x60,0x94,0x09,0x00,0x65,0x5b,0xe2,
                    0x6e,0xf8,0x6b,0x7c,0xeb,0xfe,0x4c,0x84,0xe6,0x5d,0x03,0x30,0xc6,0x61,0x44,0x26}},
    {265, 0x2fc228, {0x46,0xc9,0xd2,0x40,0x96,0xc6,0xd7,0xb7,0x06,0xd4,0xe9,0x59,0xd7,0x2b,0x7b,0x59,
                    0xfe,0xfb,0x60,0x5e,0x30,0x4e,0xd6,0x74,0x5e,0x06,0x8f,0x74,0x62,0xac,0xc0,0xc3}},
}};
inline const Source *identify(std::uint32_t id) noexcept {
    for (const auto &s : sources) if (s.image == id) return &s;
    return nullptr;
}
inline bool ram(std::uint64_t p, unsigned n, unsigned align = 1) noexcept {
    return n <= kRamSize && p && !(p & (align - 1)) && p <= kRamSize - n;
}
inline unsigned descriptor(const Source &s) noexcept { return descriptors + stride * s.image; }
inline Word4 vector_at(std::uint32_t ptr) noexcept {
    return {ld32(ptr), ld32(ptr + 4), ld32(ptr + 8), ld32(ptr + 12)};
}

struct Operands {
    std::uint16_t parameter0{}, parameter1{};
    std::array<std::uint32_t, 2> words{};
    std::array<Word4, 2> vectors{}; // exact EE bits; no inferred geometry/material mode
    bool operator==(const Operands &) const = default;
};
inline Operands operands(std::uint32_t ptr, unsigned first) noexcept {
    return {ld16(ptr + first), ld16(ptr + first + 2), {ld32(ptr + 16), ld32(ptr + 20)},
            {vector_at(ptr + 48), vector_at(ptr + 64)}};
}
struct Invocation {
    const Source *source{}; // immutable retail table entry, never a guest pointer
    ::at1::effect_author::Image material;
    Operands input;
    std::uint64_t sequence{}, produced_ee{}, committed_ee{};
    std::uint32_t script_record{}, fx_record{}; // diagnostic identity, not renderer inputs
};

class Session {
    using Image = ::at1::effect_author::Image;
    struct Asset {
        std::optional<Image> material;
        std::uint32_t source{}, caller_sp{}, caller_ra{}, copy{};
        std::uint64_t ready_ee{};
        std::uint32_t loader_owner{};
    };
    struct Ticket {
        std::uint32_t record{};
        const Source *source{};
        std::uint64_t sequence{}, generation{}, ee{};
        Operands input;
    };
    std::array<Asset, sources.size()> assets_{};
    std::array<Ticket, 128> tickets_{};
    std::uint64_t next_generation_ = 1, next_sequence_ = 1;
    Asset &asset(const Source &s) noexcept { return assets_[&s - sources.data()]; }

    const Image *live(const Source &s) noexcept {
        const auto &a = asset(s);
        const auto d = descriptor(s);
        if (!a.material || !a.copy || ld16(d + 0x52) != 1 || ld32(d + 0x54) != a.copy) return nullptr;
        return &*a.material;
    }
    static std::uint32_t write_record(const Cpu &c) noexcept {
        const auto owner = c.r[4].d[0];
        if (!ram(owner, source_layout + 4816, 16)) return 0;
        const auto base = static_cast<std::uint32_t>(owner) + source_layout;
        const auto index = ld32(base + 4812);
        return index < source_count && ld32(base + 4800) < source_count - 1 ? base + index * record_size : 0;
    }
    Ticket *find(std::uint32_t ptr) noexcept {
        for (auto &t : tickets_) if (t.record == ptr) return &t;
        return nullptr;
    }
public:
    at1_late_material_owner::Lease lease(unsigned id) noexcept {
        const auto *s = identify(id);
        if (!s) return {};
        if (const auto *im = live(*s)) {
            const auto &a = asset(*s);
            return {im->generation, a.ready_ee, a.copy, a.loader_owner};
        }
        return {};
    }
    void release(unsigned id) noexcept {
        if (const auto *s = identify(id)) asset(*s) = {};
    }
    void reset() noexcept { assets_ = {}; tickets_ = {}; }
    void source_begin(const Cpu &c, unsigned id) noexcept {
        const auto *s = identify(id);
        if (!s) return;
        auto &a = asset(*s);
        a = {}; // a failed or byte-identical reload cannot preserve the old allocation's generation
        const auto src = c.r[4].d[0], sp = c.r[29].d[0], ra = c.r[31].d[0];
        const auto d = descriptor(*s);
        if ((ra != 0x10cafc && ra != 0x19edf4) || c.r[5].d[0] != d || c.r[6].d[0] != 3 ||
            !ram(src, tim_size, 16) || !ram(sp, 4, 16) || ld32(sp) != tim_size ||
            (src < d + stride && d < src + tim_size) || (src < sp + 4 && sp < src + tim_size)) return;
        const std::span<const std::uint8_t> bytes(PS2_RAM + src, tim_size);
        if (!next_generation_ || census::sha256(bytes) != s->digest) return;
        try {
            if (auto image = ::at1::textured_effect_source::decode_tim2_bilinear_material(bytes, s->image, next_generation_)) {
                ++next_generation_;
                a = {std::move(image), static_cast<std::uint32_t>(src), static_cast<std::uint32_t>(sp),
                     static_cast<std::uint32_t>(ra), 0};
            }
        } catch (...) { /* no admission on allocation failure */ }
    }
    // 0x10D7D0: successful parser tail. Descriptor +54 owns the TIM2 backing
    // (retained input or private copy); +52 is readiness, not the +50 refcount.
    void source_ready(const Cpu &c, std::uint64_t ee = 0) noexcept {
        const auto sp = c.r[29].d[0];
        if (!ram(sp, 80, 16) || c.r[21].d[0] != 1) return;
        for (const auto &s : sources) {
            auto &a = asset(s);
            const auto d = descriptor(s);
            if (!a.material || a.copy || c.r[16].d[0] != d + stride || c.r[19].d[0] != a.source ||
                sp + 80 != a.caller_sp || ld64(sp + 72) != a.caller_ra) continue;
            const auto copy = ld32(d + 0x54);
            if (ram(copy, tim_size, 16) && ld16(d + 0x52) == 1 &&
                census::sha256({PS2_RAM + copy, tim_size}) == s.digest) {
                a.copy = copy;
                a.ready_ee = ee;
                // Named 10CAA8 saves its caller at caller_sp+40. Only the
                // reviewed 10CB58 wrapper adds a second frame (16 bytes).
                if (a.caller_ra == 0x10cafc && ram(a.caller_sp,64,16)) {
                    const auto ret = ld64(a.caller_sp+40);
                    const auto owner = ret == 0x10cb74 ? ld64(a.caller_sp+48) : ret;
                    if (owner < kRamSize && !(owner & 3u)) a.loader_owner = static_cast<std::uint32_t>(owner);
                }
            } else a = {};
        }
    }
    void erase(std::uint64_t address) noexcept {
        if (address && address < kRamSize)
            if (auto *ticket = find(static_cast<std::uint32_t>(address))) *ticket = {};
    }
    void overwrite(const Cpu &c) noexcept { erase(write_record(c)); }
    static bool pipe_call(const Cpu &c) noexcept {
        const auto sp = c.r[29].d[0], p = c.r[22].d[0];
        return ram(sp, 96, 16) && ld64(sp + 24) == 0x1eb0d0 && ram(p, record_size, 16) &&
               identify(ld16(p + 6));
    }
    // 0x1EA3E4, after all 56/0/5 fields are stored, before the original
    // count increment can synchronously enter the script consumer.
    bool produce(const Cpu &c, std::uint64_t ee) noexcept {
        const auto p = c.r[17].d[0], sp = c.r[29].d[0], owner = c.r[19].d[0];
        if (!ram(p, record_size, 16) || !ram(sp, 120, 16) || !ram(owner, source_layout + 4816, 16) ||
            ld64(sp + 32) != 0x2fc3d0 || ld64(sp + 16) != owner || c.r[16].d[0] != owner + source_layout ||
            ld16(p) != 56 || ld16(p + 2) != 0 || ld16(p + 4) != 5 ||
            ld64(sp + 64) != ld16(p + 6)) return true;
        const auto base = static_cast<std::uint32_t>(owner) + source_layout;
        const auto index = ld32(base + 4812);
        if (index >= source_count || p != base + index * record_size || ld32(base + 4800) >= source_count - 1) return true;
        const auto *s = identify(ld16(p + 6));
        if (!s) return true;
        const auto *image = live(*s);
        for (auto &t : tickets_) if (!t.record) {
            if (!next_sequence_) return false;
            t = {static_cast<std::uint32_t>(p), s, next_sequence_++, image ? image->generation : 0, ee,
                 operands(static_cast<std::uint32_t>(p), 8)};
            return true;
        }
        return false;
    }
    // 0x1741AC: the original 0x173D3C writer has copied its actual arguments
    // into the FX ring and committed both count and write index. Exercise its
    // caller's still-live script record and the original FX payload, not TEX0.
    std::optional<Invocation> committed(const Cpu &c, std::uint64_t ee, const char *&why) noexcept {
        const auto sp = c.r[29].d[0], root = c.r[23].d[0], p = c.r[22].d[0];
        if (!ram(sp, 96, 16) || ld64(sp + 24) != 0x1eb0d0 ||
            !ram(root, source_layout + 4816, 16) || !ram(p, record_size, 16)) return {};
        const auto base = static_cast<std::uint32_t>(root) + source_layout;
        const auto index = ld32(base + 4808);
        if (index >= source_count || p != base + index * record_size || !ld32(base + 4800) ||
            ld16(p) != 56 || ld16(p + 2) != 0 || ld16(p + 4) != 5) return {};
        const auto *s = identify(ld16(p + 6));
        if (!s) return {};
        auto *ticket = find(static_cast<std::uint32_t>(p));
        if (!ticket) { why = "no-producer"; return {}; }
        const auto t = *ticket;
        *ticket = {}; // at most one invocation, including refusals
        const auto fx = c.r[16].d[0], out = c.r[17].d[0];
        const auto global = ld32(fx_owner);
        why = "fx-record-drift";
        if (!ram(fx, 4012, 16) || !ram(out, record_size, 16) || !global || fx != std::uint64_t(global) + fx_layout ||
            out < fx || out >= fx + fx_count * record_size || (out - fx) % record_size ||
            ld32(fx + 4008) != ((out - fx) / record_size + 1) % fx_count || !ld32(fx + 4000) ||
            ld32(fx + 4000) > fx_count || ld16(out) != 0 || ld16(out + 2) != 5 || ld16(out + 4) != s->image ||
            operands(static_cast<std::uint32_t>(out), 6) != t.input ||
            operands(static_cast<std::uint32_t>(p), 8) != t.input || t.source != s) return {};
        why = "source-lease-stale";
        const auto *image = live(*s);
        if (!image || image->generation != t.generation) return {};
        why = "source-copy-drift";
        if (census::sha256({PS2_RAM + asset(*s).copy, tim_size}) != s->digest) return {};
        why = nullptr;
        return Invocation{s, *image, t.input, t.sequence, t.ee, ee,
                          static_cast<std::uint32_t>(p), static_cast<std::uint32_t>(out)};
    }
};

inline Session &session() noexcept { static Session s; return s; }
inline bool capturing() noexcept { const auto w = census::window(); return w.first && frame_count() <= w.last; }
inline bool logging() noexcept { return census::window().includes(frame_count()); }
inline bool row() noexcept {
    static unsigned count{};
    if (count > 1024) return false;
    if (count++ < 1024) return true;
    std::fputs("[pipe-material] gap=row-limit\n", stderr);
    return false;
}
inline void release(unsigned id) noexcept { if (census::window().first && identify(id)) session().release(id); }
inline void reset() noexcept {
    if (census::window().first) session().reset();
    if (at1_late_material_owner::windows().a.first) at1_late_material_owner::reset_writers();
}
inline void source_begin(const Cpu &c, unsigned id) noexcept {
    if (!identify(id) || !capturing()) return;
    static unsigned offered{};
    if (offered < 512) {
        ++offered;
        session().source_begin(c, id);
    } else if (offered == 512) {
        ++offered;
        std::fputs("[pipe-material] gap=source-acquisition-limit\n", stderr);
    }
}
inline void source_ready(const Cpu &c) noexcept {
    if (capturing()) session().source_ready(c, frame_count());
}
inline void observe_material(const Cpu &c, std::uint32_t pc, std::uint32_t desc,
                             std::uint32_t address, std::uint64_t value) noexcept {
    namespace owner = at1_late_material_owner;
    const auto id = owner::image(desc);
    if (id >= owner::count || (!owner::focus(value) && !identify(id))) return;
    const auto ee = frame_count();
    if (owner::near_window(ee)) owner::store(c,ee,pc,desc,address,value,session().lease(id));
}
inline void erase(const Cpu &c) noexcept { if (capturing()) session().erase(c.r[4].d[0]); }
inline void overwrite(const Cpu &c) noexcept { if (capturing()) session().overwrite(c); }
inline void produce(const Cpu &c) noexcept {
    if (capturing() && !session().produce(c, frame_count()) && row())
        std::fputs("[pipe-material] gap=producer-capacity\n", stderr);
}
inline void committed(const Cpu &c) noexcept {
    if (!logging() || !Session::pipe_call(c) || !row()) return; // original pop erases older tickets
    const char *why = nullptr;
    if (auto i = session().committed(c, frame_count(), why)) {
        std::fprintf(stderr,"[pipe-material] kind=fx-commit ee=%llu producer_ee=%llu seq=%llu id=%u origin=%x"
            " generation=%llu script=%x fx=%x sha256=%s\n", number(i->committed_ee), number(i->produced_ee),
            number(i->sequence), unsigned(i->source->image), i->source->branch, number(i->material.generation),
            i->script_record, i->fx_record, census::hex(i->source->digest).data());
    } else if (why) {
        const auto p = c.r[22].w[0]; // validated by pipe_call above
        std::fprintf(stderr,"[pipe-material] kind=refusal ee=%llu id=%u script=%x reason=%s\n",
                     number(frame_count()), unsigned(ld16(p + 6)), p, why);
    }
}
} // namespace ps2::at1_pipe_material_census
