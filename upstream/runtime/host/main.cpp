#include "runner/session.hpp"
#include "build_identity.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_scene_trace.hpp"
#include "ps2/disc.hpp"
#include "game_data_boot.hpp"
#include "ps2/os.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "at1_text_overlay.hpp"
#include "at1_retail_elf.hpp"
#include "at1_text_bootstrap.hpp"
#include "at1_ui_text.hpp"
#include "at1_texture_labels.hpp"
#include "at1_widescreen.hpp"
#include "at1_fastboot.hpp"
#include "at1_native_resources.hpp"
#include "at1_native_music.hpp"
#include "ps2/native_lossless_game.hpp"
#include "music_capture_file.hpp"
#include "input/desktop/coordinator.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_scene_capture.hpp"

namespace ps2::renderer::at1_fmv {void prepare_subtitle_source() noexcept;}

#include "window.hpp"
#include "../runtime/src/render/gpu/gpu.hpp"
#ifdef PS2_PROFILE
#include "at1_profile.hpp"
#endif

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <stdexcept>
#include <string_view>
#include <sstream>
#include <system_error>
#include <vector>

void register_generated_code();

namespace {

int usage() {
    std::fputs("audio outputs: ArTonelico.exe --list-audio-devices\n"
               "pack check: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n", stderr);
    return host_runner::usage("GAME_DATA_DIR", "[--skip-title-opening] [--user-data dir]");
}

}  // namespace

