#pragma once

#include "cpu.hpp"
#include "projected_ram.hpp"
#include "scene_registry_revision.hpp"

#include <cstdint>
#include <cstring>
#include <cassert>
#include <atomic>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace ps2 {

inline constexpr std::uint32_t kRamSize = ram_address::kSize;
inline constexpr std::uint32_t kScratchpadBase = 0x70000000u;
inline constexpr std::uint32_t kScratchpadSize = 16u << 10;

extern std::uint8_t g_ram[];
extern std::uint8_t g_spr[];
// RAM belongs to the EE owner, including a device-produced write that has
// logically completed but has not yet been observed by a CPU reader. A
// pending writer owns its inputs; only EE may materialize its bytes.
// Direct/raw borrows are conservative whole-image observations. Code that
// knows its accessed interval uses ram_access_range instead.
namespace deferred_ram {
inline std::atomic<bool> pending{false};

// Only the EE owner has a pointer while device values are live.
inline constinit thread_local ProjectedRam *active{};

[[noreturn,gnu::noinline]] inline void wrong_owner() {
    throw std::logic_error("guest RAM publication or observation crossed its EE owner");
}
inline ProjectedRam *current() {
    auto *owner=active;
    if(!owner && pending.load(std::memory_order_acquire)) [[unlikely]] wrong_owner();
    return owner;
}
inline ProjectedRam &for_publication() {
    if(auto *owner=current())return *owner;
    static thread_local ProjectedRam storage;
    return storage;
}
inline void refresh_pending(ProjectedRam &owner) {
    auto *next=owner.empty() ? nullptr : &owner;
    if(active==next)return;
    active=next;
    pending.store(active!=nullptr,std::memory_order_release);
}

// Keep the interval search and any required device work off the hot path.
[[gnu::noinline]] inline void resolve(ProjectedRam &owner,std::uint32_t at,std::uint32_t end,bool overwrite) {
    if(overwrite)owner.replace(at,end);
    else owner.observe(at,end,g_ram);
    refresh_pending(owner);
}
[[gnu::noinline]] inline void access(std::uint32_t at,std::size_t bytes,bool overwrite) {
    if(!bytes || at>=kRamSize)return;
    auto *owner=current();
    if(!owner)return;
    const auto end=at+static_cast<std::uint32_t>(std::min(bytes,std::size_t(kRamSize-at)));
    if(owner->intersects(at,end))resolve(*owner,at,end,overwrite);
}
}

inline const void *ram_identity() noexcept {return g_ram;}
inline void ram_observe(std::uint32_t at,std::size_t bytes) {
    if(deferred_ram::pending.load(std::memory_order_relaxed)) [[unlikely]]
        deferred_ram::access(at,bytes,false);
}
inline void ram_overwrite(std::uint32_t at,std::size_t bytes) {
    if(deferred_ram::pending.load(std::memory_order_relaxed)) [[unlikely]]
        deferred_ram::access(at,bytes,true);
}
inline void publish_device_ram(std::uint32_t at,std::size_t bytes,std::shared_ptr<const DeviceRamBytes> source) {
    if(!source || !bytes || at>=kRamSize || bytes>kRamSize-at)
        throw std::invalid_argument("invalid device RAM value");
    using namespace deferred_ram;
    auto &owner=for_publication();
    owner.replace(at,at+static_cast<std::uint32_t>(bytes),std::move(source));
    refresh_pending(owner);
    scene_registry_revision::written_ram(at,static_cast<unsigned>(bytes));
}
inline void ram_observe_all() {ram_observe(0,kRamSize);}
// A full state replacement can fail before writing any bytes. Keep the
// device-owned values until the reader commits the complete RAM image.
template<class Write>
inline void replace_ram_image(Write write) {
    auto *owner=deferred_ram::current();
    write(g_ram,kRamSize);
    if(owner) {
        *owner={};
        deferred_ram::refresh_pending(*owner);
    }
}
inline std::uint8_t *ram_access_all() {
    ram_observe_all();
    return g_ram;
}
inline std::uint8_t *ram_access_range(std::uint32_t at,std::size_t bytes) {
    ram_observe(at,bytes);
    return g_ram+at;
}

