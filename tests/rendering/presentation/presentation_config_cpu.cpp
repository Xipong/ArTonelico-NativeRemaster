#include "at1_player_settings.hpp"

#include <cassert>
#include <string>

using namespace at1_player_settings;

template <typename Operation>
bool rejects(Operation operation) {
    try {
        operation();
        return false;
    } catch (const std::runtime_error &) {
        return true;
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    for (const std::string mode : {"auto", "fifo", "mailbox", "immediate", "relaxed"}) {
        for (int latency = 0; latency <= 8; ++latency) {
            Settings settings{{"present_mode", mode}, {"frame_latency", std::to_string(latency)}, {"no_limit", "0"}};
            assert(frame_latency(std::to_string(latency))==latency);
            assert(frame_latency(std::to_wstring(latency))==latency);
            Settings expected;
            if (mode != "auto") expected["PS2_PRESENT_MODE"] = mode;
            if (latency) expected["PS2_FRAME_LATENCY"] = std::to_string(latency);
            assert(presentation_environment(settings) == expected);
            assert(parse(serialize(settings)) == settings);
        }
    }
    assert(presentation_environment(Settings{}).empty());
    for (auto mode : {"off", "FIFO", "", "vrr"})
        assert(rejects([&] { presentation_environment(Settings{{"present_mode", mode}}); }));
    for (const std::string latency : {"9", "-1", "", "02", " 2", "10000000000000000000", "1.5", "auto"}) {
        assert(!frame_latency(latency));
        assert(frame_latency(latency).value_or(0)==0);
        assert(rejects([&] { presentation_environment(Settings{{"frame_latency", latency}}); }));
    }
    const std::map<std::wstring, std::wstring> wide{{L"present_mode", L"mailbox"}, {L"frame_latency", L"2"}};
    const auto environment = presentation_environment(wide);
    assert(environment.at(L"PS2_PRESENT_MODE") == L"mailbox" && environment.at(L"PS2_FRAME_LATENCY") == L"2");

    for (auto setting : {"scale=1", "scale=4", "scale=7", "renderer=native", "renderer=pcsx2", "renderer=1", "iso=1"})
        assert(rejects([&] { parse(std::string("[launcher]\nrender_percent=125\n") + setting + "\n"); }));
    assert(video_patch(Video{}).at("render_percent") == "100");

    const fs::path file = argv[1];
    const Settings saved{{"present_mode", "fifo"}, {"frame_latency", "2"}, {"fps_limit", "60"}, {"no_limit", "0"}};
    atomic_ini(file, saved);
    Video video;
    video.fps = 170;
    save_video(file, read_player(file), video);
    const auto result = read_player(file);
    assert(result.at("present_mode") == "fifo" && result.at("frame_latency") == "2");
    assert(result.at("fps_limit") == "170" && result.at("no_limit") == "0");
}
