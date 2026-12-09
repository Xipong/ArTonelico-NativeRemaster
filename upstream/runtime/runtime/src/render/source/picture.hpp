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
    bool received{};
};
struct SealedPicture final : queue::Ring::Picture {
    SealedPicture(QueuedPicture &&picture, std::uint32_t flags)
        : Picture(picture.source.token, flags), value(std::move(picture)) {}
    QueuedPicture value;
};
using NativeUiWork=std::variant<at1::native_ui::Canvas,at1::window_ui::Canvas>;

} // namespace ps2::renderer::source
