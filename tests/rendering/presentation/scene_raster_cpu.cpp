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
            // 7704x4333 would exceed the 128 MiB binding after 256-byte pitch padding.
            assert(scene.width==7703 && scene.height==4332);
            assert(limits.rejection({7704,4333}));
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

    // Independent limits on height or pitch; a minimized drawable remains empty.
    const auto portrait=limits.bounded({1000,32768});
    assert(portrait.width==500 && portrait.height==16384 && !limits.rejection(portrait));
    assert(!limits.bounded({}).width);
    constexpr SceneRasterLimits no_row{16384,255};
    assert(!no_row.bounded(large).width);
    std::puts("native scene resize budget PASS");
}
