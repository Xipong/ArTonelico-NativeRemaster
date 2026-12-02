#pragma once

namespace at1::scene_motion {
// Original images may stay in playout for up to three source ticks. Both
// the presenter and input receipts must retain enough original identities.
inline constexpr unsigned max_motion_playout_ticks = 3;
inline constexpr unsigned retained_source_capacity = max_motion_playout_ticks + 1;
}
