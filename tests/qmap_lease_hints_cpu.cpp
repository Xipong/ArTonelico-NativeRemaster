#include "at1_atlas_dma.hpp"
#include <array>
#include <cassert>
#include <cstdint>

namespace atlas=ps2::atlas_dma;
using Owner=atlas::sprite_lifetimes::Owner;
using Lease=atlas::sprite_lifetimes::Lease;

// Original linear selection is the oracle for ownership and eviction order;
// the production hint can abbreviate only an exact live owner lookup.
template<bool Quad>
struct Linear {
    std::array<Lease,Quad ? 512 : 128> leases{};
    std::uint64_t epoch{};
    unsigned next{}, serial{};
    std::uint64_t bind(Owner o, std::uint64_t id) {
        if (epoch!=id) { epoch=id; leases={}; next=serial=0; }
        Lease *free=nullptr;
        for (auto &lease : leases) {
            if (lease.birth && lease.owner==o) return (id<<32)|lease.birth;
            if (lease.owner.slot==o.slot) {
                if constexpr (Quad) {
                    if (lease.birth) { free=&lease; break; }
                } else lease.birth=0;
            }
            if (!free && !lease.birth) free=&lease;
        }
        auto &lease=free ? *free : leases[next++%leases.size()];
        lease={o,++serial};
        return (id<<32)|lease.birth;
    }
    void written(unsigned start,unsigned end) {
        const auto overlaps=[&](unsigned at,unsigned n) { return start<at+n && end>at; };
        for (auto &lease : leases) {
            const auto &o=lease.owner;
            if (overlaps(o.slot,4)||overlaps(o.slot+32,1)||overlaps(o.slot+36,4)||
                (Quad&&(overlaps(o.descriptor,16)||overlaps(o.row,20)||overlaps(o.chart,4)))) lease.birth=0;
        }
    }
};

int main() {
    namespace sprites=atlas::sprite_lifetimes;
    namespace quads=atlas::quad_lifetimes;
    Linear<false> sprite;
    Linear<true> quad;
    std::uint32_t seed=0x77d155de;
    const auto random=[&] {return seed=seed*1664525u+1013904223u;};
    const auto make_owner=[](unsigned i) {
        return Owner{0x220000u+0x30u*i,0x340000u+0x10u*(i%7),
                     0x440000u+0x14u*(i%33),0x540000u+0x10u*i,0x610000u+4u*(i%9)};
    };
    std::uint64_t epoch=1;
    const auto bind=[&](Owner o) {
        assert(sprites::bind(o)==sprite.bind(o,epoch));
        assert(quads::bind(o)==quad.bind(o,epoch));
    };
    const auto written=[&](unsigned start,unsigned size) {
        sprites::written(start,start+size); sprite.written(start,start+size);
        quads::written(start,start+size); quad.written(start,start+size);
    };
    for (unsigned reset=0;reset<4;++reset) {
        auto a=make_owner(11), b=a;
        b.slot+=0x4000; // identical bucket in both hint tables, distinct real owner
        for (unsigned i=0;i<32;++i) { bind(a); bind(b); }
        written(a.slot+36,4);
        bind(b); bind(a);
        for (unsigned i=0;i<690;++i) bind(make_owner(i)); // fill and evict both banks
        for (unsigned i=0;i<12000;++i) {
            auto o=make_owner((random()>>12)%690);
            switch (random()>>29) {
                case 0: written(o.slot+29,8); break;
                case 1: written(o.descriptor+8,2); break;
                case 2: written(o.row+19,2); break;
                case 3: written(o.chart-1,4); break;
                case 4: o.descriptor+=0x100; break;
                case 5: o.data+=0x100; break;
                case 6: written(o.data,16); break;
                default: break;
            }
            bind(o);
            bind(o); // reuse only after validating the current owner, even on collisions
        }
        for (unsigned i=0;i<690;++i) bind(make_owner(i));
        for (unsigned i=0;i<sprite.leases.size();++i)
            assert(sprites::leases[i].birth==sprite.leases[i].birth && sprites::leases[i].owner==sprite.leases[i].owner);
        for (unsigned i=0;i<quad.leases.size();++i)
            assert(quads::leases[i].birth==quad.leases[i].birth && quads::leases[i].owner==quad.leases[i].owner);
        atlas::reset_epoch();
        ++epoch;
    }
}
