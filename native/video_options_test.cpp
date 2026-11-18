// CPU-only executable contract probe; no SDL, GPU, game assets or runtime build.
#include "video_options.hpp"
#include <cassert>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char **argv) {
    namespace v = ps2::native_video;
    if (argc == 5 && std::string(argv[1]) == "fit") {
        const auto rect = v::fit(std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]) != 0);
        std::cout << rect.x << ' ' << rect.y << ' ' << rect.width << ' ' << rect.height << '\n';
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "bounds") {
        std::cout << v::supported_scale(std::stoull(argv[2]), std::stoull(argv[3])) << '\n';
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "scale") {
        int scale = -1;
        if (!v::scale(argv[2], scale)) return 2;
        std::cout << scale << '\n';
        return 0;
    }
    if (argc == 7 && std::string(argv[1]) == "initial") {
        const auto nullable = [](const char *value) { return std::string(value) == "-" ? nullptr : value; };
        v::Initial initial;
        const char *error = v::initial(nullable(argv[2]), nullable(argv[3]), nullable(argv[4]),
                                      std::stoi(argv[5]) != 0, std::stoi(argv[6]) != 0, initial);
        if (error) { std::cerr << error << '\n'; return 2; }
        std::cout << initial.width << ' ' << initial.height << ' ' << initial.fullscreen << '\n';
        return 0;
    }
    assert(argc == 1);
    int value = -99;
    assert(v::scale(nullptr, value) && value == 1);
    for (int s = 1; s <= v::kMaxScale; ++s) {
        const auto required = v::resources(s);
        const auto square = static_cast<std::uint64_t>(s) * s;
        assert(required.vram == (4ull << 20) * square);
        assert(required.scratch == (8ull << 20) * square);
        assert(required.readback == required.vram);
        assert(v::supports_scale(s, required.scratch, required.scratch));
        assert(!v::supports_scale(s, required.scratch - 1, required.scratch));
        assert(!v::supports_scale(s, required.scratch, required.scratch - 1));
        assert(v::supported_scale(required.scratch, required.scratch) == s);
        assert(v::cycle_scale(s, 1) == (s == 6 ? 1 : s + 1));
        assert(v::cycle_scale(s, -1) == (s == 1 ? 6 : s - 1));
    }
    assert(v::cycle_scale(1, INT_MAX) >= 1 && v::cycle_scale(1, INT_MAX) <= 6);
    assert(v::cycle_scale(6, INT_MIN) >= 1 && v::cycle_scale(6, INT_MIN) <= 6);
    assert(!v::supports_scale(0, UINT64_MAX, UINT64_MAX));
    assert(!v::supports_scale(INT_MAX, UINT64_MAX, UINT64_MAX));
    assert(v::resources(INT_MAX).scratch == 0);
    assert(v::supported_scale(0, UINT64_MAX) == 0);
    assert(v::supported_scale(UINT64_MAX, UINT64_MAX) == 6);
    assert(v::fit(0, 1080, false).width == 0);
    assert(v::fit(1920, -1, false).height == 0);
    assert(v::render_percent(nullptr, value) && value == 0); // internal legacy lane
    for (const int percent : {50, 75, 100, 125, 150, 200})
        assert(v::render_percent(std::to_string(percent).c_str(), value) && value == percent);
    for (const char *bad : {"", "0", "99", "050", "+100", " 100", "100 ", "100%", "200x"})
        assert(!v::render_percent(bad, value));
    static_assert(v::scene_extent(2560, 1440, 100).height == 1440);
    static_assert(v::scene_extent(2560, 1440, 125).width == 3200 && v::scene_extent(2560, 1440, 125).height == 1800);
    static_assert(v::scene_extent(641, 361, 50).height == 181);
    static_assert(v::scene_extent(0, 720, 100).width == 0);
    const auto qhd = v::fit(2560, 1440, true);
    const auto plan = [&](int percent, int cap = 6) { return v::raster_plan(qhd, 640, 448, percent, cap); };
    assert(plan(50).scale == 2 && plan(75).scale == 3 && plan(100).scale == 4);
    assert(plan(125).scale == 5 && plan(150).scale == 6);
    assert(plan(200).requested_scale == 8 && plan(200).scale == 6);
    assert(plan(100, 3).requested_scale == 4 && plan(100, 3).scale == 3);
    assert(plan(125).width == 3200 && plan(125).height == 1800);
    assert(plan(100, 0).scale == 0);
    assert(v::raster_plan(v::fit(3440, 1440, true), 640, 448, 100, 6).scale == 4); // bars don't buy samples
    assert(v::raster_plan(qhd, 640, 224, 100, 6).requested_scale == 7); // repeated field rows aren't samples
    const auto largest = v::raster_plan(v::fit(INT_MAX, INT_MAX, true), 1, 1, 200, 6);
    assert(largest.width == 4294967294u && largest.requested_scale == largest.width && largest.scale == 6);
    assert(v::raster_plan(v::fit(1, 1, false), 640, 448, 50, 6).width == 1);
    assert(v::raster_plan(qhd, 0, 448, 100, 6).scale == 0);
    assert(v::presentation_options(7, false) == 7 && v::presentation_options(7, true) == 0x80000007u);
    std::cout << "native video contracts PASS\n";
}
