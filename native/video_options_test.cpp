// CPU-only executable contract probe; no SDL, GPU, game assets or runtime build.
#include "ps2/native_video.hpp"
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

int main(int argc, char **argv) {
    namespace v = ps2::native_video;
    namespace camera = at1::camera;
    if (argc == 4 && std::string(argv[1]) == "drawable") {
        const int w = std::stoi(argv[2]), h = std::stoi(argv[3]);
        const auto aspect = camera::drawable_aspect(w,h,true);
        camera::request_aspect(aspect);
        assert(camera::active_x_scale()==camera::wide_x_scale); // request is not a source change
        const auto latched = camera::latch_aspect();
        const auto scale = camera::active_x_scale();
        const auto r = v::fit(w,h,latched);
        const auto rendered = v::scene_extent(r.width,r.height,100);
        assert(rendered.width==unsigned(r.width) && rendered.height==unsigned(r.height));
        assert(camera::project_x(320,640,scale)==320);
        const auto x = camera::unproject_x(0,640,scale);
        assert(std::abs(camera::project_x(x,640,scale))<1e-8);
        assert(std::abs(double(scale)*r.width - (4.0/3.0)*r.height)<=1.0); // same horizontal pixel density at fixed height
        camera::request_aspect(camera::classic_aspect);
        assert(latched==aspect && camera::active_x_scale()==scale);
        std::cout << r.x << ' ' << r.y << ' ' << r.width << ' ' << r.height << '\n';
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "fit") {
        const auto rect = v::fit(std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]) != 0);
        std::cout << rect.x << ' ' << rect.y << ' ' << rect.width << ' ' << rect.height << '\n';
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
    assert(v::fit(0, 1080, false).width == 0);
    assert(v::fit(1920, -1, false).height == 0);
    assert(v::render_percent(nullptr, value) && value == 100);
    for (const int percent : {50, 75, 100, 125, 150, 200})
        assert(v::render_percent(std::to_string(percent).c_str(), value) && value == percent);
    for (const char *bad : {"", "0", "99", "050", "+100", " 100", "100 ", "100%", "200x"})
        assert(!v::render_percent(bad, value));
    static_assert(v::scene_extent(2560, 1440, 100).height == 1440);
    static_assert(v::scene_extent(2560, 1440, 125).width == 3200 && v::scene_extent(2560, 1440, 125).height == 1800);
    static_assert(v::scene_extent(641, 361, 50).height == 181);
    static_assert(v::scene_extent(0, 720, 100).width == 0);
    struct Extents { int percent; unsigned wide_width, classic_width, height; };
    constexpr Extents extents[] = {{50,1280,960,720}, {75,1920,1440,1080}, {100,2560,1920,1440},
                                  {125,3200,2400,1800}, {150,3840,2880,2160}, {200,5120,3840,2880}};
    for (const auto &e : extents) {
        const auto wide = v::fit(3440,1440,true); // additional black bars do not buy raster samples
        const auto classic = v::fit(2560,1440,false);
        const auto w = v::scene_extent(wide.width,wide.height,e.percent);
        const auto c = v::scene_extent(classic.width,classic.height,e.percent);
        assert(w.width == e.wide_width && w.height == e.height);
        assert(c.width == e.classic_width && c.height == e.height);
    }
    static_assert(v::scene_extent(INT_MAX, INT_MAX, 200).width == 4294967294u);
    static_assert(v::scene_extent(1, 1, 50).width == 1);
    constexpr auto client=v::client_viewport({137,0,1065,799},1339,799,1071,639);
    static_assert(client.x==110 && client.width==852 && client.height==639);
    assert(v::presentation_options(7, false) == 7 && v::presentation_options(7, true) == 0x80000007u);
    // Production sampling/coverage contract: all three repaint results,
    // a translated viewport, invalid proofs and the integer resolve limits.
    using K = v::RepaintRegion::Kind;
    using M = v::ResolveMode;
    using P = v::BlitPipeline;
    constexpr v::BlitParams point{100,80,100,80,v::kOutputDriven};
    constexpr v::PixelRect viewport{20,10,100,80};
    static_assert(point.pipeline(true,1920,1080) == P::point_sample);
    static_assert(v::BlitParams{61,45,122,90,v::kOutputDriven}.pipeline(true,1920,1080) == P::point_sample);
    static_assert(v::BlitParams{61,45,121,90,v::kOutputDriven}.pipeline(true,1920,1080) == P::general);
    static_assert(v::BlitParams{61,45,122,89,v::kOutputDriven}.pipeline(true,1920,1080) == P::general);
    static_assert(v::BlitParams{61,45,122,90,0}.pipeline(true,1920,1080) == P::general);
    constexpr v::BlitParams doubled{61,45,122,90,v::kOutputDriven};
    static_assert(doubled.pipeline(false,122,90) == P::general);
    static_assert(doubled.pipeline(true,4097,90) == P::general);
    static_assert(doubled.pipeline(true,122,4097) == P::general);
    for (unsigned look = 1; look < 8; ++look)
        assert((v::BlitParams{61,45,122,90,v::kOutputDriven | look}.pipeline(true,1920,1080) == P::general));
    static_assert(v::project_affected_region(point,{0,0,100,80},viewport).kind == K::full);
    static_assert(v::project_affected_region(point,{50,40,0,0},viewport).kind == K::empty);
    constexpr auto crop = v::project_affected_region(point,{3,4,5,6},viewport);
    static_assert(crop.kind == K::clipped && crop.rect == v::PixelRect{22,13,7,8});
    static_assert(v::project_affected_region(point,{99,79,2,1},viewport).kind == K::full);
    static_assert(v::project_affected_region(point,{0,0,1,1},{20,10,99,80}).kind == K::full);
    static_assert(v::project_affected_region({100,80,100,80,0},{3,4,5,6},viewport).kind == K::full);
    static_assert(v::project_affected_region({0,80,100,80,v::kOutputDriven},{0,0,0,0},viewport).kind == K::full);
    static_assert(v::BlitParams{125,100,100,80,v::kOutputDriven}.pipeline(true,1920,1080) == P::fractional_area);
    static_assert(v::BlitParams{150,120,100,80,v::kOutputDriven}.pipeline(true,1920,1080) == P::fractional_area);
    static_assert(v::blit_uniform({800,640,100,80,v::kOutputDriven}).resolve_mode == M::exact_area);
    static_assert(v::blit_uniform({801,640,100,80,v::kOutputDriven}).resolve_mode == M::bounded_reduction);
    static_assert(v::project_affected_region({801,640,100,80,v::kOutputDriven},{1,1,1,1},viewport).kind == K::full);
    static_assert(v::blit_uniform({37,17,19,29,v::kOutputDriven}).resolve_mode == M::exact_area);
    static_assert(v::blit_uniform({106,80,100,80,0}).resolve_mode == M::reconstruct);
    static_assert(v::blit_uniform({107,80,100,80,0}).resolve_mode == M::float_area);
    static_assert(v::blit_uniform({37,17,19,29,0}).resolve_mode == M::bounded_reduction);
    static_assert(v::blit_uniform({801,640,100,80,0}).resolve_mode == M::bounded_reduction);
    static_assert(v::blit_uniform({125,100,100,80,v::kOutputDriven}).resolve_mode == M::exact_five_four);
    static_assert(v::blit_uniform({150,120,100,80,v::kOutputDriven}).resolve_mode == M::exact_three_two);
    static_assert(v::blit_uniform({200,160,100,80,v::kOutputDriven}).resolve_mode == M::exact_double);
    static_assert(v::blit_uniform({125,101,100,80,v::kOutputDriven}).resolve_mode == M::exact_area);
    // A non-representable integer interval must not select the specialized pipeline.
    constexpr v::BlitParams huge_ratio{100000,100000,80000,80000,v::kOutputDriven};
    static_assert(huge_ratio.pipeline(true,1920,1080) == P::general && huge_ratio.resolve_mode() == M::float_area);
    static_assert(v::blit_uniform({100000,100,65535,80,v::kOutputDriven}).resolve_mode == M::float_area);
    constexpr v::BlitParams up{50,40,100,80,v::kOutputDriven | v::kEdgeAA};
    static_assert(v::project_affected_region(up,{20,15,2,2},viewport).rect == v::PixelRect{51,31,22,22});
    std::cout << "native video contracts PASS\n";
}
