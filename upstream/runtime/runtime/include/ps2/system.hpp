#pragma once
#include "ps2/machine.hpp"
#include "at1_input_events.hpp"

namespace ps2 {

struct Options : MachineOptions {
    std::string game_data_dir;
    std::string user_data_dir = ".";
};

bool advance_cadence_wait(Cpu &c);
// Host-only: retain the checked installed program, not a guest-supplied image.
bool arm_installed_restart(std::vector<std::uint8_t> image, const std::string &program);
// EE syscall, serviced only after the current generated call stack unwinds.
bool request_installed_restart(std::uint32_t path, std::uint32_t argc);
enum class SessionEnd { retain_ram, release_ram };
int run(SessionEnd end);

struct WindowTarget {
    enum Kind { X11, Wayland, Win32 } kind = X11;
    void *display = nullptr;
    std::uint64_t window = 0;
    void *surface = nullptr;
    std::uint32_t width = 0, height = 0;
};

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
struct SourceQueueProgress { std::uint64_t pending, consumed; bool observation; };
SourceQueueProgress source_queue_progress() noexcept; // render owner only
struct SceneRequest {
    // Zero selects each exact observation for capture, audit or headless work.
    std::uint64_t through{};
    bool maintenance{};
};
// Install the FIFO consumer role and graphics crash attribution on its owner.
void enter_render_thread();
Rendered render_pending(bool surface, const std::function<void()> &before_present, double budget_ms,
                        SceneRequest request={});
bool wait_render_deadline(std::chrono::steady_clock::time_point deadline,
                          std::uint32_t observed_wake, bool held_marker);

// Host adapters submit accepted edges; native consumers receive the exact ordered
// frame. The original controller adapter projects it once per simulation tick.
void submit_native_input(::at1::input::Event event);
void revoke_native_input(::at1::input::Source source, int port);
void reset_native_input();
::at1::input::Frame native_input_frame();
// Take the keyboard-only movie intent from the current simulation tick.
bool take_native_movie_skip();
bool native_input_replaying();
void set_pad_buttons(std::uint16_t pressed, int pad = 0);
void set_pad_axis(int axis, std::uint8_t value, int pad = 0);
void set_pad_pressure(int button, std::uint8_t value, int pad = 0);
void set_pad_connected(int pad, bool connected);

} // namespace ps2
