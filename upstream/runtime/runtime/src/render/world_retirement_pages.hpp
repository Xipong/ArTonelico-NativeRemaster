#pragma once
#include "world_retirements.hpp"

namespace ps2::renderer {

// A bounded rejection proof over the low-word address pages admitted to an
// owner. Aliases, stale pages and large releases always use exact retirement.
// Callers decide when their entire owner domain can safely reset coverage.
class WorldRetirementPages {
    static constexpr unsigned page_shift=12;
    static constexpr unsigned page_slots=8192; // fold at 32 MiB
    std::array<std::uint64_t,page_slots/64> pages{};
public:
    void clear() noexcept {pages.fill(0);}
    void mark(std::uint32_t address) noexcept {
        const auto page=(address>>page_shift)%page_slots;
        pages[page/64]|=std::uint64_t(1)<<(page%64);
    }
    bool may_touch(const WorldRetirementLookup &lookup) const noexcept {
        for(const auto &range:lookup.ordered().ranges()) {
            if(!range.bytes)continue;
            const auto first=range.begin>>page_shift;
            const auto end=std::min(std::uint64_t(range.begin)+range.bytes,std::uint64_t{1}<<32);
            const auto last=std::uint32_t((end-1)>>page_shift);
            // Up to 64 pages occupy at most two words. Fold only the
            // indices so crossing the 32 MiB boundary checks both ends.
            if(last-first>=64)return true;
            const auto lo=UINT64_MAX<<(first%64);
            const auto hi=UINT64_MAX>>(63-last%64);
            const auto head=pages[first/64%pages.size()]&lo;
            if(first/64==last/64) {
                if(head&hi)return true;
            } else if(head || (pages[last/64%pages.size()]&hi))return true;
        }
        return false;
    }
};

} // namespace ps2::renderer
