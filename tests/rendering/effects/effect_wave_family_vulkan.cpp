// Linked into the source-bound effect-family witnesses. The reference Group
// comes from the original retail dispatcher and author; the candidate Group
// comes from the packet-free native recipe. Neither is reconstructed from GS.
#include "effect_test_device.hpp"

#include <algorithm>
#include <cassert>
#include <iostream>
#include <set>
#include <tuple>

namespace {
using namespace effect_test;
#ifdef AT1_PLAIN_FAMILY_VULKAN
constexpr std::string_view family_name="plain/layered", result_name="PLAIN_LAYERED_VULKAN";
#else
constexpr std::string_view family_name="wave-family", result_name="WAVE_FAMILY_VULKAN";
#endif

class Witness : private EffectDevice {
    unsigned cases{}, visible{}, wave_controls{}, order_controls{}, blend_controls{}, depth_controls{};
    unsigned layered_cases{}, coverage_cases{};
    std::set<std::tuple<std::uint32_t,std::uint32_t,std::size_t,unsigned>> selected;
    std::set<std::size_t> shapes;
    std::set<std::pair<std::uint32_t,std::uint32_t>> modes;
    std::set<at1::effect_wave::Axis> axes, refusal_axes;

    Readback render(const model::Group *group,const model::ClipTransform &clip,
                    const Attachment &target,float aperture, bool fail_texture=false, bool fail_vertex=false,
                    bool obstruct=true, bool invalid_order=false) {
        const gpu::EffectTarget destination{target.color,target.depth,nullptr,target.width,target.height,0xffffffu,aperture};
        const auto encoder = begin(target);
        if (obstruct) {
#ifdef AT1_PLAIN_FAMILY_VULKAN
            const int center = 284; // intersects the projected HSE in both surface layouts
#else
            const int center = clip.width / 3;
#endif
            const auto obstruction = renderer.prepare(marker(clip, center, 0xfffffe),destination,{});
            assert(obstruction && renderer.record(encoder,*obstruction));
        }
        if (group) {
            if (fail_texture || fail_vertex) {
                check_refusal(*group, destination, fail_texture, fail_vertex);
            } else {
                const auto work = renderer.prepare(*group,destination,{0,255,255});
                if (invalid_order) {
                    assert(!work); // no pass from an invalid surface lifetime may reach the encoder
                } else {
                  if (!work) {
                    std::cerr<<"source graph render refusal case="<<cases<<" passes="<<group->passes.size()<<" types=";
                    for (const auto &pass:group->passes) std::cerr<<pass.index()<<',';
                    std::cerr<<"\n";
                  }
                  assert(work && renderer.record(encoder,*work));
                }
            }
        }
        return read(encoder,target);
    }

public:
    Witness() : EffectDevice(family_name) {}
    ~Witness() {
        at1VkDevicePoll(device,true,nullptr);
        if (!cases || visible!=cases || wave_controls!=cases || order_controls!=cases ||
            blend_controls!=cases || !depth_controls || errors.load())
            std::cerr << family_name << " control cases=" << cases << " visible=" << visible << " geometry=" << wave_controls
                      << " order=" << order_controls << " blend=" << blend_controls << " api_errors=" << errors.load() << '\n';
        assert(cases && visible==cases && wave_controls==cases && order_controls==cases &&
               blend_controls==cases && !errors.load());
#ifdef AT1_PLAIN_FAMILY_VULKAN
        const std::set<std::pair<std::uint32_t,std::uint32_t>> expected_modes{{0,0},{6,0},{7,0},{1,2},{13,15}};
        assert(modes==expected_modes && shapes.size()==2 && axes.size()==1 && refusal_axes==axes);
        assert(cases==28 && layered_cases==16 && coverage_cases==8);
#else
        const std::set<std::pair<std::uint32_t,std::uint32_t>> expected_modes{
            {3,0},{4,0},{10,0},{10,1},{12,0},{17,0},{18,0},{19,0},{20,0},{21,0}};
        assert(modes==expected_modes && shapes.size()>=2 && axes.size()==2 && refusal_axes==axes);
#endif
        assert(depth_controls==2*axes.size());
        std::cout << result_name << " cases=" << cases << " visible=" << visible << " rgba_depth_mismatches=0 api_errors=0"
                  << " geometry_controls=" << wave_controls << " order_controls=" << order_controls
                  << " blend_controls=" << blend_controls << " depth_controls=" << depth_controls << " mode_branches=" << modes.size()
                  << " strip_shapes=" << shapes.size() << " axes=" << axes.size()
                  << " layered_cases=" << layered_cases << " coverage_cases=" << coverage_cases
                  << " texture_refusals=" << texture_refusals << " vertex_refusals=" << vertex_refusals << '\n';
    }
    void compare(const model::Group &original,const model::Group &native,std::uint32_t mode,std::uint32_t subtype) {
        // Select the multi-generation source inputs once per dispatch identity
        // and strip extent. Both full and half-scale layouts must be exercised;
        // cycling mode numbers over one identical Group does not satisfy this.
        std::size_t strips{};
        unsigned composites{};
        auto axis=at1::effect_wave::Axis::horizontal_bands;
        for (const auto &pass:original.passes) if (const auto *draw=std::get_if<model::SurfaceDraw>(&pass)) {
#ifdef AT1_PLAIN_FAMILY_VULKAN
            if (draw->target==0 && !draw->wave && draw->sprites.size()==1 && !draw->sprites[0].culled &&
                draw->material.tint[3]>.5f) ++composites;
#else
            if (draw->target==0 && draw->wave) {
                ++composites;
                if (!strips) strips=draw->sprites.size();
                axis=draw->wave->axis;
            }
#endif
        }
#ifdef AT1_PLAIN_FAMILY_VULKAN
        const bool layered=mode!=0 && mode!=6 && mode!=7;
        const bool coverage=std::ranges::any_of(original.passes,[](const auto &pass) {
            const auto *draw=std::get_if<model::SurfaceDraw>(&pass);
            return draw && draw->material.uses_surface_coverage();
        });
        for (const auto &pass:original.passes) if (const auto *paint=std::get_if<model::HseDraw>(&pass))
            if (paint->target) strips=paint->transform.x_scale==.5f ? 2 : 1;
        const auto branch_subtype=layered ? subtype : 0u;
        if ((!layered && composites!=1) || !composites || !strips ||
            !selected.emplace(mode,branch_subtype,strips,coverage).second) return;
#else
        const auto branch_subtype=mode==10 ? subtype : 0;
        if (composites<3 || !strips || !selected.emplace(mode,branch_subtype,strips,0).second) return;
#endif
        shapes.insert(strips);
        modes.emplace(mode,branch_subtype);
        axes.insert(axis);
        const bool exercise_refusal=refusal_axes.insert(axis).second;
        assert(!original.surfaces.empty() && !native.surfaces.empty() &&
               original.surfaces.front().clip==native.surfaces.front().clip);
        const auto clip = original.surfaces.front().clip;
        for (const bool wide:{false,true}) {
            const auto old_visible=visible,old_geometry=wave_controls,old_order=order_controls,old_blend=blend_controls;
            const Attachment target(device,wide ? 1280u : 640u,wide ? 720u : 448u,
                                    At1VkTextureUsage_TextureBinding);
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
                std::cerr << family_name << " readback case=" << cases << " wide=" << wide << " rgba=" << colors << " depth=" << depths << '\n';
                std::abort();
            }
            visible += expected.color!=background.color;
            // A match must be sensitive to the geometry and its ordering,
            // rather than merely comparing two blank or identical HSE paints.
            auto shifted = native;
            auto reordered = native;
            auto reblended = native;
            std::vector<model::Pass> composites;
            reordered.passes.clear();
            for (auto &pass:shifted.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass); draw &&
#ifdef AT1_PLAIN_FAMILY_VULKAN
                !draw->wave
#else
                draw->wave
#endif
            ) {
                if(draw->resident) {
                    const auto axis_index=axis==at1::effect_wave::Axis::horizontal_bands ? 0u : 1u;
                    if(draw->wave)draw->resident->box[axis_index]+=24;
                    else (axis_index ? draw->resident->transform.y : draw->resident->transform.x)[0]+=24;
                }
                for (auto &sprite:draw->sprites) for (auto &vertex:sprite.vertices) {
                    if (axis==at1::effect_wave::Axis::horizontal_bands) vertex.x16+=16*24;
                    else vertex.y16+=16*24;
                }
            }
            for (const auto &pass:native.passes) {
                const auto *draw=std::get_if<model::SurfaceDraw>(&pass);
#ifdef AT1_PLAIN_FAMILY_VULKAN
                if (layered) {
                    if (draw && !draw->target) composites.push_back(pass);
                    else reordered.passes.push_back(pass);
                } else {
                    if (draw && !draw->target) reordered.passes.emplace_back(model::Clear{draw->source,{}});
                    reordered.passes.push_back(pass);
                }
#else
                if (draw && !draw->target) composites.push_back(pass);
                else reordered.passes.push_back(pass);
#endif
            }
            std::reverse(composites.begin(),composites.end());
            reordered.passes.insert(reordered.passes.end(),composites.begin(),composites.end());
            wave_controls += render(&shifted,clip,target,aperture).color!=expected.color;
#ifdef AT1_PLAIN_FAMILY_VULKAN
            if (layered) order_controls += render(&reordered,clip,target,aperture).color!=expected.color;
            else order_controls += render(&reordered,clip,target,aperture,false,false,true,true)==background;
#else
            order_controls += render(&reordered,clip,target,aperture).color!=expected.color;
#endif
            for (auto &pass:reblended.passes) if (auto *draw=std::get_if<model::SurfaceDraw>(&pass))
#ifdef AT1_PLAIN_FAMILY_VULKAN
                if (draw->target==0) draw->material.blend=
                    draw->material.blend==model::Material::Blend::source_over ?
                    model::Material::Blend::additive : model::Material::Blend::source_over;
#else
                if (draw->target==0 && draw->material.blend==model::Material::Blend::additive)
                    draw->material.blend=model::Material::Blend::source_over;
#endif
            blend_controls += render(&reblended,clip,target,aperture).color!=expected.color;
            if (visible==old_visible || wave_controls==old_geometry || order_controls==old_order || blend_controls==old_blend)
                std::cerr<<family_name<<" insensitive control mode="<<mode<<" subtype="<<subtype<<" shape="<<strips
                         <<" wide="<<wide<<" visible="<<(visible!=old_visible)<<" geometry="<<(wave_controls!=old_geometry)
                         <<" order="<<(order_controls!=old_order)<<" blend="<<(blend_controls!=old_blend)<<'\n';
            // The surrounding depth writer must survive every admitted effect.
            for (std::size_t i=0;i<background.depth.size();++i) if (background.depth[i]>0) {
                assert(actual.depth[i]==background.depth[i]);
                assert(actual.color[i]==background.color[i]);
            }
            if (exercise_refusal) {
                assert(render(&native,clip,target,aperture,true,false)==background);
                assert(render(&native,clip,target,aperture,false,true)==background);
                const auto unobstructed=render(&native,clip,target,aperture,false,false,false);
                constexpr Pixel clear_color{17,31,47,255};
                unsigned occluded{};
                for (std::size_t i=0;i<background.depth.size();++i)
                    if (background.depth[i]>0 && unobstructed.color[i]!=clear_color) ++occluded;
                if (!occluded) {
                    unsigned left=target.width,right=0,top=target.height,bottom=0,drawn=0,blocked=0;
                    for (unsigned y=0;y<target.height;++y) for (unsigned x=0;x<target.width;++x) {
                        const auto i=std::size_t(y)*target.width+x;
                        blocked+=background.depth[i]>0;
                        if (unobstructed.color[i]!=clear_color) {
                            ++drawn; left=std::min(left,x); right=std::max(right,x);
                            top=std::min(top,y); bottom=std::max(bottom,y);
                        }
                    }
                    std::cerr<<"occlusion fixture mode="<<mode<<" wide="<<wide<<" drawn="<<drawn
                             <<" rect="<<left<<','<<top<<','<<right<<','<<bottom<<" blocked="<<blocked<<'\n';
                }
                assert(occluded>0);
                ++depth_controls;
            }
            ++cases;
#ifdef AT1_PLAIN_FAMILY_VULKAN
            layered_cases+=layered;
            coverage_cases+=coverage;
#endif
        }
    }
};
}

void at1_wave_family_vulkan_compare(const at1::effect_author::Group &original,
                                  const at1::effect_author::Group &native,
                                  std::uint32_t mode,std::uint32_t subtype) {
    static Witness witness;
    witness.compare(original,native,mode,subtype);
}
