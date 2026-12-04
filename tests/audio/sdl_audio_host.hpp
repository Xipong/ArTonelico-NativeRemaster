// Compile the desktop audio owner intact. Only crash reporting and the
// emulated frame clock are external to these dummy-device scenarios.
#include "window.cpp"

namespace ps2 {
std::uint64_t audio_fixture_frame{};
std::uint64_t frames_run() { return audio_fixture_frame; }
namespace crash {
void enter_thread(Thread) {}
int g_test_thread = -1;
void test_fire(Thread) { std::abort(); }
}
}
