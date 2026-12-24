#pragma once

#include "projected_ram.hpp"
#include "ram_watches.inl"

#ifdef AT1_LINKED_RAM
#define AT1_RAM_FUNCTION
#else
#define AT1_RAM_FUNCTION inline
#endif

namespace ps2 {
namespace deferred_ram {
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
[[gnu::noinline]] AT1_RAM_FUNCTION void access(std::uint32_t at,std::size_t bytes,bool overwrite) {
    if(auto *owner=active) [[likely]] {
        // Most observations are scalar CPU reads/writes. Reject a disjoint
        // access before calculating a clipped, size_t-length RAM range.
        // A start outside of RAM is disjoint even if its 32-bit end wraps:
        // ProjectedRam's last byte is always below kRamSize.
        if(bytes<=16) [[likely]] {
            const auto end=at+static_cast<std::uint32_t>(bytes);
            if(!owner->intersects(at,end) || !bytes)return;
            resolve(*owner,at,std::min(end,kRamSize),overwrite);
        } else if(at<kRamSize) {
            const auto end=at+static_cast<std::uint32_t>(std::min(bytes,std::size_t(kRamSize-at)));
            if(owner->intersects(at,end))resolve(*owner,at,end,overwrite);
        }
    } else if(bytes && at<kRamSize) (void)current(); // Retain foreign-owner validation.
}

AT1_RAM_FUNCTION void discard(ProjectedRam &owner) {
    owner={};
    refresh_pending(owner);
}
AT1_RAM_FUNCTION std::size_t prefix(ProjectedRam &owner,std::uint32_t at,std::uint32_t end) {
    return owner.prefix(at,end);
}
} // namespace deferred_ram

AT1_RAM_FUNCTION void publish_device_ram(std::uint32_t at,std::size_t bytes,std::shared_ptr<const DeviceRamBytes> source) {
    if(!source || !bytes || at>=kRamSize || bytes>kRamSize-at)
        throw std::invalid_argument("invalid device RAM value");
    using namespace deferred_ram;
    auto &owner=for_publication();
    owner.replace(at,at+static_cast<std::uint32_t>(bytes),std::move(source));
    refresh_pending(owner);
    scene_registry_revision::written_ram(at,static_cast<unsigned>(bytes));
}

// Capture the logical bytes at this EE turn. Only retained device sources
// and an owned copy of the selected RAM region may cross to the consumer.
AT1_RAM_FUNCTION std::optional<OwnedRamSnapshot> snapshot_deferred_ram_region(std::uint32_t at,std::size_t bytes) {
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

// EE memory-to-memory transfers preserve logical byte ownership. A later
// read of either bank observes its own version, including after overlap.
AT1_RAM_FUNCTION void move_ram(std::uint32_t to,std::uint32_t from,std::uint32_t bytes) {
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

} // namespace ps2

#undef AT1_RAM_FUNCTION
