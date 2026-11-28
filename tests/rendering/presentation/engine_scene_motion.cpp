#include "at1/scene_motion.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>

using namespace at1::scene_motion;

int main() {
    constexpr std::int64_t second = 1'000'000'000;
    constexpr std::int64_t end = 16'666'667;
    std::array<Point,3> a{{{-0.5f,0.5f,0.3f},{0.25f,0.5f,0.3f},{-0.5f,-0.5f,0.3f}}};
    auto b = a;
    for (auto &p : b) { p.x += 0.5f; p.depth = 0.7f; }
    const std::array<Draw,1> draws{{{41,3,14,0,3}}};
    const ScenePose left{11,2,0,127,73,draws,a};
    const ScenePose right{12,2,end,127,73,draws,b};
    const auto pair = Pair::bind(left,right);
    assert(pair);
    std::array<Point,3> scratch{};
    Cadence clock;
    assert(clock.configure(0) && !clock.next(*pair, 25'000'000, end));
    for (const int hz : {120,144,165,200,240,480}) {
        assert(clock.configure(hz));
        assert(!clock.configure(241));
        // A globally anchored clock may contain unequal numbers of samples in
        // successive source intervals when the user chooses 144/165/200 Hz.
        clock.reset(end);
        assert(!clock.next(*pair, end, end)); // never duplicate left endpoint
        unsigned unique = 0;
        for (std::int64_t slot = 1; ; ++slot) {
            const auto offset = (slot * second + hz - 1) / hz;
            if (offset >= end) break;
            const auto now = end + offset;
            assert(!clock.next(*pair,now-1,end));
            const auto sample = clock.next(*pair,now,end);
            assert(sample && sample->offset_ns == offset && sample->span_ns == end);
            assert(!clock.next(*pair,now,end));
            assert(pair->evaluate(*sample,scratch));
            assert(std::abs(scratch.front().x - (-0.5 + sample->alpha()*0.5)) < 0.000001);
            assert(std::abs(scratch.front().depth - (0.3 + sample->alpha()*0.4)) < 0.000001);
            ++unique;
        }
        assert(unique == (hz == 120 ? 1u : hz <= 165 ? 2u : hz == 480 ? 7u : 3u));
        assert(!clock.next(*pair,end*2,end)); // no extrapolation following a missed source
    }
    assert(clock.configure(240));
    clock.reset(end);
    const auto late = clock.next(*pair,end + 13'000'000,end);
    assert(late && late->offset_ns == 12'500'000);
    assert(!clock.next(*pair,end+8'333'334,end)); // never replay an earlier slot
    assert(!pair->evaluate(*late,a)); // cannot mutate a source while preparing output
    assert(!pair->evaluate({0,end},scratch));
    assert(!pair->evaluate({end,end},scratch));
    assert(!pair->evaluate({1,end+1},scratch));
    assert(clock.configure(0));
    assert(!clock.next(*pair,end+1,end));

    // Changing rate must not submit a second pose for an already serviced
    // deadline, even if the two grids place different slots before the poll.
    clock.reset(end);
    assert(clock.configure(240));
    assert(clock.next(*pair,end+9'000'000,end));
    assert(clock.configure(144));
    assert(!clock.next(*pair,end+9'000'000,end));
    const auto switched = clock.next(*pair,end+13'888'889,end);
    assert(switched && switched->offset_ns == 13'888'889);

    const ScenePose next{13,2,33'333'333,127,73,draws,a};
    const auto second_pair = Pair::bind(right,next);
    assert(second_pair && clock.configure(144));
    clock.reset(end);
    assert(clock.next(*pair,end+13'888'889,end));
    const auto crossed = clock.next(*second_pair,end+20'833'334,end);
    assert(crossed && crossed->offset_ns == 20'833'334-end);

    // A late/jittered host interval is a different clock, even at large
    // absolute epochs. The reader gets the authored span and exact endpoints.
    constexpr auto host_a=std::numeric_limits<std::int64_t>::max()-30'000'000;
    constexpr auto host_b=host_a+20'000'000;
    constexpr SourceTime stamp_a{0,18'000'000}, stamp_b{0,34'000'000};
    const auto sample_a=sample_at(stamp_a,stamp_b,host_a,host_b,host_a);
    const auto sample_b=sample_at(stamp_a,stamp_b,host_a,host_b,host_b);
    assert(sample_a && sample_a->alpha()==0 && sample_b && sample_b->alpha()==1);
    const auto selected=sample_at(stamp_a,stamp_b,host_a,host_b,host_a+5'000'000);
    assert(selected && selected->offset_ns==4'000'000 && selected->span_ns==16'000'000);
    assert(!sample_at(stamp_a,stamp_b,host_a,host_b,host_a-1));
    assert(!sample_at(stamp_a,stamp_b,host_a,host_b,host_b+1));
    assert(!sample_at(stamp_a,stamp_b,host_b,host_a,host_a));
    assert(!sample_at(stamp_a,stamp_a,host_a,host_b,host_a));
    assert(!sample_at(stamp_a,{1,stamp_b.time_ns},host_a,host_b,host_a));

    auto bad = right;
    ++bad.continuity; assert(!Pair::bind(left,bad));
    bad = right; ++bad.tick; assert(!Pair::bind(left,bad));
    bad = right; ++bad.width; assert(!Pair::bind(left,bad));
    bad = right; bad.time_ns = 90'000'000; assert(!Pair::bind(left,bad));
    bad = right; bad.points = a; assert(!Pair::bind(left,bad));
    auto alt = draws;
    bad = right; ++alt.front().material_version; bad.draws = alt;
    assert(!Pair::bind(left,bad));
    alt = draws; ++alt.front().lifetime; assert(!Pair::bind(left,bad));
    alt = draws; ++alt.front().count; bad.draws = alt;
    auto invalid_left = left; invalid_left.draws = alt;
    assert(!Pair::bind(invalid_left,bad));
    bad = right; b.front().x = std::numeric_limits<float>::quiet_NaN();
    assert(!Pair::bind(left,bad));

    // Clip planes do not change topology or identity. Dropping a whole pair
    // when one vertex crosses them makes otherwise continuous motion stutter.
    auto clipped_a = a, clipped_b = a;
    clipped_a.front().depth = -0.5f;
    clipped_b.front().depth = 1.5f;
    auto clipped_left = left, clipped_right = right;
    clipped_left.points = clipped_a; clipped_right.points = clipped_b;
    assert(valid_pose(clipped_left) && valid_pose(clipped_right));
    const auto clipped = Pair::bind(clipped_left,clipped_right);
    assert(clipped && clipped->evaluate({8'000'000,end},scratch));
    assert(scratch.front().depth > 0 && scratch.front().depth < scratch.front().w);
    for (float w : {0.f,-1.f,std::numeric_limits<float>::infinity()}) {
        clipped_b.front().w = w;
        assert(!valid_pose(clipped_right) && !Pair::bind(clipped_left,clipped_right));
    }

    // Near the end of the signed monotonic domain arithmetic must still work.
    constexpr auto high = std::numeric_limits<std::int64_t>::max();
    b = a; b.front().x += 0.3f;
    auto far_left = left, far_right = right;
    far_left.time_ns = high - end; far_right.time_ns = high;
    const auto far = Pair::bind(far_left,far_right);
    assert(far && clock.configure(240));
    clock.reset(0);
    assert(clock.next(*far,high,0));
}
