#pragma once

#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <span>

namespace ps2::depth_buckets {

// The source visits 4096 ascending depth buckets and prepends each item.
// Sparse heads avoid both a comparison sort and a 4096-entry clear. Only
// occupied buckets are read; one scratch link per original ordinal is reused.
template<class Key,class Visit>
void prepend_order(std::span<std::uint32_t> links,Key key,Visit visit) {
    constexpr std::uint32_t end=UINT32_MAX;
    assert(links.size()<end);
    std::array<std::uint32_t,4096> heads;
    std::array<std::uint64_t,64> occupied{};
    std::uint64_t groups=0;
    for(std::uint32_t i=0;i<links.size();++i) {
        const auto depth=static_cast<unsigned>(key(i));
        assert(depth<4096);
        const auto group=depth>>6;
        const auto bit=std::uint64_t{1}<<(depth&63);
        auto &mask=occupied[group];
        links[i]=(mask&bit) ? heads[depth] : end;
        heads[depth]=i;
        mask|=bit;
        groups|=std::uint64_t{1}<<group;
    }
    while(groups) {
        const auto group=std::countr_zero(groups);
        groups&=groups-1;
        auto mask=occupied[group];
        while(mask) {
            const auto bit=std::countr_zero(mask);
            mask&=mask-1;
            for(auto i=heads[group*64+bit];i!=end;i=links[i])
                visit(i);
        }
    }
}

} // namespace ps2::depth_buckets
