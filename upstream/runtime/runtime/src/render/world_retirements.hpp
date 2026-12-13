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
    bool contains(std::uint32_t address) const noexcept {
        if(covers(address))for(const auto &item:ranges())if(item.contains(address))return true;
        return false;
    }
private:
    std::array<Range,32> items{};
    unsigned count{};
    std::uint32_t first{UINT32_MAX};
    std::uint64_t end{};
};

} // namespace ps2::renderer
