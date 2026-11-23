#pragma once

// Private diagnostic: carry the writer's *byte address* and the actual descriptor
// into the original GIF consumer. Never a draw admission rule or a second parser.
#include "at1_material_origin_census.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <cstring>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace ps2::at1_late_material_owner {
namespace census = at1_material_origin_census;
inline constexpr unsigned descriptors = 0xadeae0, stride = 0x140, count = 0x1055;
inline constexpr unsigned ram_size = 32u << 20, spr_size = 16u << 10, spr_base = 0x70000000;
inline unsigned image(std::uint32_t d) noexcept {
    return d >= descriptors && (d-descriptors)%stride == 0 ? (d-descriptors)/stride : count;
}
inline bool focus(std::uint64_t tex0) noexcept {
    const auto tbp = tex0 & 0x3fff;
    return (tbp == 0x3780 || tbp == 0x37c0) && ((tex0 >> 20) & 0x3fff) == 0x1dd3;
}
struct Windows {
    census::Window a{}, b{};
    bool includes(std::uint64_t f) const noexcept { return a.includes(f) || b.includes(f); }
};
inline Windows windows() noexcept {
    static const auto w = []() noexcept {
        try {
            const auto str = os::env("AT1_LATE_MATERIAL_OWNER");
            const std::string_view text(str);
            const auto comma = text.find(',');
            if (comma == text.npos) return Windows{census::parse(text), {}};
            const auto a = census::parse(text.substr(0, comma));
            const auto b = census::parse(text.substr(comma+1));
            if (!a.first || !b.first || b.first <= a.last) return Windows{};
            return Windows{a,b};
        } catch (...) { return Windows{}; }
    }();
    return w;
}
inline bool near_window(std::uint64_t f) noexcept {
    const auto w = windows();
    return w.includes(f) || (f != UINT64_MAX && w.includes(f+1));
}
struct Lease {
    std::uint64_t generation{}, ready_ee{};
    std::uint32_t backing{}, caller{};
};
struct Writer {
    std::uint64_t ee{}, value{};
    std::uint32_t descriptor{}, address{}, pc{}, ra{};
    std::array<std::uint32_t, 6> saved{};
    Lease lease{};
};
struct Word {
    std::size_t offset{};
    Writer writer{};
};
inline bool address_ok(std::uint32_t a) noexcept {
    return a && !(a & 7u) && (a <= ram_size-8 || (a >= spr_base && a <= spr_base+spr_size-8));
}

// Both writer mutation and extraction are EE-owned. A collision says unknown,
// never "most recent matching value". Writes invalidate even byte-identical stores.
class Writers {
    std::array<Writer, 4096> slots_{};
    static std::size_t slot(std::uint32_t addr) noexcept {
        const auto word = addr >> 3;
        return (word ^ (word >> 12)) & 4095u;
    }
public:
    void forget(std::uint32_t a, unsigned bytes) noexcept {
        if (!bytes || bytes > UINT32_MAX-a || (a >= ram_size && (a < spr_base || a >= spr_base+spr_size))) return;
        const auto end = a + bytes - 1u;
        for (auto i = a & ~7u;; i += 8u) {
            auto &s = slots_[slot(i)];
            if (s.address == i) s = {};
            if (i == (end & ~7u)) break;
        }
    }
    void record(Writer w) noexcept {
        if (address_ok(w.address) && image(w.descriptor) < count) slots_[slot(w.address)] = w;
    }
    const Writer *find(std::uint32_t a, std::uint64_t value, std::uint64_t ee) const noexcept {
        const auto &s = slots_[slot(a)];
        if (s.address == a && a && s.value == value && s.ee <= ee && ee-s.ee <= 1) return &s;
        return nullptr;
    }
    std::vector<Word> copy(std::uint32_t start, std::span<const std::uint8_t> data, std::uint64_t ee) const {
        std::vector<Word> out;
        if (!address_ok(start) || data.size() > 8192 || (start & 15u)) return out;
        const auto end = (start < ram_size) ? ram_size : spr_base+spr_size;
        if (data.size() > end-start) return out;
        for (std::size_t i = 0; i+8 <= data.size(); i += 8) {
            std::uint64_t v;
            std::memcpy(&v, data.data()+i, 8);
            if (const auto *s = find(start+static_cast<unsigned>(i),v,ee)) out.push_back({i,*s});
        }
        return out;
    }
};
inline Writers &writers() noexcept { static Writers w; return w; }
inline thread_local bool watch_writes{};
inline void written(std::uint32_t a, unsigned n) noexcept {
    if (watch_writes) writers().forget(a,n);
}
inline void reset_writers() noexcept { writers() = {}; watch_writes = false; }
inline void store(const Cpu &c, std::uint64_t ee, std::uint32_t pc, std::uint32_t descriptor,
                  std::uint32_t addr, std::uint64_t value, Lease lease) noexcept {
    const auto id = image(descriptor);
    if (id >= count || (!focus(value) && id != 263 && id != 265) || !near_window(ee)) return;
    watch_writes = true;
    writers().record({ee,value,descriptor,addr,pc,c.r[31].w[0],
                     {c.r[16].w[0],c.r[17].w[0],c.r[18].w[0],c.r[19].w[0],c.r[20].w[0],c.r[21].w[0]},lease});
}

