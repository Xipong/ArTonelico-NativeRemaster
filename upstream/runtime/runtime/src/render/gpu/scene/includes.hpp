#pragma once

// Native PC scene rendering, ordered with canonical GPU graphics commands.
#include "../hwdraw.hpp"
#include "native_pc_material.hpp"
#include "at1/effect_trig.hpp"
#include "../scene_bank_copy.hpp"
#include "scene_snapshot_batch.hpp"
#include "native_depth_sync.hpp"
#include "native_parameter_arena.hpp"
#include "world_mesh_cache.hpp"
#include "../world_mesh_packing.hpp"
#include "../rigid-projection.hpp"
#include "at1_world_uv_endpoint.hpp"
#include "graphics_release_queue.hpp"
#include "native_texture_cache.hpp"
#include "../qmap_alpha_support.hpp"
#include "native_surface_resample.hpp"
#include "at1_backdrop_layout.hpp"
#include "at1_camera_projection.hpp"
#include "at1_native_ui.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_window_ui.hpp"
#include "../sprite_texture_bounds.hpp"
#include "../at1_hd_textures.hpp"
#include "at1_hd_xxhash.h"

#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/fpu.hpp"
#include "../../renderer.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_scene_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1/visual_content.hpp"
#include "at1_scene_visibility.hpp"
#include "at1_room_visibility.hpp"
#include <presentation.hpp>
#include "../../../../../host/input_response_qpc.hpp"

#include <at1/vulkan.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cfenv>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#include <set>
#include <vector>

#include <algorithm>
#include <ranges>
#include <array>
#include <bit>
#include <bitset>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string>

#include <unordered_map>
#include <unordered_set>
#if defined(__APPLE__)
#include <mach/mach.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif
