#pragma once

#include "ps2/cpu.hpp"
#include "ps2/gs_types.hpp"
#include "ps2/system.hpp"
#include "at1_scene_source.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace ps2::state {
class Stream;
}
namespace ps2::at1_tim2_transfer { struct Publications; struct Upload; }
namespace ps2::at1_geometry { struct Draw; }
namespace ps2::screen_source { struct Draw; struct TriangleRun; }
namespace at1::surface_resources { struct Turn; }
namespace at1::hud_source { struct TextureSource; }

namespace ps2::renderer {

using gs::Psm;
using enum gs::Psm;
using gs::Vertex;

struct Context {
    std::uint64_t tex0, clamp, tex1, xyoffset, scissor, alpha, test, fba, frame, zbuf;
    std::uint64_t native_color{}, native_depth{};
    std::uint32_t native_width{}, native_height{};
};

struct MaterialState {
    std::uint64_t scanmsk, texa, fogcol, dimx, dthe, colclamp, pabe;
    Context ctx[2];
};

struct State : MaterialState {
    std::uint64_t prim{};
};

extern MaterialState g_state;
extern std::uint32_t g_setup_generation;

// Render-owner admission for ordered, GIF-free field side metadata.
void state(ps2::state::Stream &s,at1_tim2_transfer::Publications *receipts=nullptr);
void reset();
at1::hud_source::TextureSource source_texture(unsigned context);
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned context);
// Render-owner entry for a completed source-authored shape.
void render_screen(const screen_source::Draw &draw);
bool render_screen(const screen_source::TriangleRun &run);
void render_surface(const ::at1::surface_resources::Turn &);

void reset_source_surfaces();
void advance_world_epoch();
void vblank();

// A source-selected native picture. Display registers and video-memory
// addresses never cross the queue or select a renderer surface.
struct DisplayPicture {
    std::uint64_t native_color{};
    std::uint32_t width{},height{};
    explicit operator bool() const noexcept { return native_color && width && height; }
};
DisplayPicture display_picture();
// EE observer. Deliver the selected surface on the render owner without
// waiting for a future frame or publishing another picture to the window.
void request_report_picture(std::function<void(const DisplayPicture &)> read);

bool display(const DisplayPicture &picture, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
void profile_frame_boundary(std::uint64_t first,std::uint64_t frame);
bool profile_report_pending() noexcept;
// Last VBlank consumed by the render owner and the following input/drawing interval.
std::uint64_t render_source_frame() noexcept;
std::uint64_t input_source_frame() noexcept;
std::uint32_t reset_source_timeline(std::uint64_t next_frame); // EE only; no implied support for wide state load
Rendered render_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present,
                        double budget_ms,SceneRequest request={});

}
