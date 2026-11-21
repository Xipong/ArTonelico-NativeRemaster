// Exercise the host's trace opt-in and the clock callback it hands to the adapter.
#include "at1_audio_trace.hpp"
#include "ps2/audio_clock.hpp"
#include "ps2/os.hpp"
#include <cassert>

namespace music = ps2::at1_native_music;
static music::ClockProbe registered{};
bool music::configure_trace(std::string_view elf, ClockProbe probe) {
    assert(elf == "loaded-elf" && probe);
    registered = probe;
    return true;
}
namespace ps2 {
std::uint64_t now() { return 7123; }
std::uint64_t frame_count() { return 61; }
}
music::ClockSnapshot music_trace_pipe_clock() noexcept {
    music::ClockSnapshot value{};
    value.pipe_valid = true;
    value.played_frames = 371;
    return value;
}

int main(int argc, char **argv) {
    assert(argc == 4);
    const std::filesystem::path data_dir = argv[1];
    const std::string_view verified_loaded_elf_sha256 = "loaded-elf";
    struct { bool active; } original_cue_exit{std::string_view(argv[2]) == "1"};
    struct { std::filesystem::path path; } music_trace;
#include "music_clock_host.inc"
    const bool expected = std::string_view(argv[3]) == "1";
    assert(bool(registered) == expected && ps2::audio_clock::enabled() == expected);
    if (registered) {
        assert(music_trace.path == data_dir / "diagnostics/native-music-trace.json");
        ps2::audio_clock::accepted(1, 64, 32, 900);
        const auto c = registered();
        assert(c.timeline_valid && c.ee_ticks == 7123 && c.video_frame == 61);
        assert(c.pipe_valid && c.played_frames == 371);
        assert(c.adma_valid && c.adma_accepted[1] == 64 && c.adma_iop_cycles == 900);
    }
}
