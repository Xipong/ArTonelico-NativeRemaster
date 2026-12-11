#pragma once

#include "cpu.hpp"
#include "projected_ram.hpp"
#include "scene_registry_revision.hpp"

#include <cstdint>
#include <cstring>
#include <cassert>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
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
struct Write {
    std::uint32_t at;
    std::size_t bytes;
    std::function<void(std::uint8_t *)> complete;
    std::shared_ptr<const DeviceRamBytes> projection;
};
inline std::atomic<bool> pending{false};
// Every record enters and leaves the same EE FIFO. An owner's completion
// fence can name the exact prefix without putting an ID in each tile write.
inline thread_local std::uint64_t issued{}, completed{};

// Most EE loads are far from a deferred framebuffer. Keep a conservative
// owner-local interval until the queue drains so unrelated reads don't walk
// every tile span, and partial observations need no extra queue traversal.
struct Bounds {
    std::uint32_t first=kRamSize,end{};
    void include(const Write &write) noexcept {
        const auto stop=write.at+static_cast<std::uint32_t>(write.bytes);
        if(write.at<first)first=write.at;
        if(stop>end)end=stop;
    }
    bool intersects(std::uint32_t at,std::size_t bytes) const noexcept {
        return bytes && at<end && (at>=first || bytes>first-at);
    }
};
// Keep the receipts and their interval bounds together. Only the publishing
// thread has a pointer while they are live. Ordinary accesses need neither
// a TLS initializer for the containers nor a search through their contents.
struct Owner {
    struct Gap {
        std::uint32_t first{},end{};
        bool contains(std::uint32_t at,std::uint32_t stop) const noexcept {
            return first<=at && stop<=end;
        }
    };
    // A conservative envelope for both kinds of writes, followed by two
    // exact CPU-owned gaps. Accesses outside the envelope never inspect
    // either container, and alternating stack/heap gaps need no search.
    std::uint32_t first_pending=kRamSize,end_pending{};
    Gap cpu_gap[2]{};
    Bounds callback_bounds;
    ProjectedRam projected;
    std::deque<Write> writes;
};
inline constinit thread_local Owner *active{};

[[noreturn,gnu::noinline]] inline void wrong_owner() {
    throw std::logic_error("guest RAM publication or observation crossed its EE owner");
}
inline Owner *current() {
    auto *owner=active;
    if(!owner && pending.load(std::memory_order_acquire)) [[unlikely]] wrong_owner();
    return owner;
}
inline Owner &for_publication() {
    if(auto *owner=current())return *owner;
    static thread_local Owner storage;
    return storage;
}
inline void refresh_pending(Owner &owner) {
    owner.first_pending=std::min(owner.callback_bounds.first,owner.projected.first_pending(kRamSize));
    owner.end_pending=std::max(owner.callback_bounds.end,owner.projected.end_pending());
    // A newly published or relocated write can occupy either cached gap.
    // Retiring only part of the callback FIFO cannot invalidate a gap.
    owner.cpu_gap[0]={};
    owner.cpu_gap[1]={};
    active=owner.writes.empty() && owner.projected.empty() ? nullptr : &owner;
    pending.store(active!=nullptr,std::memory_order_release);
}

