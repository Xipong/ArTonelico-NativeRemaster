#include "at1/effect_projection.hpp"

#include <cassert>
#include <limits>

#ifdef AT1_EFFECT_PROJECTION_ORACLE
#include "ps2/generated.hpp"
#include <cstdlib>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#undef LOAD
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef STORE
void slow_ld128(std::uint32_t, Reg128 &) { std::abort(); }
void slow_st128(std::uint32_t, const Reg128 &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
}

namespace {
using namespace ps2;
void project_original(Cpu &c) {
    goto L_0015873C;
#include "effect_projection_oracle.inc"
}
}
#endif

using namespace at1::effect_projection;

static void prepared_projection() {
    const Matrix matrix{{{2.f,0.f,0.f,0.f},{0.f,2.f,0.f,0.f},
                         {0.f,0.f,2.f,0.f},{4096.f,4096.f,12.f,2.f}}};
    auto prepared=Projector::prepare({0x20,matrix});
    assert(prepared);
    // Compare a reused workspace with a new source binding after successful,
    // culled and unsupported strips. In particular, an overflowing Z cannot
    // leak arithmetic status or stale output into the next ordinary strip.
    for (int n=0;n<2048;++n) {
        const int x=(n*47)%1400-700, y=(n*31)%1100-550;
        const int z=n%5 ? n : 100000;
        const std::array<Corner,2> corners{{{x,y,z},{x+1,y+256,z}}};
        StripState expected{},actual{};
        const auto fresh=project({0x20,matrix},corners,&expected);
        const auto reused=prepared->project(corners,&actual);
        assert(bool(fresh)==bool(reused));
        if (fresh) assert(fresh->diagonal==reused->diagonal && fresh->culled==reused->culled);
        assert(expected==actual);
    }
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
        auto invalid=matrix;
        invalid[col][row]=std::numeric_limits<float>::quiet_NaN();
        assert(!Projector::prepare({0x20,invalid}));
    }
    assert(!Projector::prepare({0,matrix}) && !Projector::prepare({0x20,{}}));

    const std::array<Corner,4> quad{{{-20,-20,11},{20,-20,12},{-20,20,13},{20,20,14}}};
    QuadState state;
    const auto result=prepared->project_quad(quad,&state);
    assert(result && !result->culled && state.completed==4);
    for (unsigned i=0;i<4;++i) {
        StripState one{};
        const auto point=project({0x20,matrix},{{quad[i],quad[i]}},&one);
        assert(point && !point->culled && result->corners[i]==point->diagonal[0]);
        assert(state.corners[i]==one[0]);
    }
    // Each original count=1 invocation rejects independently. A bad later
    // corner would refuse arithmetic if evaluated; a clipped earlier corner
    // must finish first and never inspect that later input.
    for (unsigned clipped=0;clipped<4;++clipped) {
        auto corners=quad;
        corners[clipped].x=-400;
        if (clipped+1<4) corners[clipped+1].z=100000;
        const auto culled=prepared->project_quad(corners,&state);
        assert(culled && culled->culled && state.completed==clipped+1);
        for (unsigned i=clipped+1;i<4;++i) assert(state.corners[i]==LaneState{});
    }
    auto invalid=quad;
    invalid[1].z=100000;
    state.completed=99;
    const auto before=state;
    assert(!prepared->project_quad(invalid,&state));
    assert(state.completed==before.completed && state.corners==before.corners);
    const auto after=prepared->project_quad(quad,&state);
    assert(after && after->corners==result->corners && state.completed==4);
}

#ifdef AT1_EFFECT_PROJECTION_ORACLE
void compare_original() {
    using namespace ps2;
    constexpr unsigned input = 0x1600000, output = input + 32, ret = 0x140180;
    const Matrix matrix{{
        {17.1f, 0.f, 0.f, 0.f},
        {0.f, 5.2f, 0.f, 0.f},
        {2048.f, 2144.f, 2565.f, 1.f},
        {4096.f, 4288.f, 5130.f, 2.f},
    }};
    for (auto flags : {0x20u, 0x21u}) for (int start : {-400, -100, -31, -30, 0, 200, 500}) {
        const std::array<Corner, 2> corners{{{start, start, 3}, {start + 1, start + 510, 3}}};
        Cpu c{};
        c.r[4].w[0] = output; c.r[5].w[0] = input; c.r[6].w[0] = 2; c.r[31].w[0] = ret;
        c.vu0.vf[0].w[3] = fp::kOne; c.budget = 10000;
        constexpr unsigned incoming_status=0x620;
        c.vu0.status=incoming_status;
        for (unsigned k = 0; k != 4; ++k) {
            for (unsigned lane = 0; lane != 4; ++lane)
                c.vu0.vf[20 + k].w[lane] = std::bit_cast<std::uint32_t>(matrix[k][lane]);
        }
        for (unsigned k = 0; k != corners.size(); ++k) {
            const auto &p = corners[k];
            const auto address = input + 16*k;
            st32(address, fp::from_fixed(p.x, 0)); st32(address + 4, fp::from_fixed(p.y, 0));
            st32(address + 8, fp::from_fixed(p.z, 0)); st32(address + 12, fp::kOne);
        }
        project_original(c);
        StripState state;
        const auto native = project({flags, matrix}, corners,&state);
        assert(c.pc == ret && native && native->culled == (c.r[2].w[0] != 0));
        for (unsigned k = 0; k != corners.size(); ++k) {
            const auto address = output + 16*k;
            const auto &p = native->diagonal[k];
            assert(p.x16 == ld32(address) && p.y16 == ld32(address + 4) && p.z == ld32(address + 8));
            for (unsigned word=0;word!=4;++word) assert(state[k].fixed[word]==ld32(address+4*word));
        }
        const auto &last=state.back();
        assert(last.local==std::bit_cast<Words>(c.vu0.vf[4]) && last.acc==std::bit_cast<Words>(c.vu0.acc));
        assert(last.divided==std::bit_cast<Words>(c.vu0.vf[5]) && last.q==c.vu0.q && last.mac==c.vu0.mac);
        assert(c.vu0.status==(last.status|((incoming_status|state.front().status)&0xfc0u)));
    }
}
#endif