static int run_game(int argc, char **argv) {
    const ps2::tail_trace::DeferEvents tail_events;
    // Vblank advances the EE tick just before kPresent seals the open source.
    ps2::scene_trace::start([] { return ps2::frame_count()+1; });
    using BootClock = std::chrono::steady_clock;
    const bool boot_profile = ps2::os::env("AT1_BOOT_PROFILE") == "1";
    const auto host_entry = BootClock::now();
    const auto boot_mark = [boot_profile](const char *stage, BootClock::time_point at = BootClock::now()) {
        if (boot_profile) std::fprintf(stderr, "[boot-profile] stage=%s ns=%lld\n", stage,
            static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                at.time_since_epoch()).count()));
    };
    host_runner::initialize();
    if (auto result = host_runner::audio_command(argc, argv, usage, host_window::list_audio_outputs))
        return *result;
    // Pack diagnostics need no disc, translated game, SDL or audio device.
    if (argc >= 2 && (std::string_view(argv[1]) == "--check-music-pack" || std::string_view(argv[1]) == "--check-music-pack-deep")) {
        if (argc != 3) { std::fputs("usage: ArTonelico.exe --check-music-pack[-deep] manifest.txt\n", stderr); return 2; }
        return ps2::iop::native_music::inspect_game_lossless_pack(ps2::os::path(argv[2]), std::cout, std::string_view(argv[1]) == "--check-music-pack-deep");
    }
    if (argc < 2 || argv[1][0] == '-') return usage();
    const auto install_dir = ps2::os::path(argv[1]);
    host_runner::Launch launch(ps2::g_options, ps2::host::game_program);
    std::string user_dir = ".";
    bool skip_title_opening = false;
    if (!launch.parse(argc, argv, 2, [&](std::string_view flag, int &i) {
            if (flag == "--skip-title-opening") skip_title_opening = true;
            else if (flag == "--user-data" && i + 1 < argc) user_dir = argv[++i];
            else return false;
            return true;
        })) return usage();
    const bool capture = launch.capturing(!ps2::os::env("PS2_PRESENT_CAPTURE_FRAMES").empty() ||
                                         !ps2::os::env("PS2_GPU_SCENE_AUDIT").empty());
    if (user_dir.empty()) return usage();
    if (const int error = host_runner::configure(launch, user_dir, argv[0], capture, usage)) return error;
    const auto &data_dir = launch.data_dir;
    const auto &load_path = launch.load_path;
    const bool window = launch.window;
    ps2::g_options.game_data_dir = ps2::os::utf8(install_dir);
    // stderr can be redirected twice during startup (GUI and log copy).
    // Keep the entry timestamp, but emit it into the same log as Present.
    boot_mark("host-enter", host_entry);
    ps2::host::log_build_identity(stderr);

    // The expensive UNC/RPK admission and the native Vulkan compiler are
    // independent. Keep restored/diagnostic sessions on their existing
    // startup ordering; ordinary cold starts join before any game consumer.
    bool overlap_mount = window && load_path.empty() && ps2::g_options.replay_path.empty() && !capture;
    const auto mount_synchronously = [&] {
        boot_mark("mount-begin");
        if (!ps2::host::open_game_data(install_dir)) {
            std::fprintf(stderr, "[game-data] cannot mount %s\n", argv[1]);
            return false;
        }
        boot_mark("mount-ready");
        return true;
    };
    if (!overlap_mount && !mount_synchronously()) return 1;
    // Subtitle validation borrows the published mount, not the private candidate.
    std::future<void> subtitle_prepare;
    const auto prepare_subtitles = [&] {
        const auto *subtitle_pack=std::getenv("PS2_AT1_MOVIE_SUBTITLES");
        if (window && subtitle_pack && *subtitle_pack) {
            try {
                subtitle_prepare=std::async(std::launch::async, ps2::renderer::at1_fmv::prepare_subtitle_source);
                return;
            } catch (const std::system_error &) {}
        }
        ps2::renderer::at1_fmv::prepare_subtitle_source();
    };
    if (!overlap_mount) prepare_subtitles();

    const auto read_boot = [boot_mark](const ps2::disc::PreparedInstallation *source = nullptr) {
        boot_mark("elf-read-begin");
        auto bytes = ps2::host::read_boot(source ? source->program() :
            ps2::disc::open_native_file(ps2::host::game_program));
        boot_mark("elf-read-ready");
        return bytes;
    };
    std::future<std::vector<std::uint8_t>> boot_read;
    std::vector<std::uint8_t> boot_bytes;
    std::optional<ps2::RetailElf> retail_elf;
    std::optional<std::uint32_t> boot_entry;
    const auto load_boot = [&] {
        if (boot_entry) return 0;
        try {
            if (!retail_elf) {
                boot_bytes = boot_read.valid() ? boot_read.get() : read_boot();
                retail_elf.emplace(boot_bytes);
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr, "[game-data] installed boot.elf read failed: %s\n", error.what());
            return 2;
        }
        std::uint32_t entry = 0;
        if (!ps2::load_elf(boot_bytes, entry)) {
            std::fputs("cannot load installed boot.elf\n", stderr);
            return 1;
        }
        boot_entry = entry;
        return 0;
    };
    // The text worker joins before its borrowed boot bytes are destroyed.
    std::optional<ps2::at1_text::PreparedText> prepared_text;
    const auto bind_text = [&retail_elf, &prepared_text, boot_mark] {
        boot_mark("text-bind-begin");
        std::string error;
        const ps2::at1_text::ColdTextElf source(*retail_elf);
        const bool ok = prepared_text ?
            ps2::at1_text::install_prepared(std::move(*prepared_text), source, error) :
            ps2::at1_text::configure_from_environment(source, error);
        boot_mark("text-bind-end");
        return std::pair(ok, std::move(error));
    };
    std::future<std::pair<bool, std::string>> text_prepare;
    const auto start_boot_read = [&] {
        try { boot_read = std::async(std::launch::async, read_boot, nullptr); }
        catch (const std::system_error &) {} // use the normal synchronous read
    };
#ifdef _WIN32
    if (window && !overlap_mount) start_boot_read();
