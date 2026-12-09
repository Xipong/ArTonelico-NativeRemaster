#pragma once

#include "sampling.hpp"

namespace ps2::renderer::gpu::hw {

std::shared_ptr<DecodedTexture> guest_band_texture(At1VkEncoder encoder,
        const ::at1::display_resources::RasterBand &band,const std::uint32_t *setup);

bool source_needs_decode(const std::uint32_t *setup,bool replacement);

namespace internal {

// Diagnostic only. Aggregate effective scene setups, not individual pixels,
// packet payloads, UVs or vertex coordinates. Rect bytes are attributable
// before unioning disjoint copy boxes; at1-tail retains physical copy totals.

// Scene counters all span the enclosing encode. Attribute actual CPU work
// separately without writing from the active draw loop. Each event's span
// is its longest call, and b is the sum of all calls in this encode.

} // namespace

// A CT24 clear replaces RGB and Z while preserving the actual alpha byte
// from its color bank. If that whole byte plane has one known value, the
// complete result is an authored clear and needs no physical snapshot.
// Follow the ordered tape before batching, including reads and COW forks.
void resolve_uniform_clears(std::span<live::LOp> ops,std::uint32_t upto,
                                   std::span<const ScenePartyParam> params);

bool scene_plan_until(std::uint32_t upto,std::span<const ScenePartyParam> params,
                      std::chrono::steady_clock::time_point deadline);

bool scene_encode(At1VkEncoder enc,std::uint32_t upto,const SceneCanvasData &scene_data,
                  std::chrono::steady_clock::time_point deadline);

std::shared_ptr<std::atomic_bool> take_scene_prefix_receipt();

void scene_submitted();

void retire_world_uv_releases() noexcept;

void scene_shutdown(bool descriptor_caches_alive) noexcept;

void memlog_report(At1VkDevice device, At1VkSubmissionIndex submitted, std::uint64_t frame);

} // namespace ps2::renderer::gpu::hw
