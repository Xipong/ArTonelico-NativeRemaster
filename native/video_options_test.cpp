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
    std::cout << "native video contracts PASS\n";
}
