// Compile the desktop audio owner intact. Only crash reporting and the
// emulated frame clock are external to these dummy-device scenarios.
#include "window/audio.cpp"
using namespace host_window;

namespace ps2 {
std::uint64_t audio_fixture_frame{};
std::uint64_t frames_run() { return audio_fixture_frame; }
namespace crash {
void enter_thread(Thread) {}
}
}