#endif

    if (window && !open_window(launch.fullscreen)) return 1;
    if (window) boot_mark("window-ready");
    // SDL settings/environment are stable now. The private mount worker never
    // mutates EE, the current disc, UI state or a renderer object. It has
    // exclusive use of the immutable image and text candidate until get().
    // This future joins before those locals die, including attach failures.
    std::future<ps2::disc::PreparedInstallation> prepared_mount;
    if (overlap_mount) {
        boot_mark("mount-begin");
        try {
            prepared_mount = std::async(std::launch::async,
                [directory=ps2::os::utf8(install_dir), boot_mark, read_boot,
                 &boot_bytes, &retail_elf, &prepared_text] {
                    auto prepared=ps2::disc::prepare_installation(directory);
                    boot_mark("mount-prepared");
                    if (!prepared) return prepared;
                    // Authenticate exactly the bytes the owner will load. No
                    // second open or borrowed view of the current mount.
                    boot_bytes = read_boot(&prepared);
                    retail_elf.emplace(boot_bytes);
                    boot_mark("elf-checked");
                    if (!retail_elf->bytes().empty() && ps2::at1_text::requested()) {
                        boot_mark("story-prepare-begin");
                        prepared_text = ps2::at1_text::prepare_from_environment(
                            ps2::at1_text::ColdTextElf(*retail_elf),
                            [&prepared](std::string_view name, std::size_t limit) {
                                return prepared.named_resource(name, limit);
                            });
                        boot_mark("story-prepare-end");
                    }
                    return prepared;
                });
        } catch (const std::system_error &) {
            overlap_mount=false;
            if (!mount_synchronously()) return 1;
            prepare_subtitles();
            start_boot_read();
        }
    }
    // Called on the SDL/initialization owner after Vulkan is ready, before
    // creating the graphics or EE worker. No partial installation escapes.
    const auto finish_window_startup = [&]() -> int {
        if (!prepared_mount.valid()) return 0;
        boot_mark("graphics-attached");
        ps2::disc::PreparedInstallation installation;
        try {
            installation = prepared_mount.get();
        } catch (const std::exception &error) {
            std::fprintf(stderr, "[game-data] installed boot.elf read failed: %s\n", error.what());
            return 2;
        }
        if (!ps2::disc::publish_installation(std::move(installation))) {
            std::fprintf(stderr, "[game-data] cannot mount %s\n", argv[1]);
            return 1;
        }
        boot_mark("mount-ready");
        prepare_subtitles();
        return 0;
    };
    register_generated_code();
    const auto emulate = [&]() -> int {
        boot_mark("graphics-ready");
        if (subtitle_prepare.valid()) subtitle_prepare.get();
        ps2::crash::enter_thread(ps2::crash::Thread::Game);  // the emulation thread (named again in ps2::run, the same name)
        if (const int error = load_boot()) return error;
#ifdef _WIN32
        if (overlap_mount && ps2::at1_text::requested()) {
            // Install only after checked load_elf: publishing earlier would
            // arm the warm-reload refusal against our own first ELF.
            try { text_prepare = std::async(std::launch::async, bind_text); }
            catch (const std::system_error &) {}
        }
#endif
        std::string text_error;
        if (retail_elf->bytes().empty() ||
            !ps2::at1_desktop_pointer::session().bind_cold_boot(ps2::at1_pointer::retail_sha256)) {
            std::fprintf(stderr, "[at1-pointer] actual boot ELF binding failed\n");
            return 2;
        }
        const auto verified_loaded_elf_sha256 = ps2::at1_pointer::retail_sha256;
        boot_mark("ee-elf-bound");
        const auto resource_path = install_dir / "fonts.at1res";
        if (!ps2::at1_native_resources::session().configure(resource_path, verified_loaded_elf_sha256, text_error))
            std::fprintf(stderr, "[at1-resource] original fallback: %s\n", text_error.c_str());
        // The archive owner admits the source per cue and owns its clock and gain.
        struct LosslessExit {
            ~LosslessExit() {
                const auto stats=ps2::at1_native_music::archive_replacement;
                if(stats.enabled)std::fprintf(stderr, "[at1-music] replacement accepted headers=%llu blocks=%llu frames=%llu rejected=%llu\n",
                    static_cast<unsigned long long>(stats.headers),static_cast<unsigned long long>(stats.blocks),
                    static_cast<unsigned long long>(stats.frames),static_cast<unsigned long long>(stats.rejected));
                ps2::iop::native_music::disable_game_lossless();
            }
        } lossless_exit;
        if (const auto manifest = ps2::os::env("AT1_LOSSLESS_MUSIC"); !manifest.empty()) {
            try {
                const bool enabled = ps2::iop::native_music::configure_game_lossless(
                    verified_loaded_elf_sha256, ps2::os::path(manifest));
                std::fprintf(stderr, "[at1-music] lossless pack %s; source-bound loops use validated V3 metadata\n",
                    enabled ? "configured (per-track admission required)" : "rejected, original fallback");
            } catch (const std::exception &e) {
                ps2::iop::native_music::disable_game_lossless();
                std::fprintf(stderr, "[at1-music] lossless pack error, original fallback: %s\n", e.what());
            }
        }
        // The launcher supplies this only explicitly; inherited PS2_* is stripped.
        struct OriginalCueExit {
            bool active=false;
            ~OriginalCueExit() {
                if(!active)return;
                const auto s=ps2::at1_native_music::original_cue_witness_stats();
                ps2::at1_native_music::disable_original_cue_witness();
                if(s.require_native_adx)
                    std::fprintf(stderr,"[at1-music-cue] consumed native ADX blocks=%llu\n",
                        static_cast<unsigned long long>(s.native_adx_blocks));
                std::fprintf(stderr,
                    "[at1-music-cue] archive=0 member=%u starts=%llu headers=%llu blocks=%llu frames=%llu "
                    "nonzero_frames=%llu stops=%llu rejected=%llu invalidated=%llu; original PCM only\n",
                    unsigned(s.member),static_cast<unsigned long long>(s.starts),static_cast<unsigned long long>(s.headers),
                    static_cast<unsigned long long>(s.blocks),static_cast<unsigned long long>(s.frames),
                    static_cast<unsigned long long>(s.nonzero_frames),static_cast<unsigned long long>(s.stops),
                    static_cast<unsigned long long>(s.rejected),static_cast<unsigned long long>(s.invalidated));
            }
        } original_cue_exit;
        const bool strict_native_adx=ps2::os::env("PS2_AT1_QA_REQUIRE_NATIVE_ADX")=="1";
        const auto requested_cue=ps2::os::env("PS2_AT1_QA_ORIGINAL_MUSIC_CUE");
        if(strict_native_adx&&requested_cue.empty()) {
            std::fprintf(stderr,"[at1-music-cue] strict ADX requires an explicitly selected member\n");
            return 2;
        }
        if (const auto &requested=requested_cue; !requested.empty()) {
            std::uint32_t member{};
            const auto last=requested.data()+requested.size();
            const auto result=std::from_chars(requested.data(),last,member);
            if(result.ec!=std::errc{}||result.ptr!=last||member>0x7fffffffu||
               !ps2::os::env("AT1_LOSSLESS_MUSIC").empty()||
               !ps2::at1_native_music::configure_original_cue_witness(verified_loaded_elf_sha256,member,strict_native_adx)) {
                std::fprintf(stderr,"[at1-music-cue] invalid member, soundtrack override or source mismatch\n");
                return 2;
            }
            original_cue_exit.active=true;
        }
        // Diagnostic opt-in, fixed owned userdata destination, never PCM routing.
        // Configure/export execute on this EE owner, outside run(), including
        // --load/replay and exception exits. No producer-time I/O.
        struct MusicTraceExit {
            std::filesystem::path path;
            ~MusicTraceExit() {
                ps2::at1_native_music::disable_trace();
                if (path.empty()) return;
                try {
                    std::ostringstream out;
                    ps2::at1_native_music::write_trace_json(out);
                    if (!out) throw std::runtime_error("cannot serialize music trace");
                    ps2::host::write_music_capture_new(path,out.str());
                } catch (const std::exception &e) {
                    std::fprintf(stderr, "[at1-music] diagnostic export failed: %s\n", e.what());
                }
            }
        } music_trace;
        const bool trace_music = original_cue_exit.active || ps2::os::env("AT1_NATIVE_MUSIC_TRACE") == "1";
        if (trace_music) {
            const auto dir = data_dir / "diagnostics";
            const auto path = dir / "native-music-trace.json";
            if (std::filesystem::is_symlink(dir) || std::filesystem::exists(path) || std::filesystem::is_symlink(path)) {
                std::fprintf(stderr, "[at1-music] diagnostic path exists/unsafe; move previous trace first\n");
                return 2;
            }
            std::filesystem::create_directories(dir);
            if (!ps2::at1_native_music::configure_trace(verified_loaded_elf_sha256, +[]() noexcept {
                ps2::at1_native_music::ClockSnapshot clock{};
                clock = music_trace_pipe_clock();
                const auto adma=ps2::audio_clock::snapshot();
                clock.adma_valid=adma.valid;clock.adma_epoch=adma.epoch;
                clock.adma_iop_cycles=adma.iop_cycles;
                clock.spu_output_frames=adma.output_frames;clock.spu_sink_frames=adma.sink_frames;
                clock.adma_accepted=adma.accepted;clock.adma_consumed=adma.consumed;clock.adma_queued=adma.queued;
                clock.adma_padding=adma.padding;clock.adma_discarded=adma.discarded;
                clock.timeline_valid = true;
                clock.ee_ticks = ps2::now();
                clock.video_frame = ps2::frame_count();
                return clock;
            })) return 2;
            music_trace.path = path;
        }
        ps2::at1_battle_pointer::set_hooks({
            [](ps2::Cpu &c, ps2::at1_battle_pointer::Seam seam) {
                if (seam==ps2::at1_battle_pointer::Seam::actor_reset)
                    ps2::at1_scene_capture::battle_body::retire(c.r[4].w[0]);
                ps2::at1_desktop_pointer::session().battle_observe(c, seam, ps2::guest_source_ram());
            },
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_pressed(c, ps2::writable_guest_source_ram(), original);
            },
            ps2::kernel::set_battle_target_pointer_focus,
            [](ps2::Cpu &c, std::uint32_t original) {
                return ps2::at1_desktop_pointer::session().selector_pressed(c, ps2::writable_guest_source_ram(), original, true);
            },
            [](ps2::Cpu &c,std::uint32_t original,bool down){
                return ps2::at1_desktop_pointer::session().battle_navigation_pressed(c,ps2::guest_source_ram(),original,down);
            },
            [](ps2::Cpu &c,std::uint32_t original,std::uint32_t pc){
                return ps2::at1_desktop_pointer::session().battle_ring_read(c,ps2::guest_source_ram(),original,pc);
            },
            [](const ps2::at1_battle_pointer::BodyDraw &draw) {
                ps2::at1_desktop_pointer::session().battle_body_draw(draw,ps2::guest_source_ram());
            },
            [](const ps2::at1_battle_pointer::PrimitiveDraw &draw) {
                ps2::at1_desktop_pointer::session().battle_primitive_draw(draw,ps2::guest_source_ram());
            },
            [](unsigned stack,unsigned primitive) {
                return ps2::at1_desktop_pointer::session().battle_icon_hovered(stack,primitive,ps2::guest_source_ram());
            }
        });
        std::fprintf(stderr, "[at1-pointer] source-bound desktop coordinator enabled; Attack and single living enemy target click supported; other targets use keyboard/controller\n");
        const bool opening_cold = load_path.empty() && ps2::g_options.replay_path.empty();
        if (skip_title_opening && !opening_cold) {
            std::fprintf(stderr, "[at1-fastboot] startup refused: cold process without replay/state required\n");
            return 2;
        }
        // A replay starts with the same authenticated Circle alias. Only
        // its validated power-on header may request the automatic Start.
        if (load_path.empty()) {
            if (!ps2::at1_fastboot::session().bind_cold_boot(*retail_elf, ps2::guest_source_ram(),
                                                         text_error, skip_title_opening)) {
                std::fprintf(stderr, "[at1-fastboot] startup binding refused: %s\n", text_error.c_str());
                return 2;
            }
            std::fprintf(stderr, "[at1-fastboot] source-bound title opening %s; normal speed and story movies unchanged\n",
                         skip_title_opening ? "automatic skip armed" : "confirm-to-Start alias enabled");
        }
        if (ps2::g_options.widescreen) {
            // Authenticate the original source producers before enabling the
            // native view. Binding and camera observations never patch EE data.
            if (!ps2::at1_widescreen::session().bind_cold_boot(*retail_elf, text_error)) {
                std::fprintf(stderr, "[at1-wide] startup refused: %s\n", text_error.c_str());
                return 2;
            }
            std::fprintf(stderr, "[at1-wide] native Hor+ view enabled; original camera matrices and source data remain unchanged\n");
        } else if (window && opening_cold) {
            // The authored field HUD is a window layer even in classic 4:3.
            // Binding does not activate Hor+, its frame owner, or GS edits.
            if (!ps2::at1_widescreen::session().bind_encounter_cold_boot(*retail_elf, text_error))
                std::fprintf(stderr, "[at1-encounter-source] classic startup fallback: %s\n", text_error.c_str());
        }
        // Bind text, UI and names to the already loaded ELF and the installed
        // RPK, never to a separately extracted directory or a second ELF read.
        const auto [text_ok, reason] = text_prepare.valid() ? text_prepare.get() : bind_text();
        if (!text_ok) {
            std::fprintf(stderr, "[at1-text] startup refused: %s\n", reason.c_str());
            return 2;
        }
        if (!load_path.empty() && (ps2::at1_text::state_requires_cold_boot() || ps2::at1_widescreen::session().enabled())) {
            std::fprintf(stderr, "[at1-text] startup state loading requires a new cold process; memory cards unchanged\n");
            return 2;
        }
        retail_elf.reset();
        if (!ps2::arm_installed_restart(std::move(boot_bytes), ps2::host::game_program)) {
            std::fputs("[ee] cannot bind the authenticated installed restart program\n", stderr);
            return 2;
        }
        boot_mark("ee-boot");
        host_runner::Session session;
        session.trace_audio = trace_music;
        if (skip_title_opening) session.boot_mode = ps2::at1_fastboot::kAutomaticOpening;
        session.restore_boot_mode = [](std::string_view mode) {
            return ps2::at1_fastboot::session().restore_boot_mode(mode);
        };
        session.prepare_labels = []([[maybe_unused]] bool windowed) {
            ps2::at1_ui_text::prepare_label_font();
#ifdef _WIN32
            if (windowed) ps2::at1_texture_labels::prepare_selected_catalog();
#endif
        };
        session.completed = [&](int status) {
            if(strict_native_adx&&status==0&&(!ps2::at1_native_music::original_cue_witness.native_adx_blocks ||
                                              ps2::at1_native_music::original_cue_witness.rejected))
                throw std::runtime_error("the chosen archive cue did not qualify as native ADX playback");
            if (ps2::at1_text::requested()) ps2::at1_text::report();
            if (ps2::at1_fastboot::session().state_requires_cold_boot()) {
                std::fprintf(stderr, "[at1-fastboot] skip_requests=%u cleanups_seen=%u\n",
                    ps2::at1_fastboot::session().skip_requests(), ps2::at1_fastboot::session().cleanups_seen());
            }
            ps2::at1_fastboot::session().cancel();
            if (ps2::at1_widescreen::session().enabled())
                std::fprintf(stderr, "[at1-wide] scene_3d_observations=%llu scene_2d_observations=%llu\n",
                    static_cast<unsigned long long>(ps2::at1_widescreen::session().observation_3d_hits()),
                    static_cast<unsigned long long>(ps2::at1_widescreen::session().observation_2d_hits()));
        };
        session.aborted = [] { if (ps2::at1_text::requested()) ps2::at1_text::report(); };
