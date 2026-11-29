#pragma once
// EE-owner-only provenance for native commands built in the 16 KiB scratchpad.
// These counters are host-only, never serialized. Render must receive owned
// command data at DMA copy time, not access this tracker or guest pointers.
#include <array>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace ps2::scratch_revision {
inline constexpr unsigned size = 16u << 10;
// Optional EE-owned deferred scratch data. The observer can materialize
// logical bytes before a raw read or overwrite. Keep it unset until the
// transport owns every refusal and serialization path.
using BeforeAccess = void (*)(unsigned,std::size_t) noexcept;
struct AccessOwner { const std::uint8_t *base; BeforeAccess read,write; };
inline std::atomic<const AccessOwner *> access_owner{};
inline void before_access(unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire)) owner->read(offset,bytes);
}
inline void before_access(const std::uint8_t *base,unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire); owner && owner->base==base)
        owner->read(offset,bytes);
}
inline void before_overwrite(unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire)) owner->write(offset,bytes);
}
struct Snapshot {
    unsigned offset = 0;
    std::uint64_t epoch = 0;
    std::array<std::uint64_t, 5> revisions{};
};
// The two halves of a REGLIST quadword can be written at different times.
// A HUD XYZ witness owns its 64-bit lane; the later UV in the other half must
// not revoke it. Existing whole-packet captions keep their quadword snapshots.
struct LaneSnapshot {
    unsigned offset = 0;
    std::uint64_t epoch = 0, revision = 0;
};
namespace detail {
inline std::array<std::uint64_t, size / 16> revisions{};
inline std::array<std::uint64_t, size / 8> lane_revisions{};
inline std::uint64_t epoch = 1;
inline bool exhausted = false;
}
// Never recycle a version. Saturation permanently disables provenance instead
// of risking an ABA match after wrap. Original guest stores remain unaffected.
inline void invalidate() noexcept {
    if (detail::epoch == std::numeric_limits<std::uint64_t>::max()) {
        detail::exhausted = true;
    } else {
        ++detail::epoch;
    }
}
// The deferred owner uses this only after it materializes the logical bytes.
inline void physical_write(unsigned offset, unsigned bytes) noexcept {
    if (!bytes || detail::exhausted) return;
    if (offset >= size || bytes > size - offset) {
        invalidate(); // invalid/wrapping ranges cannot retain any pending claim
        return;
    }
    const unsigned first = offset/8, last = (offset+bytes-1)/8;
    if (first/2 == last/2) [[likely]] {
        // The common aligned EE store touches one quadword and one or two lanes.
        if (++detail::revisions[first/2] && ++detail::lane_revisions[first] &&
            (first==last || ++detail::lane_revisions[last])) return;
    } else {
        bool current=true;
        for (unsigned q=first/2; q<=last/2 && current; ++q)
            current=++detail::revisions[q]!=0;
        for (unsigned lane=first; lane<=last && current; ++lane)
            current=++detail::lane_revisions[lane]!=0;
        if (current) return;
    }
    detail::exhausted=true;
    invalidate();
}
inline void written(unsigned offset,unsigned bytes) noexcept {
    before_overwrite(offset,bytes);
    physical_write(offset,bytes);
}
inline LaneSnapshot snapshot64(unsigned offset) noexcept {
    if (detail::exhausted || (offset&7u) || offset>size-8) return {};
    return {offset,detail::epoch,detail::lane_revisions[offset/8]};
}
inline bool matches64(const LaneSnapshot &s) noexcept {
    return !detail::exhausted && s.epoch && s.epoch==detail::epoch && !(s.offset&7u) &&
        s.offset<=size-8 && s.revision==detail::lane_revisions[s.offset/8];
}
// A whole contiguous packet needs one epoch; its lane counters already live
// contiguously in the tracker. Each lane still rejects byte-identical rewrites.
inline bool valid_lanes(unsigned offset,std::size_t count) noexcept {
    return !detail::exhausted && !(offset&7u) && offset<size && count && count<=(size-offset)/8;
}
inline std::uint64_t snapshot_lanes(unsigned offset,std::span<std::uint64_t> out) noexcept {
    if (!valid_lanes(offset,out.size())) return 0;
    std::memcpy(out.data(),detail::lane_revisions.data()+offset/8,out.size_bytes());
    return detail::epoch;
}
inline bool matches_lanes(unsigned offset,std::uint64_t epoch,std::span<const std::uint64_t> revisions) noexcept {
    return epoch && epoch==detail::epoch && valid_lanes(offset,revisions.size()) &&
        std::memcmp(revisions.data(),detail::lane_revisions.data()+offset/8,revisions.size_bytes())==0;
}
inline Snapshot snapshot80(unsigned offset) noexcept {
    Snapshot result{};
    if (detail::exhausted || (offset & 15u) || offset > size - 80) return result;
    result.offset = offset;
    result.epoch = detail::epoch;
    for (unsigned q = 0; q < 5; ++q) result.revisions[q] = detail::revisions[offset / 16 + q];
    return result;
}
inline bool matches(const Snapshot &snapshot) noexcept {
    if (detail::exhausted || !snapshot.epoch || snapshot.epoch != detail::epoch ||
        (snapshot.offset & 15u) || snapshot.offset > size - 80) return false;
    for (unsigned q = 0; q < 5; ++q)
        if (snapshot.revisions[q] != detail::revisions[snapshot.offset / 16 + q]) return false;
    return true;
}