// Capture the logical bytes at this EE turn. Only retained device sources
// and an owned copy of the selected RAM region may cross to the consumer.
inline std::optional<OwnedRamSnapshot> snapshot_deferred_ram_region(std::uint32_t at,std::size_t bytes) {
    if (at > kRamSize || bytes > kRamSize-at) throw std::out_of_range("invalid guest RAM snapshot");
    if (!bytes || !deferred_ram::pending.load(std::memory_order_acquire)) return {};
    using namespace deferred_ram;
    auto *owner=current();
    if(!owner)return {};
    const auto end=at+static_cast<std::uint32_t>(bytes);
    if(!owner->intersects(at,end))return {};
    // ProjectedRam visits only the surviving parts in ascending address order.
    OwnedRamSnapshot snapshot;
    owner->visit(at,end,[&](auto lo,auto stop,const auto &source,auto extent,auto offset) {
        snapshot.parts_.push_back({source,extent,offset,lo-at,stop-lo});
    });
    if (snapshot.parts_.empty()) return {};
    snapshot.capture_cpu({g_ram+at,bytes});
    return snapshot;
}
// A speculative scan may end before the first deferred device write.
// Only the EE owner may borrow these bytes while a logical write is pending.
inline std::span<const std::uint8_t> ram_uncontended_span(std::uint32_t at,std::size_t limit) {
    if(at>=kRamSize || !limit)return {};
    limit=std::min(limit,std::size_t(kRamSize-at));
    if(deferred_ram::pending.load(std::memory_order_acquire)) [[unlikely]] {
        auto *owner=deferred_ram::current();
        if(!owner)return {g_ram+at,limit};
        limit=owner->prefix(at,at+static_cast<std::uint32_t>(limit));
    }
    return {g_ram+at,limit};
}
// Read a bounded guest path without joining a device write after its NUL.
inline std::string_view ram_c_string(std::uint32_t at,std::size_t limit) {
    if(at>=kRamSize || !limit)return {};
    limit=std::min(limit,std::size_t(kRamSize-at));
    const auto *start=reinterpret_cast<const char *>(g_ram+at);
    std::size_t scanned=0;
    while(scanned<limit) {
        const auto here=at+static_cast<std::uint32_t>(scanned);
        const auto span=ram_uncontended_span(here,limit-scanned);
        if(span.empty()) {
            // The next byte is a real observation. Later overlapping writes
            // can still change the suffix, so rescan its boundaries afterward.
            if(!*ram_access_range(here,1))return {start,scanned};
            ++scanned;
        } else {
            if(const auto *nul=static_cast<const char *>(std::memchr(span.data(),0,span.size())))
                return {start,nul};
            scanned+=span.size();
        }
    }
    return {};
}
// Authenticate a bounded source span without observing unrelated pending
// device writes. This is the original byte-order FNV-1a used by source proofs.
inline std::uint32_t ram_source_hash(std::uint32_t at,std::size_t bytes) {
    assert(at <= kRamSize && bytes <= kRamSize-at);
    const auto *source=ram_access_range(at,bytes);
    std::uint32_t hash=2166136261u;
    for(std::size_t i=0;i<bytes;++i)hash=(hash^source[i])*16777619u;
    return hash;
}
inline void ram_observe_pointer(const void *p,std::size_t bytes,bool overwrite=false) {
    if(!deferred_ram::pending.load(std::memory_order_relaxed))return;
    const auto address=reinterpret_cast<std::uintptr_t>(p);
    const auto base=reinterpret_cast<std::uintptr_t>(g_ram);
    if(address>=base && address-base<kRamSize)
        deferred_ram::access(static_cast<std::uint32_t>(address-base),bytes,overwrite);
}
#define PS2_RAM ram_access_all()
#define PS2_SPR g_spr

std::uint8_t slow_ld8(std::uint32_t a);
std::uint16_t slow_ld16(std::uint32_t a);
std::uint32_t slow_ld32(std::uint32_t a);
std::uint64_t slow_ld64(std::uint32_t a);
void slow_ld128(std::uint32_t a, Reg128 &out);
void slow_st8(std::uint32_t a, std::uint8_t v);
void slow_st16(std::uint32_t a, std::uint16_t v);
void slow_st32(std::uint32_t a, std::uint32_t v);
void slow_st64(std::uint32_t a, std::uint64_t v);
void slow_st128(std::uint32_t a, const Reg128 &v);

