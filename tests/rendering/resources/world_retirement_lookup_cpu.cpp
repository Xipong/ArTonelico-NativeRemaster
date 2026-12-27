#include "world_retirement_pages.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vector>

using ps2::renderer::WorldRetirements;
using ps2::renderer::WorldRetirementLookup;

bool original_contains(const WorldRetirements &batch,std::uint32_t address) {
    if(batch.covers(address))
        for(const auto &range:batch.ranges())if(range.contains(address))return true;
    return false;
}

std::uint32_t next(std::uint32_t &seed) {
    seed=1664525u*seed+1013904223u;
    return seed;
}

void parity() {
    std::uint32_t seed=1234567;
    for(unsigned size=0;size<=WorldRetirements::capacity;++size) {
        for(unsigned iteration=0;iteration<96;++iteration) {
            WorldRetirements batch;
            std::vector<std::pair<std::uint32_t,std::uint32_t>> expected;
            for(unsigned i=0;i<size;++i) {
                const auto base=i%3==0 ? UINT32_MAX-255u : 0u;
                const auto begin=base+(next(seed)>>24);
                const auto bytes=(next(seed)>>24)%24;
                expected.emplace_back(begin,bytes);
                assert(batch.append(begin,bytes,{i+1,100-i}));
            }
            if(size==WorldRetirements::capacity)assert(!batch.append(24,16,{}));
            const WorldRetirementLookup lookup(batch);
            assert(batch.ranges().size()==size);
            for(unsigned i=0;i<size;++i) {
                assert(batch.ranges()[i].begin==expected[i].first && batch.ranges()[i].bytes==expected[i].second);
                assert(batch.ranges()[i].retired.epoch==i+1);
                assert(batch.ranges()[i].retired.time_ns==100-i);
            }
            for(std::uint32_t j=0;j<320;++j)
                for(auto address:{j,UINT32_MAX-j,next(seed)})
                    assert(lookup.contains(address)==std::any_of(expected.begin(),expected.end(),[address](auto range){
                        return address>=range.first && std::uint64_t(address)<std::uint64_t(range.first)+range.second;
                    }));
        }
    }

    WorldRetirements batch;
    assert(batch.append(30,8,{1,21}));
    assert(batch.append(12,2,{2,24}));
    assert(batch.append(38,7,{1,19}));
    assert(batch.append(0,0,{1,5}));
    assert(batch.append(UINT32_MAX-1,4,{2,25}));
    assert(batch.append(12,1,{1,23}));
    const WorldRetirementLookup lookup(batch);
    assert(!lookup.contains(0) && !lookup.contains(11) && lookup.contains(12));
    assert(!lookup.contains(14) && !lookup.contains(29) && lookup.contains(30));
    assert(lookup.contains(38) && lookup.contains(44) && !lookup.contains(45));
    assert(lookup.contains(UINT32_MAX-1) && lookup.contains(UINT32_MAX));
    std::puts("PASS retirement lookup parity");
}

// Compare every negative page proof against the exact admitted addresses.
// This includes wrapped low words, aliases, large ranges and stale marks.
void page_filter_parity() {
    std::uint32_t seed=0x6ab8a7u;
    for(unsigned iteration=0;iteration<256;++iteration) {
        ps2::renderer::WorldRetirementPages pages;
        std::array<std::uint32_t,64> addresses{};
        for(auto &address:addresses) {address=next(seed);pages.mark(address);}
        addresses[0]=UINT32_MAX;pages.mark(addresses[0]);
        addresses[1]=0;pages.mark(addresses[1]);
        for(unsigned batch_no=0;batch_no<256;++batch_no) {
            WorldRetirements batch;
            const unsigned size=1+(next(seed)>>27);
            for(unsigned i=0;i<size;++i) {
                const auto a=addresses[(next(seed)>>26)];
                const auto start=i%3==0 ? a-(next(seed)&4095u) : next(seed);
                const auto bytes=(next(seed)&511u)*(i%5==0 ? 4096u : 1u);
                assert(batch.append(start,bytes,{1,i}));
            }
            const WorldRetirementLookup lookup(batch);
            if(!pages.may_touch(lookup))for(auto a:addresses)assert(!lookup.contains(a));
        }
        pages.clear();
        const WorldRetirements single{addresses[2],1};
        assert(!pages.may_touch(WorldRetirementLookup{single}));
    }
}

// Optional microbenchmark; no wall-clock threshold in CI. Include index
// construction in each batch, and alternate the order to limit warmup bias.
template<bool indexed>
auto measure(unsigned size,bool dense) {
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    std::uint32_t seed=713;
    unsigned checksum{};
    for(unsigned i=0;i<2800;++i) {
        WorldRetirements batch;
        for(unsigned j=0;j<size;++j) {
            const unsigned slot=(j*31u+i)%size; // intentionally not ordered
            assert(batch.append((slot+1)*128u,dense ? 128u : 16u,{1,j}));
        }
        const unsigned width=(size+2u)*128u;
        if constexpr(indexed) {
            const WorldRetirementLookup lookup(batch);
            for(unsigned j=0;j<4096;++j)checksum+=lookup.contains((next(seed)>>12)%width);
        } else {
            for(unsigned j=0;j<4096;++j)checksum+=original_contains(batch,(next(seed)>>12)%width);
        }
    }
    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    return std::pair{ms,checksum};
}

int main(int argc,char **argv) {
    parity();
    page_filter_parity();
    if(argc!=2 || std::string_view(argv[1])!="--bench")return 0;
    for(unsigned size:{1u,4u,8u,16u,32u})for(bool dense:{false,true}) {
        for(unsigned order=0;order<4;++order) {
            std::pair<double,unsigned> previous,current;
            if(order%2==0) { previous=measure<false>(size,dense);current=measure<true>(size,dense); }
            else { current=measure<true>(size,dense);previous=measure<false>(size,dense); }
            assert(previous.second==current.second);
            std::printf("%2u %-6s %.3f %.3f checksum=%u\n",size,dense?"dense":"sparse",
                previous.first,current.first,current.second);
        }
    }
}