// Range bookkeeping belongs to scratch memory. A producer supplies only its
// value-owned operation and write(raw); no allocation or virtual dispatch is
// needed on an EE/IOP/VIF read or store. Physical bits outside bytes are set,
// as are source lanes which the operation deliberately leaves untouched.
template<unsigned MaxBytes> struct DeferredRange {
    static constexpr unsigned max_bytes=MaxBytes;
    unsigned offset{}, length{};
    std::uint64_t epoch{};
    std::bitset<MaxBytes> physical{};
    bool detached{}, overwritten{};
    DeferredRange(unsigned at,unsigned bytes) : offset(at),length(bytes) {
        physical.set();
        for (unsigned i=0;i<std::min(bytes,MaxBytes);++i) physical.reset(i);
    }
    unsigned bytes() const noexcept { return length; }
    unsigned end() const noexcept { return offset+length; }
    bool current() const noexcept { return !detail::exhausted && epoch==detail::epoch && !detached && !overwritten; }
};

template<class Range,unsigned BankBytes,unsigned Slots> class DeferredRanges {
    static_assert(size%BankBytes==0 && Slots>0);
public:
    using Bank=std::array<std::optional<Range>,Slots>;
    std::array<Bank,size/BankBytes> banks;
    struct Complete {
        std::array<Range *,Slots> leases{};
        unsigned count{};
        explicit operator bool() const { return count!=0; }
        auto spans() const { return std::span(leases).first(count); }
    };
    template<class F> void intersect(unsigned offset,std::size_t bytes,F &&apply) noexcept {
        if (!bytes) return;
        offset%=size;
        const auto visit=[&](unsigned begin,unsigned end) {
            for (auto &bank:banks) for (auto &entry:bank)
                if (entry && begin<entry->end() && entry->offset<end)
                    apply(entry,std::max(begin,entry->offset)-entry->offset,
                          std::min(end,entry->end())-entry->offset);
        };
        if (bytes>=size) {visit(0,size);return;}
        const auto first=unsigned(std::min<std::size_t>(bytes,size-offset));
        visit(offset,offset+first);
        if (bytes>first) visit(0,unsigned(bytes-first));
    }
    template<class F> void read(std::uint8_t *base,unsigned offset,std::size_t bytes,F &&copied) noexcept {
        intersect(offset,bytes,[&](auto &entry,unsigned begin,unsigned end) {
            auto &range=*entry;
            auto first=begin;
            while (first<end && range.physical[first]) ++first;
            if (first==end) return;
            std::array<std::uint8_t,Range::max_bytes> raw;
            range.write(raw.data());
            unsigned count=0;
            for (auto i=first;i<end;++i) if (!range.physical[i]) {
                base[range.offset+i]=raw[i];range.physical.set(i);++count;
            }
            copied(range,count);
            // Materialization is not a second logical store/revision.
        });
    }
    void overwrite(unsigned offset,std::size_t bytes) noexcept {
        intersect(offset,bytes,[](auto &entry,unsigned begin,unsigned end) {
            entry->overwritten=true;
            for (auto i=begin;i<end;++i) entry->physical.set(i);
            if (entry->physical.all()) entry.reset();
        });
    }
    void invalidate() noexcept {
        for (auto &bank:banks) for (auto &entry:bank) if (entry) entry->detached=true;
    }
    template<class F> Range *reserve(std::uint8_t *base,Range range,F &&copied) noexcept {
        if (detail::exhausted || range.offset>=size || (range.offset&15u) || !range.bytes() ||
            range.bytes()>Range::max_bytes || range.bytes()>BankBytes-range.offset%BankBytes) return nullptr;
        auto &bank=banks[range.offset/BankBytes];
        auto slot=bank.end();
        for (auto it=bank.begin();it!=bank.end();++it) {
            if (!*it) {if(slot==bank.end())slot=it;continue;}
            const auto &old=**it;
            if (!old.current() && old.offset==range.offset && old.bytes()==range.bytes()) slot=it;
            else if (old.offset<range.end() && range.offset<old.end()) return nullptr;
        }
        if (slot==bank.end()) return nullptr;
        // Reusing an interval must preserve lanes not authored by its new
        // operation, including still-deferred bytes of a different producer.
        if (*slot) for (unsigned i=0;i<range.bytes();) {
            if (!range.physical[i]) {++i;continue;}
            const auto begin=i;
            while (i<range.bytes() && range.physical[i]) ++i;
            read(base,range.offset+begin,i-begin,copied);
        }
        for (unsigned i=0;i<range.bytes();) {
            if (range.physical[i]) {++i;continue;}
            const auto begin=i;
            while (i<range.bytes() && !range.physical[i]) ++i;
            physical_write(range.offset+begin,i-begin);
        }
        range.epoch=detail::epoch;
        return &slot->emplace(std::move(range));
    }
    Complete complete(unsigned offset,std::size_t bytes) noexcept {
        if (offset>=size || (offset&15u) || !bytes || (bytes&15u) || bytes>BankBytes-offset%BankBytes) return {};
        Complete found;
        for (auto &entry:banks[offset/BankBytes]) if (entry && entry->offset<offset+bytes && offset<entry->end()) {
            if (!entry->current() || entry->offset<offset || entry->end()>offset+bytes) return {};
            found.leases[found.count++]=&*entry;
        }
        std::sort(found.leases.begin(),found.leases.begin()+found.count,
                  [](const auto *a,const auto *b){return a->offset<b->offset;});
        return found;
    }
};
}
