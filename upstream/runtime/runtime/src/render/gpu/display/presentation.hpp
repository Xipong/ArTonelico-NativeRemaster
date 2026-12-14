#pragma once
#include "state.hpp"

namespace ps2::renderer::gpu::detail {
struct DisplayReceipt {
    std::uint64_t visible{}, ack_source{}, output{}, epoch{}, content{}, index{};
    std::int64_t game_ns{};
    desktop_input::VisualCamera camera;
    WindowReceipts window;
    bool viewport_matches{};
    at1::dialogue_scene::Receipt side;
    desktop_input::GeometryReceipt geometry;
    SurfaceWorker::Clock::time_point begin{}, submitted{};
    std::int64_t thread_cpu_ns{-1};
    session_timing::SourceReceipt timing;
    VisualSceneOutput::Submission recording;
    BattleReceipt battle{};
};
extern DisplayReceipt display_receipt;
extern std::atomic<std::uint64_t> g_inflight_present_source;
extern std::atomic<bool> g_present_inflight;
void acknowledge_present(const DisplayReceipt &,bool,const SurfaceWorker::Completion &);
}