namespace ram_detail {
template <typename T>
inline T *fast_unchecked(std::uint32_t a) {
    if (a < kRamSize) [[likely]] return reinterpret_cast<T *>(g_ram+a);
    if ((a >> 14) == (kScratchpadBase >> 14)) {
        const auto offset=a & (kScratchpadSize - 1);
        return reinterpret_cast<T *>(g_spr+offset);
    }
    return nullptr;
}

template <typename T>
inline T load_unchecked(const void *p) {
    T v;
    std::memcpy(&v,p,sizeof v);
    return v;
}
template <typename T>
inline void store_unchecked(void *p,T v) {std::memcpy(p,&v,sizeof v);}
} // namespace ram_detail

template <typename T>
inline T *fast(std::uint32_t a,std::size_t bytes=sizeof(T)) {
    if(a<kRamSize)ram_observe(a,bytes);
    return ram_detail::fast_unchecked<T>(a);
}
template <typename T>
inline T load(const void *p) {
    ram_observe_pointer(p,sizeof(T));
    return ram_detail::load_unchecked<T>(p);
}
template <typename T>
inline void store(void *p,T v) {
    ram_observe_pointer(p,sizeof(T),true);
    ram_detail::store_unchecked(p,v);
}

// EE memory-to-memory transfers preserve logical byte ownership. A later
// read of either bank observes its own version, including after overlap.
inline void move_ram(std::uint32_t to,std::uint32_t from,std::uint32_t bytes) {
    assert(to<=kRamSize && from<=kRamSize && bytes<=kRamSize-std::max(to,from));
    if(!bytes)return;
    std::optional<ProjectedRam::CpuGaps> gaps;
    using namespace deferred_ram;
    if(auto *owner=current()) {
        // A CPU-only memmove does not change device ownership. Preserve
        // the cached gaps and avoid constructing a projection copy plan.
        if(owner->intersects(from,from+bytes) ||
           owner->intersects(to,to+bytes)) {
            // Only a world write callback can read back a freshly published
            // destination before the CPU gaps are copied. The observer may
            // remain installed even when no destination page is watched.
            const std::uint8_t *freeze_source=nullptr;
            if(to!=from && to<from+bytes && from<to+bytes &&
               scene_source::world_write_observer.load(std::memory_order_relaxed)) {
                const auto last=(to+bytes-1)>>ram_write_pages::shift;
                for(auto page=to>>ram_write_pages::shift;page<=last;++page)
                    if(ram_write_pages::load(page)&ram_write_pages::world) {
                        freeze_source=g_ram+from;
                        break;
                    }
            }
            gaps=owner->copy_range(to,from,bytes,freeze_source);
            refresh_pending(*owner);
        }
    }
    scene_registry_revision::written_ram(to,bytes);
    if(!gaps)std::memmove(g_ram+to,g_ram+from,bytes);
    else if(gaps->frozen.empty()) {
        for(const auto &[offset,length]:gaps->spans)
            std::memmove(g_ram+to+offset,g_ram+from+offset,length);
    } else {
        const auto *p=gaps->frozen.data();
        for(const auto &[offset,length]:gaps->spans) {
            std::memcpy(g_ram+to+offset,p,length);
            p+=length;
        }
    }
}
// A producer keeps its original admission, clipping, scheduling and completion
// policy. Publish only the physical span it is actually about to write, after
// staging has succeeded and before any callback/ACK can consume the new bytes.
inline void copy_to_ram(std::uint32_t at, const void *data, std::size_t bytes) {
    assert(at <= kRamSize && bytes <= kRamSize - at);
    if (!bytes) return;
    const auto source=reinterpret_cast<std::uintptr_t>(data)-reinterpret_cast<std::uintptr_t>(g_ram);
    if(source<kRamSize && bytes<=kRamSize-source) {
        move_ram(at,static_cast<std::uint32_t>(source),static_cast<std::uint32_t>(bytes));
        return;
    }
    ram_observe_pointer(data,bytes);
    ram_overwrite(at,bytes);
    scene_registry_revision::written(at, static_cast<unsigned>(bytes));
    std::memcpy(g_ram + at, data, bytes);
}

inline void fill_ram(std::uint32_t at, int value, std::size_t bytes) {
    assert(at <= kRamSize && bytes <= kRamSize - at);
    if (!bytes) return;
    ram_overwrite(at,bytes);
    scene_registry_revision::written(at, static_cast<unsigned>(bytes));
    std::memset(g_ram + at, value, bytes);
}

