// The original code is materialized from the authenticated local test input.
#include "at1_actor_projection.hpp"
#include "ps2/vu.hpp"
#include <bit>
#include <cassert>
#include <cstdio>
#include <random>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
bool preempt(Cpu&) { __builtin_trap(); }
std::uint32_t slow_ld32(std::uint32_t) { __builtin_trap(); }
void slow_ld128(std::uint32_t,Reg128&) { __builtin_trap(); }
void slow_st128(std::uint32_t,const Reg128&) { __builtin_trap(); }

void original(Cpu &c) {
    goto L_00128F2C;
#include "actor_projector_original.inc"
}
}

int main() {
    using namespace ps2;
    namespace projection=ps2::at1_actor_projection;
    std::mt19937 rng(0x128f2c);
    const auto bits=[](float x) { return std::bit_cast<std::uint32_t>(x); };
    const auto regular=[&](float lo,float hi) { return std::uniform_real_distribution<float>(lo,hi)(rng); };
    constexpr unsigned stack=0x1f00000, src=stack+64, dst=stack+128;
    unsigned incomplete=0, culled=0, accepted=0;
    for(unsigned i=0;i<18000;++i) {
        Cpu input{};
        const unsigned count=i&1 ? 2 : 4;
        input.r[4].w[0]=dst; input.r[5].w[0]=src; input.r[6].w[0]=count;
        input.r[19].w[0]=0x1000000; input.r[20].w[0]=0x1000100; input.r[29].w[0]=stack;
        input.r[30].w[0]=0xd01850;
        input.r[31].w[0]=count==2 ? 0x127e40 : (i&2 ? 0x128144 : 0x1284f8);
        input.vu0.vf[0].w[3]=bits(1);
        for(unsigned lane=0;lane<4;++lane) input.vu0.vf[20+lane].w[lane]=bits(1);
        input.vu0.vf[20].w[1]=bits(regular(-0.15f,0.15f));
        input.vu0.vf[21].w[0]=bits(regular(-0.15f,0.15f));
        input.vu0.vf[23].w[3]=bits(i%9 ? 1.f : regular(-2,2));
        input.budget=1000;
        const float origin_x=regular(-500,3900),origin_y=regular(-500,3900);
        for(unsigned j=0;j<count;++j) {
            std::uint32_t local[]{bits(origin_x+regular(-50,50)),bits(origin_y+regular(-50,50)),
                                  bits(regular(0,200)),bits(1.f)};
            std::memcpy(g_ram+src+16*j,local,16);
        }
        auto source=input,native=input;
        original(source);
        std::array<std::array<std::uint32_t,4>,4> reference{};
        std::memcpy(reference.data(),g_ram+dst,count*16);
        std::array<std::uint8_t,64> sentinel;
        sentinel.fill(0x6a);
        std::memcpy(g_ram+dst,sentinel.data(),sentinel.size());
        projection::Matrix matrix;
        std::memcpy(matrix.data(),input.vu0.vf+20,sizeof matrix);
        projection::start(native,matrix,true);
        projection::LocalPart local;
        local.count=count;
        std::memcpy(local.corners.data(),g_ram+src,count*16);
        projection::observe_projection(native,*projection::active(native),native.r[19].w[0],local);
        native.pc=native.r[31].w[0];
        assert(native.pc==source.pc && native.r[2].d[0]==source.r[2].d[0]);
        assert(native.budget==source.budget);
        assert(std::memcmp(&native.vu0,&input.vu0,sizeof native.vu0)==0);
        assert(std::memcmp(g_ram+dst,sentinel.data(),sentinel.size())==0);
        const auto *actual=projection::current(native);
        if(source.r[12].w[0]==count) {
            assert(actual && actual->count==count);
            for(unsigned j=0;j<count;++j) {
                const auto &point=actual->corners[j];
                assert(point.x16==reference[j][0] && point.y16==reference[j][1]);
                assert(point.depth==reference[j][2] && point.masked==bool(reference[j][3]&0x8000));
            }
            if(source.r[2].d[0]) ++culled; else ++accepted;
            if(i%100==0) {
                const auto before=actual->pick_points();
                state::Writer saved;
                projection::source_state(saved);
                projection::reset();
                assert(!projection::current(native));
                state::Reader restored(saved.out.data(),saved.out.size());
                projection::source_state(restored);
                assert(projection::current(native)->pick_points()==before);
            }
        } else {
            assert(!actual);
            ++incomplete;
        }
        projection::release(native);
        assert(!projection::current(native));
        assert(projection::active(native)->clip==matrix);
        projection::finish(native);
    }
    assert(incomplete && culled && accepted);
    std::printf("actor retail differential: 18000; incomplete=%u culled=%u accepted=%u\n",
                incomplete,culled,accepted);
}
