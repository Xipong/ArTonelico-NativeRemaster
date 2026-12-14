#pragma once
#include "internal.hpp"
#include "at1_visual_state.hpp"
#include "ps2/at1_session_timing.hpp"

namespace ps2::renderer::source {

struct QueuedPicture {
    scene_source::Frame source;
    DisplayPicture scanout;
    ::at1::camera::AspectRatio next_scene_aspect;
    visual_state::CameraFrame cameras;
    at1::hud_source::FrameRoster hud;
    session_timing::SourceReceipt timing;
    BattleReceipt battle{};
    bool received{};
};
struct SealedPicture final : queue::Ring::Picture {
    SealedPicture(QueuedPicture &&picture, std::uint32_t flags)
        : Picture(picture.source.token, flags), value(std::move(picture)) {}
    QueuedPicture value;
};

} // namespace ps2::renderer::source