template <typename T>
inline void store_ram(std::uint32_t at, T value) { copy_to_ram(at, &value, sizeof value); }

// Native source proofs observe RAM writes; scratchpad is ordinary EE memory.
inline void note_ram_write(std::uint32_t a, unsigned bytes) {
    if (a < kRamSize) {
        ram_overwrite(a,bytes);
        scene_registry_revision::written_ram(a,bytes);
    }
}

inline std::uint8_t ld8(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a)) return *p;
    return slow_ld8(a);
}

inline std::uint16_t ld16(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a,2)) return ram_detail::load_unchecked<std::uint16_t>(p);
    return slow_ld16(a);
}

inline std::uint32_t ld32(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a,4)) return ram_detail::load_unchecked<std::uint32_t>(p);
    return slow_ld32(a);
}

inline std::uint64_t ld64(std::uint32_t a) {
    if (auto *p = fast<std::uint8_t>(a,8)) return ram_detail::load_unchecked<std::uint64_t>(p);
    return slow_ld64(a);
}

inline void ld128(std::uint32_t a, Reg128 &out) {
    if (auto *p = fast<std::uint8_t>(a,16)) { std::memcpy(&out, p, 16); return; }
    slow_ld128(a, out);
}

inline void st8(std::uint32_t a, std::uint8_t v) {
    note_ram_write(a, 1);
    if (auto *p = ram_detail::fast_unchecked<std::uint8_t>(a)) { *p = v; return; }
    slow_st8(a, v);
}

inline void st16(std::uint32_t a, std::uint16_t v) {
    note_ram_write(a, 2);
    if (auto *p = ram_detail::fast_unchecked<std::uint8_t>(a)) { ram_detail::store_unchecked(p,v); return; }
    slow_st16(a, v);
}

inline void st32(std::uint32_t a, std::uint32_t v) {
    note_ram_write(a, 4);
    if (auto *p = ram_detail::fast_unchecked<std::uint8_t>(a)) { ram_detail::store_unchecked(p,v); return; }
    slow_st32(a, v);
}

inline void st64(std::uint32_t a, std::uint64_t v) {
    note_ram_write(a, 8);
    if (auto *p = ram_detail::fast_unchecked<std::uint8_t>(a)) { ram_detail::store_unchecked(p,v); return; }
    slow_st64(a, v);
}

inline void st128(std::uint32_t a, const Reg128 &v) {
    note_ram_write(a, 16);
    if (auto *p = ram_detail::fast_unchecked<std::uint8_t>(a)) { std::memcpy(p, &v, 16); return; }
    slow_st128(a, v);
}

inline std::uint64_t mask_below(std::uint32_t bits) { return bits >= 64 ? ~0ull : (1ull << bits) - 1; }

inline void lwl(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    const std::uint32_t v = (mem << shift) | (rt.w[0] & static_cast<std::uint32_t>(mask_below(shift)));
    rt.sd[0] = static_cast<std::int32_t>(v);
}

inline void lwr(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    const std::uint32_t v = (mem >> shift) | (rt.w[0] & ~static_cast<std::uint32_t>(mask_below(32 - shift)));
    if (shift == 0) rt.sd[0] = static_cast<std::int32_t>(v);
    else rt.w[0] = v;
}

inline void ldl(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (7u - (a & 7u)) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    rt.d[0] = (mem << shift) | (rt.d[0] & mask_below(shift));
}

inline void ldr(Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 7u) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    rt.d[0] = (mem >> shift) | (rt.d[0] & ~mask_below(64 - shift));
}

inline void swl(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (3u - (a & 3u)) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    st32(a & ~3u, (rt.w[0] >> shift) | (mem & ~static_cast<std::uint32_t>(mask_below(32 - shift))));
}

inline void swr(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 3u) * 8u;
    const std::uint32_t mem = ld32(a & ~3u);
    st32(a & ~3u, (rt.w[0] << shift) | (mem & static_cast<std::uint32_t>(mask_below(shift))));
}

inline void sdl(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (7u - (a & 7u)) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    st64(a & ~7u, (rt.d[0] >> shift) | (mem & ~mask_below(64 - shift)));
}

inline void sdr(const Reg128 &rt, std::uint32_t a) {
    const std::uint32_t shift = (a & 7u) * 8u;
    const std::uint64_t mem = ld64(a & ~7u);
    st64(a & ~7u, (rt.d[0] << shift) | (mem & mask_below(shift)));
}

}


