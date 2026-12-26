#pragma once
#include "world_retirements.hpp"

namespace ps2::renderer {

// A bounded rejection proof over the low-word address pages admitted to an
// owner. Aliases, stale pages and large releases always use exact retirement.
// Callers decide when their entire owner domain can safely reset coverage.
class WorldRetirementPages {
    static constexpr unsigned page_slots=8192;
    std::array<std::uint64_t,page_slots/64> pages{};
public:
    void clear() noexcept {pages.fill(0);}
    void mark(std::uint32_t address) noexcept {
        const auto page=(address>>12)&(page_slots-1);
        pages[page/64]|=std::uint64_t(1)<<(page%64);
    }
    bool may_touch(const WorldRetirementLookup &lookup) const noexcept {
        for(const auto &range:lookup.ordered().ranges()) {
            if(!range.bytes)continue;
            const auto first=std::uint64_t(range.begin)>>12;
            const auto end=std::min(std::uint64_t(range.begin)+range.bytes,std::uint64_t(1)<<32);
            const auto last=(end-1)>>12;
            if(last-first>=64)return true;
            for(auto page=first;page<=last;++page) {
                const auto slot=page&(page_slots-1);
                if(pages[slot/64]&(std::uint64_t(1)<<(slot%64)))return true;
            }
        }
        return false;
    }
};

} // namespace ps2::renderer
