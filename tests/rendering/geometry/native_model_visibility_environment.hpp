#pragma once
// Shared declarations for the unchanged model oracle and its private,
// generated implementation units. No fixture state is defined here.
#include "../../fixtures/ram_probe.hpp"
#include "state_checkpoint.hpp"
#include "at1_scene_lists.hpp"
#include "at1_hip_scene.hpp"
#include "at1_hip_game_pose.hpp"
#include "at1_dynamic_blend.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <chrono>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
void model_call(Cpu&, unsigned);
void attachment_call(Cpu&, unsigned);
void rebuild_call(Cpu&, unsigned);
void shape_call(Cpu&, unsigned);
void resident_call(Cpu&, unsigned);
void breakpoint(Cpu&, unsigned);
}
