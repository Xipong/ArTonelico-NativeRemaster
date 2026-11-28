#include "at1_effect_graph_cut.hpp"

#include <cassert>
#include <cstdlib>
#include <cstring>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#undef LOAD
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef STORE
void slow_ld128(std::uint32_t,Reg128 &) { std::abort(); }
void slow_st128(std::uint32_t,const Reg128 &) { std::abort(); }
}

int main() {
    using namespace ps2;
    namespace graph=at1_effect_graph_cut;
    namespace projection=::at1::effect_projection;
    constexpr unsigned root=0x100000,owner=0x18000,caller=0x1db8e8;
    constexpr unsigned child=root-3248-128-208-112;
    const projection::Matrix matrix{{{1.f,0.f,0.f,0.f},{0.f,1.f,0.f,0.f},
                                    {0.f,0.f,1.f,0.f},{2048.f,2048.f,0.f,1.f}}};
    projection::StripState state;
    const auto projected=projection::project({0x20,matrix},{{{-4,-7,2565},{-3,249,2565}}},&state);
    assert(projected && !projected->culled);
    const auto root_cpu=[&] {
        Cpu c{};
        c.r[4].d[0]=c.r[16].d[0]=owner;
        c.r[29].d[0]=root;
        c.r[5].d[0]=0xdeadbeef; // mode 5 has no shared-wave axis argument
        st32(owner+20,5);st64(owner+256,0x517);
        st64(root+8,caller);
        st64(0x992a50,graph::wave_tag);st64(0x992a58,graph::wave_regs);
        st64(0xa76df0,0x60bb400000008001ULL);st64(0xa76df8,0xa0ba400000008001ULL);
        st64(0xa76e00,graph::hse_quad_regs);
        return c;
    };
    const auto leaf=[&](Cpu &c,unsigned continuation,unsigned band,unsigned lane) {
        c.pc=0x158758;c.r[29].d[0]=child;c.r[31].d[0]=0x158038;
        st64(child+104,0x17be5c);st64(child+112+168,0x17b07c);
        st64(child+320+104,continuation);
        st64(child+320+128+3240,0x17f1a8);
        st64(child+320+128+3200,owner);
        st64(child+88,band);
        c.r[6].d[0]=2;c.r[12].d[0]=lane;
        std::memcpy(c.vu0.vf+20,&matrix,sizeof matrix);
        c.vu0.vf[0].w[3]=0x3f800000;
        c.vu0.vf[4]=std::bit_cast<Reg128>(state[lane].local);
        c.vu0.status=0x620;c.vu0.q=17;c.vu0.mac=19;
        c.vu0.acc.d[0]=0x123456789abcdef0ULL;
        c.vu0.vf[5].d[0]=0xfedcba9876543210ULL;
        c.vu0.vf[6].d[0]=0x0f0e0d0c0b0a0908ULL;
    };
    const auto verify=[&](Cpu &c,const projection::LaneState &lane) {
        auto expected=c;
        expected.vu0.acc=std::bit_cast<Reg128>(lane.acc);
        expected.vu0.vf[5]=std::bit_cast<Reg128>(lane.divided);
        expected.vu0.vf[6]=std::bit_cast<Reg128>(lane.fixed);
        expected.vu0.q=lane.q;expected.vu0.mac=lane.mac;
        expected.vu0.status=(expected.vu0.status&0xfc0u)|lane.status;
        assert(graph::reuse_projected_vertex(c));
        assert(std::memcmp(&c,&expected,sizeof c)==0);
    };
    for (const unsigned continuation:{0x17ec84u,0x17f030u}) {
        auto c=root_cpu();
        projection::ProjectionBatch batch;
        batch.matrix=matrix;batch.waves={std::vector<projection::StripState>(3,state)};
        batch.retained_strips=3;
        graph::cancel();
        assert(graph::can_begin(c,graph::Author::mode5));
        graph::stage_guest(7,0,std::move(batch));
        {
            graph::Scoped active(c,true,true,graph::Author::mode5);
            for (unsigned band=0;band<3;++band) for (unsigned lane=0;lane<2;++lane) {
                leaf(c,continuation,band,lane);
                verify(c,state[lane]);
            }
            assert(active.counts().projected_vertices==6);
            const auto reject=[&](auto change,auto restore) {
                leaf(c,continuation,0,0);change();
                const auto before=c;
                assert(!graph::reuse_projected_vertex(c));
                assert(std::memcmp(&before,&c,sizeof c)==0);
                restore();
            };
            const auto unchanged=[]{};
            reject([&]{st64(child+104,0x17b62c);},unchanged); // no retained surface result
            reject([&]{st64(child+104,0x17c274);},unchanged); // other band axis
            reject([&]{st64(child+112+168,0x179d54);},unchanged); // shared-wave middle
            reject([&]{st64(child+320+104,0x17e7ac);},unchanged); // wrong owner frame
            reject([&]{st64(child+320+128+3240,0x17f24c);},unchanged);
            reject([&]{st64(child+320+128+3200,owner+8);},unchanged);
            reject([&]{st64(root+8,caller+8);},[&]{st64(root+8,caller);});
            reject([&]{++c.vu0.vf[20].w[0];},unchanged);
            reject([&]{++c.vu0.vf[4].w[0];},unchanged);
            reject([&]{c.vu0.vf[0].w[3]=0;},unchanged);
            reject([&]{c.r[6].d[0]=1;},unchanged);
            reject([&]{c.r[12].d[0]=2;},unchanged);
            reject([&]{st64(child+88,3);},unchanged);
            const auto layout=gs::authored_scene::layout.load();
            reject([&]{gs::authored_scene::invalidate_layout();},
                   [&]{gs::authored_scene::layout.store(layout);});
            leaf(c,continuation,0,0);
            auto foreign=c;
            assert(!graph::reuse_projected_vertex(foreign));
            c.pc|=kUnwind;
            graph::after_dispatch(c,7,false);
            c.pc&=~kUnwind;
        }
        // No thread-local armed scope survives yield. Only the exact saved
        // dispatch receipt can recover the mode-5 owner and reuse its result.
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,7,true);
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,8,false);
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,7,false);
        verify(c,state[0]);
        graph::cancel();
        assert(!graph::reuse_projected_vertex(c));
    }

    // Direct HSE can change the matrix between layered surface draws. Input
    // corners alone must not let one surface reuse another matrix's result.
    auto scaled=matrix;scaled[0][0]=2.f;
    std::array<projection::SurfaceProjection,3> surfaces{{{matrix,state},{scaled,{}},{matrix,{}}}};
    assert(projection::project({0x20,scaled},{{{-4,-7,2565},{-3,249,2565}}},&surfaces[1].corners));
    assert(projection::project({0x20,matrix},{{{-8,-3,2565},{-7,253,2565}}},&surfaces[2].corners));
    struct Route {
        graph::Author author;
        unsigned mode,continuation,owner_bytes;
        bool middle;
    };
    for (const auto route:std::array{
            Route{graph::Author::plain,0,0x17f190,0,true},
            Route{graph::Author::plain,6,0x17f214,0,true},
            Route{graph::Author::plain,7,0x17f214,0,true},
            Route{graph::Author::layered,1,0x17e2d4,1376,false},
            Route{graph::Author::layered,1,0x17e41c,1376,true},
            Route{graph::Author::layered,1,0x17e5dc,1376,false},
            Route{graph::Author::mode5,5,0x17ec84,3248,false},
            Route{graph::Author::mode5,5,0x17f030,3248,false}}) {
        constexpr unsigned actor=0x13000;
        auto c=root_cpu();
        st32(owner+20,route.mode);st32(owner+8,actor);st32(owner+36,17);
        st64(0xa76e28,graph::wave_tag);st64(0xa76e30,0xa0aa400000008001ULL);
        st64(0xa76e38,graph::projected_hse_quad_regs);
        if (route.author==graph::Author::plain) {
            c.r[4].d[0]=actor;c.r[5].d[0]=1;c.r[7].d[0]=17;c.r[31].d[0]=route.continuation;
        } else if (route.author==graph::Author::layered) c.r[31].d[0]=0x17f234;
        const unsigned leaf_sp=root-route.owner_bytes-128-224,wrap=leaf_sp+224;
        const unsigned owner_frame=wrap+128;
        const unsigned saved_owner=route.author==graph::Author::plain ? wrap+32 :
            owner_frame+(route.author==graph::Author::layered ? 1344 : 3200);
        const auto surface_leaf=[&](unsigned index,unsigned lane) {
            c.pc=0x158758;c.r[29].d[0]=leaf_sp;c.r[31].d[0]=0x158038;
            st64(leaf_sp+104,0x17b62c);st64(leaf_sp+112+96,route.middle ? 0x179d14 : 0x17af74);
            st64(wrap+104,route.continuation);st64(saved_owner,owner);
            if (route.author==graph::Author::layered) st64(owner_frame+1360,0x17f234);
            if (route.author==graph::Author::mode5) st64(owner_frame+3240,0x17f1a8);
            c.r[6].d[0]=2;c.r[12].d[0]=lane;
            std::memcpy(c.vu0.vf+20,&surfaces[index].matrix,sizeof matrix);
            c.vu0.vf[0].w[3]=0x3f800000;
            c.vu0.vf[4]=std::bit_cast<Reg128>(surfaces[index].corners[lane].local);
            c.vu0.status=0x620;c.vu0.q=17;c.vu0.mac=19;
            c.vu0.acc.d[0]=0x123456789abcdef0ULL;
            c.vu0.vf[5].d[0]=0xfedcba9876543210ULL;
            c.vu0.vf[6].d[0]=0x0f0e0d0c0b0a0908ULL;
        };
        projection::ProjectionBatch batch;
        batch.surfaces.assign(surfaces.begin(),surfaces.end());
        batch.retained_strips=surfaces.size();
        graph::cancel();
        assert(graph::can_begin(c,route.author));
        graph::stage_guest(7,0,std::move(batch));
        {
            graph::Scoped active(c,true,true,route.author);
            for (const unsigned index:{1,0,2,2,1}) for (unsigned lane=0;lane<2;++lane) {
                surface_leaf(index,lane);
                verify(c,surfaces[index].corners[lane]);
            }
            assert(active.counts().projected_vertices==10);
            const auto reject=[&](auto change,auto restore) {
                surface_leaf(0,0);change();
                const auto before=c;
                assert(!graph::reuse_projected_vertex(c));
                assert(std::memcmp(&before,&c,sizeof c)==0);
                restore();
            };
            const auto unchanged=[]{};
            reject([&]{c.r[31].d[0]=0x128144;},unchanged);
            reject([&]{st64(leaf_sp+104,0x17be5c);},unchanged);
            reject([&]{st64(leaf_sp+112+96,0x179d54);},unchanged);
            reject([&]{st64(wrap+104,route.continuation+4);},unchanged);
            reject([&]{st64(saved_owner,owner+8);},unchanged);
            reject([&]{st64(root+8,caller+8);},[&]{st64(root+8,caller);});
            reject([&]{++c.vu0.vf[20].w[0];},unchanged);
            reject([&]{++c.vu0.vf[4].w[0];},unchanged);
            reject([&]{c.vu0.vf[0].w[3]=0;},unchanged);
            reject([&]{c.r[6].d[0]=1;},unchanged);
            reject([&]{c.r[12].d[0]=2;},unchanged);
            reject([&]{c.r[29].d[0]+=16;},unchanged);
            const auto layout=gs::authored_scene::layout.load();
            reject([&]{gs::authored_scene::invalidate_layout();},
                   [&]{gs::authored_scene::layout.store(layout);});
            surface_leaf(2,1);
            auto foreign=c;
            assert(!graph::reuse_projected_vertex(foreign));
            c.pc|=kUnwind;
            graph::after_dispatch(c,7,false);
            c.pc&=~kUnwind;
        }
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,7,true);
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,8,false);
        assert(!graph::reuse_projected_vertex(c));
        graph::before_dispatch(c,7,false);
        verify(c,surfaces[2].corners[1]);
        graph::cancel();
        assert(!graph::reuse_projected_vertex(c));
    }
}