// Copy across the two real queue publishes using (Ring*, monotonic byte position),
// never a reused pointer into the circular buffer. The consumer walks the original
// message in place; only its live byte extent is eligible for lookup and forwarding.
struct Key {
    const void *ring{};
    std::uint64_t position{};
    bool operator==(const Key &) const = default;
};
struct KeyHash {
    std::size_t operator()(Key k) const noexcept {
        return std::hash<const void *>{}(k.ring) ^ std::hash<std::uint64_t>{}(k.position);
    }
};
struct Incoming {
    const std::uint8_t *base{};
    std::size_t size{};
    std::vector<Word> words;
    std::optional<std::size_t> offset(const void *p, std::size_t n) const noexcept {
        const auto b = reinterpret_cast<std::uintptr_t>(base), a = reinterpret_cast<std::uintptr_t>(p);
        if (!base || a < b || n > size || a-b > size-n) return {};
        return a-b;
    }
    const Writer *find(const void *p, std::uint64_t value) const noexcept {
        auto off = offset(p, 8);
        if (off) for (const auto &w : words) if (w.offset == *off && w.writer.value == value) return &w.writer;
        return nullptr;
    }
    std::vector<Word> forward(const void *p, std::size_t n) const {
        std::vector<Word> out;
        if (const auto off = offset(p,n)) {
            for (const auto &w : words)
                if (w.offset >= *off && w.offset-*off <= n && n-(w.offset-*off) >= 8)
                    out.push_back({w.offset-*off, w.writer});
        }
        return out;
    }
};
inline thread_local Incoming incoming{};
inline thread_local Key incoming_key{};
inline bool row() noexcept {
    static unsigned count{}; // single render owner
    if (count < 8192) { ++count; return true; }
    if (count == 8192) { ++count; std::fputs("[material-owner] gap=row-limit\n",stderr); }
    return false;
}
class Transport {
    std::mutex lock_;
    std::unordered_map<Key, std::vector<Word>, KeyHash> pending_;
public:
    void post(Key k, std::vector<Word> words) {
        if (words.empty()) return;
        const std::lock_guard guard(lock_);
        if (pending_.size() >= 1024) {
            static bool warned{};
            if (!warned) std::fputs("[material-owner] gap=queue-capacity\n", stderr);
            warned = true;
            return;
        }
        pending_.emplace(k, std::move(words));
    }
    void peek(Key k, const std::uint8_t *p, std::size_t size) {
        if (incoming_key == k && incoming.base == p && incoming.size == size) return;
        incoming = {p,size,{}};
        incoming_key = k;
        const std::lock_guard guard(lock_);
        if (auto it=pending_.find(k); it != pending_.end()) {
            incoming.words = std::move(it->second);
            pending_.erase(it);
        }
    }
};
inline Transport &transport() noexcept { static Transport t; return t; }
inline void copy(Key k, const void *p, unsigned n, const std::uint8_t *ram,
                 const std::uint8_t *spr, std::uint64_t ee, bool from_ee) noexcept {
    if (!windows().a.first || !p || n < 16) return;
    try {
        if (!from_ee) {
            if (incoming.base) transport().post(k, incoming.forward(p,n));
            return;
        }
        if (!near_window(ee)) { watch_writes = false; return; }
        const auto a = reinterpret_cast<std::uintptr_t>(p);
        const auto r = reinterpret_cast<std::uintptr_t>(ram), s = reinterpret_cast<std::uintptr_t>(spr);
        const auto bytes = std::span(static_cast<const std::uint8_t *>(p), n);
        if (a > r && a-r < ram_size) transport().post(k,writers().copy(static_cast<unsigned>(a-r),bytes,ee));
        else if (a >= s && a-s < spr_size) transport().post(k,writers().copy(spr_base+static_cast<unsigned>(a-s),bytes,ee));
    } catch (...) { std::fputs("[material-owner] gap=queue-copy\n",stderr); }
}
inline void peek(Key k, const std::uint8_t *p, unsigned n) noexcept {
    if (windows().a.first) try { transport().peek(k,p,n); }
    catch (...) { incoming = {}; std::fputs("[material-owner] gap=queue-read\n",stderr); }
}
inline void pop() noexcept {
    if (windows().a.first) { incoming = {}; incoming_key = {}; }
}
inline void tex0(unsigned path, const void *at, unsigned reg, std::uint64_t value, std::uint64_t marker) noexcept {
    if ((reg != 6 && reg != 7) || !near_window(marker)) return;
    const auto off = incoming.offset(at,8);
    const auto *w = incoming.find(at,value);
    if ((!w && !focus(value)) || !row()) return;
    if (!w) {
        std::fprintf(stderr,"[material-owner] kind=bind marker=%llu path=%u tex0=%016llx owner=unknown queued=%u pos=%llu off=%zu\n",
                     census::number(marker),path,census::number(value),unsigned(bool(off)),
                     census::number(off ? incoming_key.position : 0),off.value_or(0));
        return;
    }
    std::fprintf(stderr,"[material-owner] kind=bind marker=%llu ee=%llu path=%u tex0=%016llx owner=aot pos=%llu off=%zu id=%u desc=%x"
        " pc=%x ra=%x word=%x generation=%llu ready_ee=%llu backing=%x ready_caller=%x saved=%x,%x,%x,%x,%x,%x\n",
        census::number(marker),census::number(w->ee),path,census::number(value),
        census::number(incoming_key.position),*off,image(w->descriptor),w->descriptor,
        w->pc,w->ra,w->address,census::number(w->lease.generation),census::number(w->lease.ready_ee),w->lease.backing,w->lease.caller,
        w->saved[0],w->saved[1],w->saved[2],w->saved[3],w->saved[4],w->saved[5]);
}
} // namespace ps2::at1_late_material_owner