inline void materialize(Owner &owner,std::size_t count) {
    while(count--) {
        auto &write=owner.writes.front();
        write.complete(g_ram+write.at);
        owner.writes.pop_front();
        ++completed;
    }
    if(owner.writes.empty()) {
        owner.callback_bounds={};
        refresh_pending(owner);
    }
}
inline void observe_callbacks(Owner &owner,std::uint32_t at,std::size_t bytes) {
    if(!owner.callback_bounds.intersects(at,bytes))return;
    const auto end=std::uint64_t(at)+std::min(bytes,std::size_t(kRamSize-at));
    std::size_t through=0,index=0;
    for(const auto &write:owner.writes) {
        ++index;
        if(write.at<end && at<std::uint64_t(write.at)+write.bytes)through=index;
    }
    // Complete the ordered prefix, not later unrelated writes. Metadata
    // publication by a completed capture follows exactly the same order.
    if(through)materialize(owner,through);
}
[[gnu::noinline]] inline void resolve(Owner &owner,std::uint32_t at,std::uint32_t end,bool overwrite) {
    observe_callbacks(owner,at,end-at);
    if(!owner.projected.intersects(at,end))return;
    if(overwrite)owner.projected.replace(at,end);
    else owner.projected.observe(at,end,g_ram);
    refresh_pending(owner);
}
// Intersect the device's exact free interval with the callback FIFO's
// free interval. A callback scan on a miss proves the entire gap, not just
// the current access. Never skip an actual overlapping callback or alter
// the ordered prefix that resolve() must complete.
inline bool remember_cpu_gap(Owner &owner,std::uint32_t at,std::uint32_t end) {
    auto [first,stop]=owner.projected.cpu_gap(at,kRamSize);
    if(stop<end)return false;
    const auto &bounds=owner.callback_bounds;
    if(at<bounds.first)stop=std::min(stop,bounds.first);
    else if(at>=bounds.end)first=std::max(first,bounds.end);
    else for(const auto &write:owner.writes) {
        const auto write_end=write.at+static_cast<std::uint32_t>(write.bytes);
        if(write_end<=at)first=std::max(first,write_end);
        else if(write.at>=end)stop=std::min(stop,write.at);
        else return false;
    }
    if(stop<end)return false;
    owner.cpu_gap[1]=owner.cpu_gap[0];
    owner.cpu_gap[0]={first,stop};
    return true;
}
// Keep miss handling out of the hot function, including its register saves.
[[gnu::noinline]] inline void resolve_or_cache(Owner &owner,std::uint32_t at,std::uint32_t end,bool overwrite) {
    if(!remember_cpu_gap(owner,at,end))resolve(owner,at,end,overwrite);
}
[[gnu::noinline]] inline void access(std::uint32_t at,std::size_t bytes,bool overwrite) {
    if(!bytes || at>=kRamSize)return;
    auto *owner=current();
    if(!owner)return;
    const auto end=at+static_cast<std::uint32_t>(std::min(bytes,std::size_t(kRamSize-at)));
    if(at>=owner->end_pending || end<=owner->first_pending ||
       owner->cpu_gap[0].contains(at,end) || owner->cpu_gap[1].contains(at,end))return;
    resolve_or_cache(*owner,at,end,overwrite);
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
    observe_callbacks(owner,at,bytes);
    owner.projected.replace(at,at+static_cast<std::uint32_t>(bytes),std::move(source));
    refresh_pending(owner);
    scene_registry_revision::written_ram(at,static_cast<unsigned>(bytes));
}
// Only the author that published the write can retire its metadata fence.
// RAM readers still observe by address since later writes may alias it.
inline void ram_observe_through(std::uint64_t frontier) {
    using namespace deferred_ram;
    if(frontier<=completed)return;
    auto *owner=current();
    if(frontier>issued || !owner || frontier-completed>owner->writes.size())
        throw std::logic_error("guest RAM completion fence crossed its EE owner");
    materialize(*owner,static_cast<std::size_t>(frontier-completed));
}
inline void ram_observe_all() {ram_observe(0,kRamSize);}
// A full state replacement can fail before writing any bytes. Keep the
// device-owned values until the reader commits the complete RAM image.
template<class Write>
inline void replace_ram_image(Write write) {
    if(auto *owner=deferred_ram::current())deferred_ram::observe_callbacks(*owner,0,kRamSize);
    write(g_ram,kRamSize);
    if(auto *owner=deferred_ram::current()) {
        owner->projected={};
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
    const bool callbacks=owner->callback_bounds.intersects(at,bytes);
    if (!callbacks && !owner->projected.intersects(at,end)) return {};
    OwnedRamSnapshot snapshot;
    // Each byte belongs to its last logical writer. Disjoint visible parts
    // bound retained receipts by the requested extent even after arbitrarily
    // many revisions of the same tile.
    if(callbacks) {
        std::map<std::uint32_t,std::uint32_t> gaps{{at,end}};
        for (auto it=owner->writes.rbegin();it!=owner->writes.rend();++it) {
            const auto &write=*it;
            const auto stop=write.at+static_cast<std::uint32_t>(write.bytes);
            if (write.at>=end || stop<=at) continue;
            if (!write.projection) {
                observe_callbacks(*owner,at,bytes);
                return snapshot_deferred_ram_region(at,bytes);
            }
            auto gap=gaps.lower_bound(write.at);
            if (gap!=gaps.begin() && std::prev(gap)->second>write.at) --gap;
            while (gap!=gaps.end() && gap->first<stop) {
                const auto lo=std::max(gap->first,write.at), hi=std::min(gap->second,stop);
                const auto gap_end=gap->second;
                snapshot.parts_.push_back({write.projection,write.bytes,lo-write.at,lo-at,hi-lo});
                if (gap->first<lo) { gap->second=lo; ++gap; }
                else gap=gaps.erase(gap);
                if (hi<gap_end) gaps.emplace_hint(gap,hi,gap_end);
            }
        }
    }
    // Ordered callbacks and independently owned projections never overlap:
    // publishing either retires an earlier overlap of the other kind.
    owner->projected.visit(at,end,[&](auto lo,auto stop,const auto &source,auto extent,auto offset) {
        snapshot.parts_.push_back({source,extent,offset,lo-at,stop-lo});
    });
    if (snapshot.parts_.empty()) return {};
    if(callbacks)std::sort(snapshot.parts_.begin(),snapshot.parts_.end(),[](const auto &a,const auto &b) {
        return a.destination<b.destination;
    });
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
        limit=owner->projected.prefix(at,at+static_cast<std::uint32_t>(limit));
        if(owner->callback_bounds.intersects(at,limit)) {
            for(const auto &write:owner->writes) {
                if(std::uint64_t(write.at)+write.bytes<=at)continue;
                if(write.at<=at)return {};
                limit=std::min(limit,std::size_t(write.at-at));
            }
        }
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
template<class Complete>
inline std::uint64_t defer_ram_write(std::uint32_t at,std::size_t bytes,Complete complete,
                                     std::shared_ptr<const DeviceRamBytes> projection = {}) {
    if(!bytes || at>=kRamSize || bytes>kRamSize-at)
        throw std::invalid_argument("invalid deferred guest RAM write");
    auto &owner=deferred_ram::for_publication();
    // An arbitrary callback may inspect the destination passed to it.
    if(!owner.projected.empty()) {
        owner.projected.observe(at,at+static_cast<std::uint32_t>(bytes),g_ram);
        deferred_ram::refresh_pending(owner);
    }
    if(deferred_ram::issued==UINT64_MAX)throw std::overflow_error("guest RAM write sequence exhausted");
    owner.writes.push_back({at,bytes,std::move(complete),std::move(projection)});
    const auto frontier=++deferred_ram::issued;
    owner.callback_bounds.include(owner.writes.back());
    // The logical write invalidates source proofs now, not at a later host
    // fence. Its materializer only fills the owned bytes, without notifying
    // again or acquiring another raw RAM borrow.
    deferred_ram::refresh_pending(owner);
    scene_registry_revision::written_ram(at,static_cast<unsigned>(bytes));
    return frontier;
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
        observe_callbacks(*owner,from,bytes);
        observe_callbacks(*owner,to,bytes);
        // A CPU-only memmove does not change device ownership. Preserve
        // the cached gaps and avoid constructing a projection copy plan.
        if(owner->projected.intersects(from,from+bytes) ||
           owner->projected.intersects(to,to+bytes)) {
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
            gaps=owner->projected.copy_range(to,from,bytes,freeze_source);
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


