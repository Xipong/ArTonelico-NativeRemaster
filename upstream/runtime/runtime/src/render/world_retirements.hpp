#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include "at1_scene_source.hpp"

namespace ps2::renderer {

// Only adjacent releases in the same acquired FIFO prefix can
// share a traversal. The bounding interval is a rejection test, not a
// merged allocation: holes, overlapping frees and authored times matter.
struct WorldRetirements {
    struct Range {
        std::uint32_t begin,bytes;
        scene_source::VisualTime retired;
        bool contains(std::uint32_t address) const noexcept {
            return address>=begin && address-begin<bytes;
        }
    };
    static constexpr unsigned capacity=32;
    WorldRetirements()=default;
    WorldRetirements(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime time={}) {
        append(begin,bytes,time);
    }
    bool append(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime time) noexcept {
        if(count==items.size())return false;
        items[count++]={begin,bytes,time};
        first=std::min(first,begin);
        end=std::max(end,std::uint64_t(begin)+bytes);
        return true;
    }
    std::span<const Range> ranges() const noexcept {return {items.data(),count};}
    bool covers(std::uint32_t address) const noexcept {
        return address>=first && std::uint64_t(address)<end;
    }
private:
    std::array<Range,capacity> items{};
    unsigned count{};
    std::uint32_t first{UINT32_MAX};
    std::uint64_t end{};
};

// Resource caches and idle pools only ask whether an address died, often
// thousands of times per batch. Build one union for those lookups; never
// use it to deliver authored times, which still come from the FIFO ranges.
class WorldRetirementLookup {
public:
    explicit WorldRetirementLookup(const WorldRetirements &batch) noexcept : batch(batch) {
        const auto ranges=batch.ranges();
        if(ranges.size()<=4)return; // avoid sorting and indexing small releases
        indexed=true;
        for(const auto &range:ranges) {
            if(range.bytes)intervals[size++]={range.begin,std::uint64_t(range.begin)+range.bytes};
        }
        // Unreachable addresses beyond the guest's 32-bit address space
        // still need wide ends so a range at UINT32_MAX doesn't wrap.
        std::sort(intervals.begin(),intervals.begin()+size,
                  [](const Interval &a,const Interval &b){return a.begin<b.begin;});
        unsigned merged{};
        for(unsigned i=0;i<size;++i) {
            const auto part=intervals[i];
            if(merged && part.begin<=intervals[merged-1].end)
                intervals[merged-1].end=std::max(intervals[merged-1].end,part.end);
            else intervals[merged++]=part;
        }
        size=merged;
    }
    WorldRetirementLookup(WorldRetirements &&)=delete;
    const WorldRetirements &ordered() const noexcept {return batch;}
    bool contains(std::uint32_t address) const noexcept {
        if(!batch.covers(address))return false;
        if(!indexed) {
            for(const auto &range:batch.ranges())if(range.contains(address))return true;
            return false;
        }
        const auto first=intervals.begin();
        const auto after=std::upper_bound(first,first+size,address,
            [](std::uint32_t value,const Interval &part){return value<part.begin;});
        return after!=first && address<(after-1)->end;
    }

private:
    struct Interval { std::uint32_t begin; std::uint64_t end; };
    const WorldRetirements &batch;
    std::array<Interval,WorldRetirements::capacity> intervals;
    unsigned size{};
    bool indexed{};
};

} // namespace ps2::renderer
