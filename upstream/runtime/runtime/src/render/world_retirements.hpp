#pragma once

#include "at1_scene_source.hpp"
#include "ps2/scene_retirement.hpp"

namespace ps2::renderer {

using WorldRetirements=SceneRetirements<scene_source::VisualTime,32>;
using WorldRetirementLookup=SceneRetirementLookup<WorldRetirements>;

} // namespace ps2::renderer
