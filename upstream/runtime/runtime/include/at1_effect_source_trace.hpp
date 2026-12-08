#pragma once

// Diagnostic only: the retail author's parameters and pre-store vertices, not
// a renderer, GS admission predicate, or authority to skip any original call.
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace ps2::at1_effect_source_trace {

struct Window {
    std::uint64_t first{}, last{};
    bool includes(std::uint64_t frame) const noexcept { return first && first <= frame && frame <= last; }
};

inline Window parse_window(std::string_view s) noexcept {
    Window result;
    const auto colon = s.find(':');
    const auto number = [](std::string_view t, std::uint64_t &n) {
        if (t.empty()) return false;
        const auto [p, err] = std::from_chars(t.data(), t.data()+t.size(), n);
        return err == std::errc{} && p == t.data()+t.size();
    };
    if (colon == s.npos || !number(s.substr(0,colon),result.first) ||
        !number(s.substr(colon+1),result.last) || !result.first ||
        result.last < result.first || result.last-result.first > 255) return {};
    return result;
}

inline unsigned long long frame() noexcept {
    static const auto window = [] {
        const char *value = std::getenv("AT1_EFFECT_SOURCE_TRACE");
        return value ? parse_window(value) : Window{};
    }();
    if (!window.first) return 0;
    const auto current = frame_count();
    return window.includes(current) ? current : 0;
}

template<class T> inline T read(std::uint32_t address) noexcept {
    T value{};
    // Observe plain EE RAM only. No MMIO, memory aliases or faulting guest reads.
    if (address <= kRamSize-sizeof(T)) std::memcpy(&value, ram_access_range(address,sizeof(T)), sizeof(T));
    return value;
}

struct Wave {
    unsigned wrapper{}, sequence{}, draws{};
    std::uint32_t staging{};
};
inline thread_local Wave wave{};
inline thread_local unsigned wrapper_id{}, sequence{}, records{};
inline thread_local std::uint32_t wrapper_sp{};

inline bool reserve() noexcept {
    constexpr unsigned limit = 4096;
    if (records >= limit) return false;
    if (++records == limit) {
        std::fputs("[at1-effect-source] record limit reached; remaining trace incomplete\n", stderr);
        return false;
    }
    return true;
}

inline void dispatch_effect(const Cpu &c) noexcept {
    const auto f = frame();
    if (!f || !reserve()) return;
    const auto owner = c.r[4].w[0];
    std::fprintf(stderr,"[at1-effect-source] kind=dispatch ee=%llu ra=%08x sp=%08x owner=%08x entry=%08x mode=%u tint=%08x flags=%08x\n",
        f,c.r[31].w[0],c.r[29].w[0],owner,read<std::uint32_t>(owner+8),read<std::uint32_t>(owner+20),
        read<std::uint32_t>(owner+188),read<std::uint32_t>(owner+256));
}

inline void wrapper(const Cpu &c) noexcept {
    wave = {};
    const auto f = frame();
    if (!f) { wrapper_sp = 0; return; }
    wrapper_sp = c.r[29].w[0];
    ++wrapper_id;
    if (!reserve()) return;
    std::fprintf(stderr,"[at1-effect-source] kind=wrapper ee=%llu id=%u ra=%08x sp=%08x entries=%08x count=%d modes=%08x override=%08x\n",
        f,wrapper_id,c.r[31].w[0],wrapper_sp,c.r[4].w[0],c.r[5].sw[0],c.r[6].w[0],c.r[7].w[0]);
}

inline void paint(const Cpu &c) noexcept {
    const auto f = frame();
    if (!f || !wrapper_sp || c.r[29].w[0] != wrapper_sp-128 || !reserve()) return;
    // At jal 0x17ad88 the delay slot passes s0, not the preceding value of a0.
    const auto entry = c.r[16].w[0];
    std::fprintf(stderr,"[at1-effect-source] kind=paint ee=%llu id=%u entry=%08x hse_table=%08x animation=%d cel=%d target=%04x\n",
        f,wrapper_id,entry,read<std::uint32_t>(entry+8),read<std::int16_t>(entry+124),
        read<std::int16_t>(entry+126),c.r[22].w[0]&0xffff);
}

inline void wrapper_end(const Cpu &c) noexcept {
    if (!wrapper_sp || c.r[29].w[0] != wrapper_sp-128) return;
    const auto f = frame();
    if (f && reserve())
        std::fprintf(stderr,"[at1-effect-source] kind=wrapper-end ee=%llu id=%u\n",f,wrapper_id);
    wrapper_sp = 0;
    wave = {};
}

inline void wave_begin(const Cpu &c, unsigned axis) noexcept {
    wave = {};
    const auto f = frame();
    if (!f) return;
    const auto ra = c.r[31].w[0], sp = c.r[29].w[0], entry = c.r[5].w[0];
    const bool wrapped = wrapper_sp && sp == wrapper_sp-128 && (ra == 0x17b07c || ra == 0x17b0c0);
    wave = {wrapped ? wrapper_id : 0, ++sequence,0,sp-208};
    if (!reserve()) return;
    const auto gp = c.r[28].w[0];
    std::fprintf(stderr,"[at1-effect-source] kind=wave ee=%llu id=%u wave=%u axis=%u ra=%08x entry=%08x pose=%d,%d,%d tint=%08x blend=%u scale=%08x,%08x flags=%08x params=%d,%d,%d size=%d,%d tex=%016llx\n",
        f,wave.wrapper,wave.sequence,axis,ra,entry,read<std::int16_t>(entry+12),read<std::int16_t>(entry+14),
        read<std::int32_t>(entry+16),read<std::uint32_t>(entry+116),unsigned(read<std::uint8_t>(entry+131)),
        read<std::uint32_t>(entry+140),read<std::uint32_t>(entry+144),read<std::uint32_t>(entry+148),
        c.r[7].sw[0],c.r[8].sw[0],c.r[9].sw[0],read<std::int16_t>(gp-26614),read<std::int16_t>(gp-26612),
        static_cast<unsigned long long>(c.r[6].d[0]));
}

inline void vertex_pair(const Cpu &c, bool projected) noexcept {
    if (!wave.sequence) return;
    const auto sp = c.r[29].w[0];
    const auto ra = projected ? read<std::uint32_t>(sp+104) : c.r[31].w[0];
    if (projected ? (ra != 0x17be5c && ra != 0x17c274) : (ra != 0x17bef0 && ra != 0x17c308)) return;
    const auto stage = projected ? c.r[17].w[0] : c.r[5].w[0];
    if (stage != wave.staging) return;
    const auto draw = wave.draws++;
    const auto f = frame();
    if (!f || (draw >= 3 && draw%64 != 0) || !reserve()) return;
    const auto first = projected ? sp+16 : stage+32;
    const auto second = projected ? sp+32 : stage+64;
    std::fprintf(stderr,"[at1-effect-source] kind=vertices ee=%llu id=%u wave=%u ordinal=%u ra=%08x projected=%u culled=%u xy=%d,%d,%d,%d z=%08x,%08x uv=%u,%u,%u,%u\n",
        f,wave.wrapper,wave.sequence,draw,ra,unsigned(projected),unsigned(projected && c.r[2].d[0]!=0),
        read<std::int32_t>(first),read<std::int32_t>(first+4),read<std::int32_t>(second),read<std::int32_t>(second+4),
        read<std::uint32_t>(first+8),read<std::uint32_t>(second+8),read<std::uint32_t>(stage+16),
        read<std::uint32_t>(stage+20),read<std::uint32_t>(stage+48),read<std::uint32_t>(stage+52));
}

} // namespace ps2::at1_effect_source_trace
