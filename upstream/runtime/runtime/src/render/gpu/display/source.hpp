#pragma once
#include "state.hpp"
#include "../source_material_program.hpp"

namespace ps2::renderer::gpu::detail {

inline constexpr std::uint32_t kSetupWords = hw::kSceneRasterWords;
inline constexpr std::uint32_t kMipWords = hw::kSceneMipWords;

extern std::atomic<std::uint64_t> g_hud_accepted, g_hud_refused;
extern material_program::Compiler g_material_programs;
const material_program::Program &compiled_material(const MaterialState &,std::uint64_t,const Context * = nullptr);
std::uint32_t make_setup(const MaterialState &, std::uint64_t, std::uint32_t *, const Context * = nullptr);
std::uint32_t make_mip(const MaterialState &, std::uint64_t, std::uint32_t *, const Context * = nullptr);
at1::hd::Request hd_request(const State &, std::uint64_t);
void hd_bind_sources();
hw::SceneTextureBinding scene_sprite_image(const at1::hud_source::TextureSource &,const std::uint32_t *,const std::uint32_t *,
                                      const at1::hd::Request &request={},const screen_source::CaptionPaint *caption=nullptr);
hw::SceneReplacement caption_replacement(const at1::hd::Request &,const owned_image::TextureLease &,
                                         const screen_source::CaptionPaint *);
bool draw_original_hud(const State &,const Vertex *,int,const at1::hud_source::TextureSource &,
                       const screen_source::CaptionPaint *caption=nullptr);
bool draw_hud_caption(const at1::native_ui::CanvasTarget &, const at1::native_ui::Canvas &, const char **);

struct Batch {
    // Metadata has one owner. Borrowed ranges are attached only by scene_input;
    // vector growth cannot leave a descriptor pointing into retired storage.
    hw::SceneBatch descriptor{.minx=1<<30,.miny=1<<30,.maxx=-1,.maxy=-1};
    std::vector<hw::ScenePrimitive> primitives;
    std::vector<hw::SceneMaterial> materials;
    // Optional source evidence for replacement selection. Scene consumers
    // receive only the effective material, even while the observer is armed.
    struct MaterialEvidence {
        at1::hd::Request request{}; // retains raw source selectors
        bool counted_override{}; // HD diagnostics only; never caption selection
    };
    std::vector<MaterialEvidence> material_evidence;
    std::array<hw::ScenePortrait, hw::kScenePortraitLimit> portraits;
    unsigned portrait_count = 0;
    std::array<hw::ScenePortrait, at1::presented_geometry::parts_capacity> pointer_parts;
    unsigned pointer_count=0;
    std::array<hw::ScenePartySprite,160> party;
    unsigned party_count = 0;
    bool any_mip = false;
    std::uint64_t setup_serial = 0; // the cache serial of the most recently admitted material
    std::uint64_t key = ~0ull;
};
extern Batch g_batch;
hw::SceneBatch scene_input(const Batch &);
void record_scene_input(const Batch &,hw::SceneBatch);
hw::SceneReplacement hd_replacement(const std::shared_ptr<const at1::image::Data> &,unsigned,unsigned,unsigned,unsigned);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {
void publish_target(const hw::SceneSurfaceBinding &,const ::at1::display_resources::Viewport &,
                    const ::at1::display_resources::Clear &,bool,bool);
}