#if defined(PS2_PROFILE) && defined(_WIN32)
        session.start_trace = start_at1_ee_cpu_trace;
        session.write_trace = write_at1_ee_cpu_trace;
#endif
        return session.run(launch, *boot_entry);
    };
    if (window) {
#ifdef _WIN32
        if (!overlap_mount && load_path.empty() && ps2::g_options.replay_path.empty() && ps2::at1_text::requested()) {
            // The checked load must complete before text can arm warm-reload refusal.
            if (const int error = load_boot()) return error;
            try {
                text_prepare = std::async(std::launch::async, bind_text);
            } catch (const std::system_error &) {} // the game-thread bind remains required
        }
#endif
        host_runner::log_machine();
        return run_window(emulate, finish_window_startup);
    }
    host_runner::Headless render;
    render.publish = ps2::publish_render_work;
    if (ps2::g_options.frames_dir.empty()) render.profile_pending = ps2::renderer::profile_report_pending;
    render.wait_for_progress = [](ps2::Rendered state, std::uint32_t ticket) {
        if (!ps2::render_waiting(state)) return;
        const auto interval = state == ps2::Rendered::waiting_gpu ? ps2::gpu_fence_poll_interval : std::chrono::milliseconds(4);
        const auto deadline = std::chrono::steady_clock::now() + interval;
        if (!ps2::wait_render_deadline(deadline, ticket, true)) std::this_thread::sleep_until(deadline);
    };
    render.shutdown = [] {
        ps2::disc::report_archive_stats();
        ps2::report_render_statistics();
        ps2::renderer::gpu::shutdown();
        ps2::tail_trace::finish_events(stderr);
    };
    return host_runner::run_headless(emulate, render);
}

#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
namespace port {
int embedded_start(int (*run_game)(int, char **), bool (*check_music_pack)(const std::filesystem::path &));
}
int main() {
    return port::embedded_start(+[](int argc, char **argv) {
        struct FlushLog { ~FlushLog() { host_runner::g_log.stop(); } } flush_log;
        return run_game(argc, argv);
    }, +[](const std::filesystem::path &manifest) {
        // Share the normal read-only catalog and candidate checks. Full PCM
        // verification remains opt-in; playback authenticates each live cue.
        std::ostringstream report;
        return ps2::iop::native_music::inspect_game_lossless_pack(manifest, report) == 0;
    });
}
#else
int main(int argc, char **argv) {
    return host_runner::native_main(argc, argv, run_game);
}
#endif
