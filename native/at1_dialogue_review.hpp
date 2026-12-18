#pragma once
#include "at1_hud_source.hpp"
#include "ps2/source_frame_range.hpp"
#include <array>
#include <cstdio>

namespace at1::dialogue_review {

// Explicit inclusive native source frame range. This is diagnostic evidence,
// not a capture request; it never changes presentation or dialogue admission.
inline const auto &range() {
    static const auto frames=ps2::diagnostics::SourceFrameRange<>::from_environment("AT1_DIALOGUE_REVIEW");
    return frames;
}

inline std::uint64_t ee_source() {
    if (!range())return 0;
    const auto source=hud_source::source_frame(); // the pending authored source, also in classic mode
    return range().includes(source) ? source : 0;
}

inline auto rectangle(ui_coordinates::source::Rect rect) {
    std::array<char,64> text{};
    std::snprintf(text.data(),text.size(),"%d,%d,%d,%d",rect.left,rect.top,rect.right,rect.bottom);
    return text;
}

} // namespace at1::dialogue_review
