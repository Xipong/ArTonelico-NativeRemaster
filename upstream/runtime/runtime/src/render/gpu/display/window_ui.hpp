#pragma once
#include "state.hpp"

namespace ps2::renderer::gpu::detail {
using WindowRect=at1::window_ui::FittedViewport;
struct MarkerViewport {
    float x{},y{},side{};
    bool operator==(const MarkerViewport &) const = default;
    WindowRect bounds() const;
};
struct WindowDraw {
    std::uint64_t revision{};
    unsigned draws{},first_instance{};
    bool hud{};
    bool operator==(const WindowDraw &) const = default;
};

struct WindowLayerPaint {
    struct Quad { std::uint64_t revision; WindowRect bounds; };
    std::vector<Quad> quads;
    WindowRect bounds{};
};

struct WindowPlan {
    native_video::SceneExtent drawable{};
    native_video::PixelRect overlay{};
    std::array<WindowDraw,3> draws{}; // carried base, HUD and modal
    std::array<const WindowLayer *,3> layers{};
    unsigned count{};
    WindowReceipts receipts{};
    std::uint64_t content{};
    MarkerViewport marker{};
    WindowLayerPaint layer_paint(unsigned,const WindowRect &) const;
    void record(At1VkEncoder,At1VkRenderPass,WindowRect,std::optional<WindowRect> clip={}) const;
};
WindowPlan plan_window_ui(const WindowPicture &,WindowRect,native_video::SceneExtent,
                          const std::optional<at1::vulkan_scene::VisualCamera> &camera={});
namespace visual {
using RepaintRegion=native_video::RepaintRegion;
std::optional<native_video::PixelRect> damage_since(std::uint64_t,std::uint64_t);
std::optional<native_video::PixelRect> changed_window_layers(std::uint64_t,std::uint64_t,WindowRect,
    std::uint64_t=0,RepaintRegion={});
std::uint64_t blit_tag(const VisualSceneOutput::SampledImage &,const native_video::BlitParams &,const WindowPlan &,
    std::optional<std::array<unsigned,4>> = {});
}
}
