// Compile the desktop audio owner intact. The dummy-device scenarios feed
// the pipe directly, without registering a game or an emulation thread.
#include "window/audio.cpp"
#include "window/audio_menu.cpp"
using namespace host_window;

namespace ps2 {
// Windows linkers can retain initialize_audio even when a test drives the
// SDL owner directly. No test in this fixture may install a guest sink.
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)>) { std::abort(); }
void set_audio_discontinuity_sink(std::function<void()>) { std::abort(); }
std::uint64_t audio_fixture_frame{};
std::uint64_t frames_run() { return audio_fixture_frame; }
namespace crash {
void enter_thread(Thread) {}
}
}
