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
    void written(unsigned start,std::uint64_t end) {
        if (start>=end) return;
        const auto overlaps=[&](unsigned at,unsigned n) { return start<at+n && end>at; };
        for (auto &lease : leases) {
            const auto &o=lease.owner;
            if (overlaps(o.slot,4)||overlaps(o.slot+32,1)||overlaps(o.slot+36,4)||
                overlaps(o.descriptor,16)||overlaps(o.row,20)||overlaps(o.chart,4)) lease.birth=0;
        }
    }
};

template<bool Quad> static void source_binding_boundaries(Owner owner) {
    const auto bind=[&] {
        if constexpr (Quad) return atlas::quad_lifetimes::bind(owner);
        else return atlas::sprite_lifetimes::bind(owner);
    };
    const auto written=[](unsigned first,unsigned last) {
        if constexpr (Quad) atlas::quad_lifetimes::written(first,last);
        else atlas::sprite_lifetimes::written(first,last);
    };
    atlas::reset_epoch();
    auto birth=bind();
    for (const auto &[first,bytes] : std::array<std::array<unsigned,2>,6>{{
            {owner.slot,4},{owner.slot+32,1},{owner.slot+36,4},
            {owner.descriptor,16},{owner.row,20},{owner.chart,4}}}) {
        const auto last=first+bytes;
        written(first-1,first); assert(bind()==birth);
        written(last,last+1); assert(bind()==birth);
        written(first,first); assert(bind()==birth);
        written(first+bytes/2,first+bytes/2); assert(bind()==birth);
        written(last-1,last); assert(bind()!=birth); birth=bind();
        written(first,first+1); assert(bind()!=birth); birth=bind();
        written(first,last); assert(bind()!=birth); birth=bind();
    }
    // Animation is pose data and the slot's unused bytes are not bindings.
    written(owner.data,owner.data+64); assert(bind()==birth);
    written(owner.slot+4,owner.slot+32); assert(bind()==birth);
    written(owner.slot+33,owner.slot+36); assert(bind()==birth);
    atlas::reset_epoch();
    assert(bind()!=birth);
}

template<bool Quad> static void indexed_write_candidates() {
    namespace sprites=atlas::sprite_lifetimes;
    namespace quads=atlas::quad_lifetimes;
    constexpr unsigned capacity=Quad ? 512 : 128;
    Linear<Quad> original;
    atlas::reset_epoch();
    const auto epoch=atlas::epoch.load(std::memory_order_relaxed);
    const auto &actual=[]() -> const std::array<Lease,capacity> & {
        if constexpr(Quad)return quads::leases;
        else return sprites::leases;
    }();
    const auto compare=[&] {
        for(unsigned i=0;i<capacity;++i) {
            assert(actual[i].birth==original.leases[i].birth);
            assert(actual[i].owner==original.leases[i].owner);
        }
    };
    const auto bind=[&](Owner owner) {
        const auto life=[&] {
            if constexpr(Quad)return quads::bind(owner);
            else return sprites::bind(owner);
        }();
        assert(life==original.bind(owner,epoch));
        compare();
    };
    const auto written=[&](unsigned begin,std::uint64_t end) {
        if constexpr(Quad)quads::written(begin,end);
        else sprites::written(begin,end);
        original.written(begin,end);
        compare();
    };
    const auto owner=[](unsigned i) {
        // Distinct chunks collide every 256 slots. Several fields straddle
        // a chunk boundary; some buckets wrap from the last to the first.
        return Owner{0x21fff0u+512*i,0x81ffffu+17*i,0x101ffffu+21*i,
                     0x1410000u+32*i,0x181ffffu+4*i};
    };
    for(unsigned i=0;i<capacity;++i)bind(owner(i));
    for(unsigned i=0;i<capacity+64;++i) {
        const auto o=owner(i);
        written(o.slot+16,o.slot+32); // ordinary anchor store
        bind(o);
        written(o.descriptor+15,o.descriptor+16);bind(o);
        written(o.row+19,o.row+20);bind(o);
        written(o.chart+3,o.chart+4);bind(o);
    }
    // Recycled lease slots must lose their old bucket membership without
    // removing another live lease's bit in that same bucket.
    for(unsigned i=capacity+64;i<3*capacity+64;++i)bind(owner(i));
    for(unsigned i=0;i<capacity;++i)written(owner(i).slot,owner(i).slot+40);
    for(unsigned i=2*capacity+64;i<3*capacity+64;++i)bind(owner(i));
    written(0x210000,0x250000); // several complete bucket cycles
    written(0,UINT64_C(0x100000080)); // wide end must not wrap to 32 bits
    for(unsigned i=0;i<capacity;++i)bind(owner(i));
    const auto aliased=owner(capacity/2);
    atlas::written(aliased.slot|0xa0000000u,4); // real AOT physical alias owner
    original.written(aliased.slot,aliased.slot+4);
    compare();bind(aliased);
}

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
    for(const Owner o:std::array{
            Owner{0x120000,0x130000,0x140000,0x150000,0x160000},
            Owner{0x1201ff,0x1301ff,0x1401ff,0x150000,0x1601ff},
            Owner{0x11fff0,0x13ffff,0x15ffff,0x170000,0x19ffff},
            Owner{atlas::ram_bytes-48,atlas::ram_bytes-512,atlas::ram_bytes-256,
                  0x170000,atlas::ram_bytes-128}}) {
        source_binding_boundaries<false>(o);
        source_binding_boundaries<true>(o);
    }
    indexed_write_candidates<false>();
    indexed_write_candidates<true>();
    atlas::reset_epoch();
    std::uint64_t epoch=atlas::epoch.load(std::memory_order_relaxed);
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
