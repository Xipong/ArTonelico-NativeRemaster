#pragma once

#include "cpu.hpp"
#include "ee_clock.hpp"
#include "at1_input_events.hpp"
#include "scripted_input.hpp"

#include <cstdint>
#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <span>
#include <vector>

namespace ps2 {

inline constexpr std::uint32_t kHandlerReturn = 0x00001000u;
inline constexpr std::uint32_t kIdle = 0x00001010u;

extern Cpu g_cpu;

struct Options {
    bool trace_syscalls = false;
    bool trace_io = false;
    bool trace_threads = false;
    bool pal = true;
    bool widescreen = false;
    unsigned language = 0;  // --language: the console's language the game reads (1 English ... 7 Portuguese); 0 leaves PS2_LANGUAGE in charge
    bool rate_forced = false;
    std::uint64_t max_frames = 0;
    std::string misses_path;
    std::string game_data_dir;
    bool trace_iop_modules = false;
    bool trace_iop_hle = false;
    std::string frames_dir;
    std::uint32_t frame_every = 60;
    std::vector<std::uint64_t> frame_capture_frames; // additional exact frames requested by --frame-at
    std::vector<Press> presses;
    std::vector<AxisPress> axis_presses;
    std::function<void()> on_vblank;
    std::string memcard_path;
    std::function<void()> on_memcard_saved;
    std::string save_state_path;
    std::uint64_t save_state_frame = 0;
    // for the keys of a window run (F5, F8, F9; docs/play-keys.md)

    std::string user_data_dir = ".";
    std::string command_line;                                  // what the runner was started with, for reports
    std::function<std::string(std::size_t lines)> recent_log;  // the host's copy of the log: its last lines ...
    std::function<std::string(std::size_t lines)> first_log;   // ... and its first lines
    std::function<void()> on_exit;                             // the window run is about to end the process
    // recording and replaying of the controller ports (docs/replay.md)
    bool auto_record = false;                                  // a window run records by itself (the host sets it; PS2_RECORD=0 or --no-record turns it off)
    std::string record_path;                                   // --record <file>: record from the start of this run into that file
    std::string replay_path;                                   // --replay <file>: play a recording headless and check it
    bool replay_continue = false;                              // --replay-continue: after a checkpoint that differs, play on to the end of the recording
    std::string load_state_path;                               // the state this run was started from (--load-state), for the recording's header
    // The console's clock as the game reads it (sceCdReadClock). 0: the host's clock. Otherwise: this many seconds (UTC) at emulated
    // time 0, and the clock then runs with the emulated time, so a recording and its replay show the game the same time
    std::uint64_t rtc_epoch = 0;                               // --rtc <seconds>; a recording writes it into its header and a replay takes it from there
};

extern Options g_options;

struct ThreadContext {
    Reg128 r[32];
    Reg128 hi, lo;
    std::uint32_t sa, pc;
    std::uint32_t f[32];
    std::uint32_t facc, fcr31;
};

void save_context(const Cpu &c, ThreadContext &t);
void load_context(Cpu &c, const ThreadContext &t);

std::uint64_t rtc_seconds();  // the clock the game reads, in seconds since 1970 (UTC), see Options::rtc_epoch
void set_budget(Cpu &c, std::int64_t cycles);
void schedule(int event, std::uint64_t at, std::function<void()> action);
std::uint64_t scheduled_at(int event);
bool preempt(Cpu &c);
bool advance_cadence_wait(Cpu &c);

bool has_code(std::uint32_t pc);
void raise_intc(unsigned cause);
void request_reschedule();
void request_iop_sync();
void sync_iop();

bool load_elf(const std::string &path, std::uint32_t &entry);
bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry);
void boot(std::uint32_t entry, const std::vector<std::string> &args);
// Host-only: retain the checked installed program, not a guest-supplied image.
bool arm_installed_restart(std::vector<std::uint8_t> image, const std::string &program);
// EE syscall, serviced only after the current generated call stack unwinds.
bool request_installed_restart(std::uint32_t path, std::uint32_t argc);
int run();
enum class SessionEnd { retain_ram, release_ram };
int run(SessionEnd end);
void halt(const std::string &reason);
bool save_state(const std::string &path);
bool load_state(const std::string &path);
bool load_state(const std::uint8_t *data, std::size_t size);
bool halted();
const std::string &halt_reason();
std::uint64_t frame_count();

struct WindowTarget {
    enum Kind { X11, Wayland, Win32 } kind = X11;
    void *display = nullptr;
    std::uint64_t window = 0;
    void *surface = nullptr;
    std::uint32_t width = 0, height = 0;
};

