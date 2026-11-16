// Actual production GIF state/probes. No packet submission, game or GPU.
#include "gs/gif.cpp"
#include <iostream>
#include <stdexcept>
int main() {
    using namespace ps2::gif;
    unsigned checks = 0;
    const auto check = [&](bool value) { ++checks; if (!value) throw std::runtime_error("native GIF ordering probe"); };
    check(native_ui_transfer_ready() && native_ui_render_ready());
    g_held.masked = true; check(!native_ui_transfer_ready()); g_held.masked = false;
    g_held.mid_packet = true; check(!native_ui_transfer_ready()); g_held.mid_packet = false;
    g_held.left = 1; check(!native_ui_transfer_ready() && g_held.left == 1); g_held.left = 0;
    g_held.flowing = true; check(!native_ui_transfer_ready()); g_held.flowing = false;
    g_held.data = {1, 2, 3}; check(!native_ui_transfer_ready() && g_held.data == std::vector<std::uint8_t>({1, 2, 3}));
    g_held.data.clear(); check(native_ui_transfer_ready());
    for (int path = 1; path < 4; ++path) {
        g_paths[path].active = true;
        check(!native_ui_render_ready() && g_paths[path].active);
        g_paths[path].active = false;
        check(native_ui_render_ready());
    }
    std::cout << "{\"checks\":" << checks << ",\"game_launched\":false}\n";
}