int main() {
    prepared_projection();
#ifdef AT1_EFFECT_PROJECTION_ORACLE
    compare_original();
#endif
    // Known source chart and deliberately non-unit W, varied Z, no dependency
    // on current frame/axis. Coefficients here are a numeric control, not camera
    // defaults derived from the already projected live captures.
    const Matrix matrix{{
        {2.f, 0.f, 0.f, 0.f},
        {0.f, 2.f, 0.f, 0.f},
        {0.f, 0.f, 2.f, 0.f},
        {3460.05f, 3652.25f, 12.f, 2.f},
    }};
    const Source horizontal{0x21, matrix}, vertical{0x20, matrix};
    const auto rows = project(horizontal, {{{-3, 0, 2526}, {40, 1, 2526}}});
    assert(rows && !rows->culled);
    assert(rows->diagonal[0].x16 == 27632 && rows->diagonal[0].y16 == 29218);
    assert(rows->diagonal[1].x16 == 28320 && rows->diagonal[1].y16 == 29234);
    assert(rows->diagonal[0].z == 2532 && rows->diagonal[1].z == 2532);
    const auto cols = project(vertical, {{{-3, 0, 2559}, {-2, 40, 2559}}});
    assert(cols && !cols->culled && cols->diagonal[0].z == 2565);
    assert(cols->diagonal[0].x16 == 27632 && cols->diagonal[1].x16 == 27648);
    assert(cols->diagonal[1].y16 == 29858);
    const auto left = project(vertical, {{{-3, 0, 2559}, {-3, 40, 2559}}});
    const auto right = project(vertical, {{{638, 0, 2559}, {639, 40, 2559}}});
    const auto bottom = project(horizontal, {{{0, 446, 2526}, {40, 447, 2526}}});
    const auto at_left = project(vertical, {{{-2, 0, 2559}, {-2, 40, 2559}}});
    assert(left && left->culled && right && right->culled && bottom && bottom->culled);
    assert(at_left && !at_left->culled);
    assert(!project({0x21, {}}, {{{0, 0, 1}, {1, 1, 1}}}));
    assert(!project({0x01, matrix}, {{{0, 0, 1}, {1, 1, 1}}}));
    assert(!project(vertical, {{{0, 0, 1}, {1, 1, 2}}}));
    assert(!project(vertical, {{{0, 0, 65536}, {1, 1, 65536}}}));
    auto invalid = matrix;
    invalid[3][3] = 0.f;
    assert(!project({0x20, invalid}, {{{0, 0, 1}, {1, 1, 1}}}));
    invalid[3][3] = std::numeric_limits<float>::infinity();
    assert(!project({0x20, invalid}, {{{0, 0, 1}, {1, 1, 1}}}));

    // Effective source tints and blend selectors from the two live cases.
    const auto main = paint(0x80808080, 1);
    const auto horizontal_halo = paint(0x02808080, 3);
    const auto vertical_halo = paint(0x20ff0000, 3);
    assert(main && (main->factors() == std::array{1.f, 1.f, 1.f, 1.f}));
    assert(main->blend == Blend::source_over);
    assert(horizontal_halo && horizontal_halo->blend == Blend::additive);
    assert(horizontal_halo->factors()[3] == 0.015625f);
    assert(vertical_halo && (vertical_halo->rgba == std::array<std::uint8_t, 4>{0, 0, 255, 32}));
    assert((vertical_halo->factors() == std::array{0.f, 0.f, 255.f/128.f, 0.25f}));
    static_assert(Paint::greater_equal_depth && !Paint::write_depth && !Paint::alpha_test);
    assert(!paint(0x80808080, 2));
}
