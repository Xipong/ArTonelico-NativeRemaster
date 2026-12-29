#include "scene_raster.hpp"
#include <cassert>
#include <cstdio>

namespace v=ps2::native_video;
using ps2::renderer::gpu::detail::SceneRasterLimits;

int main() {
    constexpr std::uint64_t mib=1ull<<20;
    constexpr SceneRasterLimits limits{16384,128*mib};
    const auto request=[](int width,int height,at1::camera::AspectRatio aspect) {
        const auto viewport=v::fit(width,height,aspect);
        return v::scene_extent(viewport.width,viewport.height,200);
    };
    const auto normal=request(3840,2160,at1::camera::wide_aspect);
    const auto large=request(4096,2304,at1::camera::wide_aspect);
    assert(!limits.rejection(normal) && limits.rejection(large));
    for (const auto next : {normal,large,normal}) {
        const auto scene=limits.bounded(next);
        assert(!limits.rejection(scene));
        if (next.width==normal.width) assert(scene.width==7680 && scene.height==4320);
        else {
            // 7724 is the last 16:9 width that fits with tightly packed rows.
            assert(scene.width==7724 && scene.height==4344);
            assert(limits.rejection({7725,4345}));
        }
    }

    // Startup/explicit Apply reject the oversized request; a larger device
    // should accept the same request without silently scaling it down.
    constexpr SceneRasterLimits larger_binding{16384,256*mib}, smaller_image{4096,256*mib};
    assert(!larger_binding.rejection(large));
    const auto full=larger_binding.bounded(large), image_limited=smaller_image.bounded(large);
    assert(full.width==8192 && full.height==4608);
    assert(image_limited.width==4096 && image_limited.height==2304);
    const auto classic=request(4096,2304,at1::camera::classic_aspect);
    assert(!limits.rejection(classic));
    const auto classic_scene=limits.bounded(classic);
    assert(classic_scene.width==6144 && classic_scene.height==4608);

    // Crossing a 64-pixel boundary must not add padding to each row.
    constexpr std::uint64_t bytes=65*3*4;
    constexpr SceneRasterLimits exact{16384,bytes}, short_by_one{16384,bytes-1};
    assert(!exact.rejection({65,3}) && short_by_one.rejection({65,3}));
    assert(!limits.rejection({7704,4333}));
    constexpr SceneRasterLimits full_range{UINT32_MAX,UINT64_MAX};
    assert(full_range.rejection({UINT32_MAX,UINT32_MAX}));

    // A minimized drawable remains empty even if a single pixel would fit.
    const auto portrait=limits.bounded({1000,32768});
    assert(portrait.width==500 && portrait.height==16384 && !limits.rejection(portrait));
    assert(!limits.bounded({}).width);
    constexpr SceneRasterLimits one_pixel{16384,4}, no_row{16384,3};
    const auto smallest=one_pixel.bounded(large);
    assert(smallest.width==1 && smallest.height==1);
    assert(!no_row.bounded(large).width);
    std::puts("native scene resize budget PASS");
}