// Lets the native GPU renderer present straight to the game's window.
bool attach_window(const WindowTarget &target);
// The window owner observes the accepted policy after attach or surface replacement.
int window_present_mode();
void resize_window(std::uint32_t width, std::uint32_t height);
// Window/render owner only. Drawable dimensions are in physical pixels. Returns
// nullptr on success; a rejected request leaves the previous GPU state active.
const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency);
void init_graphics();
void start_render_thread(bool live_scene=false);
std::uint64_t pin_latest_scene();
// Publish earlier messages from the EE producer into the render queue.
void publish_render_work();
// Called by the render owner after the EE producer has stopped.
void report_render_statistics();
void post_present();
std::uint32_t picture_frame();  // the emulation frame of the picture render_pending is presenting now
struct SourceQueueProgress { std::uint64_t pending, consumed; bool observation; };
SourceQueueProgress source_queue_progress() noexcept; // render owner only
struct SceneRequest {
    // Zero selects each exact observation for capture, audit or headless work.
    std::uint64_t through{};
    bool maintenance{};
};
enum class Rendered { idle, presented, busy, waiting, waiting_gpu };
inline bool render_waiting(Rendered state) noexcept {
    return state==Rendered::waiting || state==Rendered::waiting_gpu;
}
inline constexpr auto gpu_fence_poll_interval=std::chrono::microseconds(250);
// Install the FIFO consumer role and graphics crash attribution on its owner.
void enter_render_thread();
Rendered render_pending(bool surface, const std::function<void()> &before_present, double budget_ms,
                        SceneRequest request={});
std::uint32_t render_wake_ticket();
void wait_render_work(int timeout_ms, std::uint32_t observed_wake);
bool wait_render_deadline(std::chrono::steady_clock::time_point deadline,
                          std::uint32_t observed_wake, bool held_marker);
void wake_render_thread();
std::uint64_t frames_run();
std::uint64_t primitives_drawn();
// pad 0 is the first controller port, pad 1 the second, which starts unplugged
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
std::uint16_t pad_rumble(int pad = 0);
// The pad state set above goes on to the controller ports at a frame boundary; a test with no frames calls this to take it over now.
void latch_pads_now();
void set_audio_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink);
// Producer-owner reset/load notification, independent of UI save/load notices.
// The host requests a nonblocking discard of its output queue and fade history.
void set_audio_discontinuity_sink(std::function<void()> sink);
// Writes the memory card file if the game changed the card since the last write; call it wherever the game can end. hurry: do not wait
// long for the card (Ctrl+C, a crash).
// False means the current card could not be durably published.
bool flush_memory_card(bool hurry = false);
bool memory_card_write_failed() noexcept;
// A copy of the memory card as the game sees it now (the file may be up to 50 frames behind). false when no card is in use. With
// wait false the card is given up after a moment if a card command holds it.
bool memory_card_image(std::vector<std::uint8_t> &out, bool wait);
// For a crash handler (runtime/src/iop/sio2.cpp): the newest card goes to "<card>.crash.ps2" beside the card file, never over it.
// Returns 0 when the card had not changed since it was last written, 1 when the copy was written (`where`, if not null, names it),
// 2 when the card was busy, 3 when the copy could not be written. It prints nothing.
int save_memory_card_after_crash(const char **where);

// --- Keys of a window run (docs/play-keys.md): F5 quick save, F8 quick load, F9 problem report ---
enum class QuickKey { save, load, report };
// Asks for it; any thread may call this. The emulation does the work at the next frame boundary.
void quick_request(QuickKey key);
// What the player should be told. kind: 0 working on it, 1 saved, 2 loaded, 3 report written, 4 trouble. Returns the newest message
// that was not taken yet.
struct QuickNotice {
    std::string text;
    int kind = 0;
    QuickKey key = QuickKey::report;
    std::string_view russian_text; // The player message has static storage.
    bool show_on_picture() const { return kind > 0 && key != QuickKey::report; }
};
bool quick_notice(QuickNotice &notice);
// A blocking filesystem call cannot be cancelled portably. When true,
// the process owner must use process exit rather than join/destroy the writer.
bool quick_file_shutdown_failed() noexcept;
// The window thread calls this in its loop: a request the emulation does not answer (the game hangs inside the runner) is given up
// after a few seconds, and an F9 is then answered from the window thread, without a save state.
void quick_watchdog();
// A subdirectory of the user data directory for saves, reports or logs.
std::string quick_folder(const char *kind);
// The newest quick save, "" when there is none (--load-state newest).
std::string quick_newest_state();

// --- Recording and replaying of the controller ports (docs/replay.md) ---
// Pads: the host (window, web, tests) tells the pad state through the set_pad_* functions above; the emulation takes it over at the
// next frame boundary, the same for every run. The recording notes what was taken over, so a replay can give the game the same.
// replay_begin reads the file named by --replay (false and a message when it cannot); replay_active is true during such a run.
bool replay_begin();
bool replay_active();
// 0 = same to the end, 3 = the game went another way, 4 = the game ended before the recording did, 5 = the file could not be used
int replay_status();
// A recording of this run from its start (after --load-state, else from power-on); main calls it once before run().
void record_begin_run();

}
