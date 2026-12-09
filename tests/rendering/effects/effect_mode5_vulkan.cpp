// Linked into the retail recipe witness. Both inputs originate in that test:
// the first from the original AOT author, the second from the native recipe.
#include "effect_test_device.hpp"

#include <algorithm>
#include <cassert>
#include <iostream>

namespace {
using namespace effect_test;

class Witness : private EffectDevice {
    unsigned cases{}, visible{}, wave_controls{}, order_controls{}, world_cases{};

    Readback render(const model::Group *group,const model::ClipTransform &clip,
                    const Attachment &target,float aperture, bool fail_texture=false, bool fail_vertex=false,
                    int blocker_x=-1, int blocker_z=0xfffffe, unsigned depth_max=0xffffffu) {
        const gpu::EffectTarget destination{target.color,target.depth,nullptr,target.width,target.height,depth_max,aperture};
        const auto encoder = begin(target);
        const auto obstruction = renderer.prepare(marker(clip,blocker_x<0 ? clip.width/2 : blocker_x,blocker_z),destination,{});
        assert(obstruction && renderer.record(encoder,*obstruction));
        if (group) {
            if (fail_texture || fail_vertex) {
                check_refusal(*group, destination, fail_texture, fail_vertex);
            } else {
                const auto work = renderer.prepare(*group,destination,{0,255,255});
                assert(work && renderer.record(encoder,*work));
            }
        }
        return read(encoder,target);
    }

public:
    Witness() : EffectDevice("Effect") {}
    ~Witness() {
        at1VkDevicePoll(device,true,nullptr);
        if (!world_cases) {
            if (!cases || !visible || !wave_controls || !order_controls || errors.load())
                std::cerr << "mode5 control cases=" << cases << " visible=" << visible << " waves=" << wave_controls
                          << " order=" << order_controls << " api_errors=" << errors.load() << '\n';
            assert(cases && visible && wave_controls && order_controls && !errors.load());
            std::cout << "MODE5_VULKAN cases=" << cases << " visible=" << visible << " rgba_depth_mismatches=0 api_errors=0"
                      << " wave_controls=" << wave_controls << " order=" << order_controls << '\n';
        }
    }
    bool compare_projected_world(const model::Group &original,const model::Group &native,bool depth_tie) {
        const auto clip=original.surfaces.front().clip;
        const Attachment target(device,clip.width,clip.height);
        constexpr int clear_depth=0;
        constexpr unsigned depth_max=65535;
        const int blocker_x=depth_tie ? 450 : 600;
        const int blocker_z=depth_tie ? 38712 : clear_depth;
        const auto background=render(nullptr,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        const auto expected=render(&original,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        const auto actual=render(&native,clip,target,1,false,false,blocker_x,blocker_z,depth_max);
        // Keep both probes sensitive to the projected value. At the aperture
        // the first column enters on row 208; at the blocker the exact depth
        // passes GreaterEqual while a one-unit nearer blocker wins.
        if (depth_tie) {
            const auto one_nearer=render(&original,clip,target,1,false,false,blocker_x,blocker_z+1,depth_max);
            const auto sample=150*target.width+blocker_x;
            assert(expected.color[sample]!=background.color[sample]);
            assert(one_nearer.color[sample]==background.color[sample]);
            assert(expected.depth[sample]==float(blocker_z)/65536.f);
        } else {
            assert(expected.color[207*target.width]==background.color[207*target.width]);
            assert(expected.color[208*target.width]!=background.color[208*target.width]);
        }
        unsigned rgba=0,depth=0;
        for (std::size_t i=0;i<expected.color.size();++i) {
            rgba+=expected.color[i]!=actual.color[i];
            depth+=expected.depth[i]!=actual.depth[i];
        }
        ++world_cases;
        std::cerr << "PROJECTED_HSE_VULKAN case=" << (depth_tie ? "depth" : "aperture")
                  << " rgba_mismatches=" << rgba << " depth_mismatches=" << depth << std::endl;
        return rgba==0 && depth==0;
    }
    void compare(const model::Group &original,const model::Group &native) {
        assert(!original.surfaces.empty() && !native.surfaces.empty() &&
               original.surfaces.front().clip==native.surfaces.front().clip);
        const auto clip = original.surfaces.front().clip;
        for (const bool wide:{false,true}) {
            const Attachment target(device,wide ? 1280u : 640u,wide ? 720u : 448u);
            const float aperture = wide ? .75f : 1.f;
            const auto background = render(nullptr,clip,target,aperture);
            const auto expected = render(&original,clip,target,aperture);
            const auto actual = render(&native,clip,target,aperture);
            if (expected!=actual) {
                unsigned colors=0,depths=0;
                for (std::size_t i=0;i<expected.color.size();++i) {
                    colors += expected.color[i]!=actual.color[i];
                    depths += expected.depth[i]!=actual.depth[i];
                }
                std::cerr << "mode5 readback case=" << cases << " wide=" << wide << " rgba=" << colors << " depth=" << depths << '\n';
                std::abort();
            }
            visible += expected.color!=background.color;
            // A match must be sensitive to the wave itself and its ordering,
            // rather than merely comparing two blank or identical HSE paints.
            auto shifted = native;
            auto reordered = native;
            std::vector<model::Pass> composites;
            reordered.passes.clear();
            for (auto &pass:shifted.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass); draw && draw->wave) {
                if(draw->resident)draw->resident->box[1]+=24;
                for (auto &sprite:draw->sprites) for (auto &vertex:sprite.vertices) vertex.y16+=16*24;
            }
            for (const auto &pass:native.passes) {
                const auto *draw=std::get_if<model::SurfaceDraw>(&pass);
                if (draw && !draw->target) composites.push_back(pass);
                else reordered.passes.push_back(pass);
            }
            std::reverse(composites.begin(),composites.end());
            reordered.passes.insert(reordered.passes.end(),composites.begin(),composites.end());
            wave_controls += render(&shifted,clip,target,aperture).color!=expected.color;
            order_controls += render(&reordered,clip,target,aperture).color!=expected.color;
            // The surrounding depth writer must survive every admitted effect.
            for (std::size_t i=0;i<background.depth.size();++i) if (background.depth[i]>0) {
                assert(actual.depth[i]==background.depth[i]);
                assert(actual.color[i]==background.color[i]);
            }
            if (cases<2) {
                assert(render(&native,clip,target,aperture,true,false)==background);
                assert(render(&native,clip,target,aperture,false,true)==background);
            }
            ++cases;
        }
    }
};
}

void at1_mode5_vulkan_compare(const at1::effect_author::Group &original,const at1::effect_author::Group &native) {
    static Witness witness;
    witness.compare(original,native);
}

bool compare_projected_hse_world(const at1::effect_author::Group &original,const at1::effect_author::Group &native,
                                 bool depth_tie) {
    static Witness witness;
    return witness.compare_projected_world(original,native,depth_tie);
}
