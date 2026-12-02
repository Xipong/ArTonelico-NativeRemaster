#pragma once

#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_scene_source.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace ps2::state {
class Stream;
}
namespace ps2::at1_geometry { struct Draw; }
namespace ps2::screen_source { struct Draw; }
namespace at1::surface_resources { struct Turn; }
namespace at1::hud_source { struct TextureSource; }

namespace ps2::renderer {

enum Psm : std::uint32_t {
    PSMCT32 = 0x00, PSMCT24 = 0x01, PSMCT16 = 0x02, PSMCT16S = 0x0A,
    PSMT8 = 0x13, PSMT4 = 0x14, PSMT8H = 0x1B, PSMT4HL = 0x24, PSMT4HH = 0x2C,
    PSMZ32 = 0x30, PSMZ24 = 0x31, PSMZ16 = 0x32, PSMZ16S = 0x3A,
};

struct Vertex {
    std::uint32_t x, y, z;
    std::uint8_t r, g, b, a;
    float q, s, t;
    std::uint32_t u, v;
    std::uint8_t f;
};

struct Context {
    std::uint64_t tex0, clamp, tex1, xyoffset, scissor, alpha, test, fba, frame, zbuf;
    std::uint64_t native_color{}, native_depth{};
    std::uint32_t native_width{}, native_height{};
};

struct State {
    std::uint64_t prim, scanmsk, texa, fogcol, dimx, dthe, colclamp, pabe;
    Context ctx[2];
};

extern State g_state;
extern std::uint32_t g_setup_generation;

void init();
// Render-owner admission for ordered, GIF-free field side metadata.
void state(ps2::state::Stream &s);
void reset();
void select_source_texture(unsigned context,const at1::hud_source::TextureSource &source);
at1::hud_source::TextureSource source_texture(unsigned context);
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned context);
void render_reset();
// Render-owner entry for a completed source-authored shape.
void render_screen(const screen_source::Draw &draw);
void render_surface(const ::at1::surface_resources::Turn &);

void reset_source_surfaces();
void vblank(bool start);

// A source-selected native picture. Display registers and video-memory
// addresses never cross the queue or select a renderer surface.
struct DisplayPicture {
    std::uint64_t native_color{};
    std::uint32_t width{},height{};
    explicit operator bool() const noexcept { return native_color && width && height; }
};
DisplayPicture display_picture();

bool display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool display(const DisplayPicture &picture, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
// Frame for hosts that draw the source-selected native picture themselves.
bool attach_window(int kind, void *display, std::uint64_t window, void *surface, std::uint32_t width, std::uint32_t height);
void resize_window(std::uint32_t width, std::uint32_t height);
const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency);
bool present();
bool present(const DisplayPicture &picture);
void start_thread();
void flush_and_wait();
void post_present();
std::uint32_t present_frame();  // the emulation frame the picture that is being presented belongs to (drawing thread)
// The render queue's current drawing interval, independent of the newer EE clock.
std::uint64_t input_source_frame() noexcept;
// Render-owner query of the required authored publication credits.
bool world_publication_waiting() noexcept;
int present_aspect();
std::uint64_t present_pointer_source();
std::uint32_t reset_source_timeline(std::uint64_t next_frame); // EE only; no implied support for wide state load // -1 inherited policy, 0 native4:3, 1 Hor+16:9; queued-frame-owned
Rendered render_pending(const std::function<void(const DisplayPicture &)> &on_present, double budget_ms);
double gpu_busy_ms();
std::uint64_t primitives_drawn();
void stats();

}
