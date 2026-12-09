#pragma once
#include "state.hpp"

namespace ps2::renderer::gpu::detail {

inline constexpr std::uint32_t kSetupWords = hw::kSceneRasterWords;
inline constexpr std::uint32_t kMipWords = hw::kSceneMipWords;

struct SpriteImageMaterial {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    owned_image::TextureLease texture;
    hw::SceneReplacement replacement;
    std::uint64_t surface{};
    std::uint32_t sample_u{};
    ::at1::display_resources::RasterBand raster_band{};
    bool operator==(const SpriteImageMaterial &) const = default;
};

extern std::atomic<std::uint64_t> g_hud_accepted, g_hud_refused;
std::uint32_t make_setup(const MaterialState &, std::uint64_t, std::uint32_t *, const Context * = nullptr);
std::uint32_t make_mip(const MaterialState &, std::uint64_t, std::uint32_t *, const Context * = nullptr);
at1::hd::Request hd_request(const State &, std::uint64_t);
void hd_bind_sources();
SpriteImageMaterial scene_sprite_image(const at1::hud_source::TextureSource &,const std::uint32_t *,const std::uint32_t *,
                                      const at1::hd::Request &request={},const screen_source::CaptionPaint *caption=nullptr);
hw::SceneReplacement caption_replacement(const at1::hd::Request &,const owned_image::TextureLease &,
                                         const screen_source::CaptionPaint *);
bool draw_original_hud(const State &,const Vertex *,int,const at1::hud_source::TextureSource &,
                       const screen_source::CaptionPaint *caption=nullptr);
bool draw_hud_caption(const at1::native_ui::CanvasTarget &, const at1::native_ui::Canvas &, const char **);

inline constexpr std::uint32_t kPrimWords = 28;

struct Batch {
    std::vector<std::uint32_t> prims;
    std::vector<hw::SceneMaterial> materials;
    SpriteImageMaterial last_source;
    // Optional source evidence for replacement selection. Scene consumers
    // receive only the effective material, even while the observer is armed.
    struct MaterialEvidence {
        at1::hd::Request request{}; // retains raw source selectors
        bool counted_override{}; // HD diagnostics only; never caption selection
    };
    std::vector<MaterialEvidence> material_evidence;
    std::array<hw::ScenePortrait, hw::kScenePortraitLimit> portraits;
    unsigned portrait_count = 0;
    bool portrait_overflow = false;
    std::array<hw::ScenePortrait, at1::presented_geometry::parts_capacity> pointer_parts;
    unsigned pointer_count=0;
    bool pointer_overflow=false;
    std::array<hw::ScenePartySprite,160> party;
    unsigned party_count = 0;
    struct ActorTip {
        std::uint64_t source{}, serial{};
        std::uint32_t slot{}, ordinal{};
    } actor_tip;
    bool party_overflow = false;
    bool any_mip = false;
    std::uint32_t setup_serial = 0; // the cache serial of the most recently admitted material
    std::uint64_t key = ~0ull;
    std::uint64_t color_resource{},depth_resource{};
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t width{},height{},color_format{},depth_format{};
    bool zte = false, zwrite = false;
};
extern Batch g_batch;
hw::SceneBatch scene_input(const Batch &,const std::uint32_t *,std::uint32_t);
void record_scene_input(const Batch &,hw::SceneBatch);
hw::SceneReplacement hd_replacement(const std::shared_ptr<const at1::image::Data> &,unsigned,unsigned,unsigned,unsigned);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {
void publish_target(const hw::SceneSurfaceBinding &,const ::at1::display_resources::Viewport &,
                    const ::at1::display_resources::Clear &,bool,bool);
}
