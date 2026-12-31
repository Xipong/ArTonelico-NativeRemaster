#pragma once
#include "ps2/machine.hpp"
#include "ps2/sio2_ports.hpp"
#include "ps2/scene_presentation.hpp"
#include "at1_input_events.hpp"
#include <array>

namespace ps2 {

struct Options : MachineOptions {
    std::string game_data_dir;
};

bool advance_cadence_wait(Cpu &c);
// Host-only: retain the checked installed program, not a guest-supplied image.
class RetailElf;
bool load_installed_program(const RetailElf &image, std::uint32_t &entry);
bool arm_installed_restart(const RetailElf &image, const std::string &program);
// EE syscall, serviced only after the current generated call stack unwinds.
bool request_installed_restart(std::uint32_t path, std::uint32_t argc);
// The window owner observes the accepted policy after attach or surface replacement.
int window_present_mode();
// Window/render owner only. Drawable dimensions are in physical pixels. Returns
// nullptr on success; a rejected request leaves the previous GPU state active.
const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency);
void start_render_thread(bool live_scene=false);
std::uint64_t pin_latest_scene();
// Publish earlier messages from the EE producer into the render queue.
void publish_render_work();
// Called by the render owner after the EE producer has stopped.
void report_render_statistics();
Rendered render_pending(bool surface, double budget_ms, SceneRequest request={});
bool wait_render_deadline(std::chrono::steady_clock::time_point deadline,
                          std::uint32_t observed_wake, bool held_marker);

// Host adapters submit accepted edges; native consumers receive the exact ordered
// frame. The original controller adapter projects it once per simulation tick.
void submit_native_input(::at1::input::Event event);
void revoke_native_input(::at1::input::Source source, int port);
// After a timeline change the dispatcher may still own held keys without
// a new SDL edge. Supply each physical source separately after polling.
void resample_native_buttons(std::uint32_t desktop, std::uint32_t navigation,
                             const std::array<std::uint32_t, 2> &controllers);
::at1::input::Frame native_input_frame();
// Take the keyboard-only movie intent from the current simulation tick.
bool take_native_movie_skip();
bool native_input_replaying();
void set_pad_buttons(std::uint16_t pressed, int pad = 0);
// Analog sample and physical connection only. Buttons belong to the ordered timeline.
void publish_pad(int port, const PadSample &sample);

} // namespace ps2
