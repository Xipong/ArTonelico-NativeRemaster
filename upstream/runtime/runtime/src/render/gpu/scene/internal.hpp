#pragma once

#include "sampling.hpp"

namespace ps2::renderer::gpu::hw {

// A CT24 clear replaces RGB and Z while preserving the actual alpha byte
// from its color bank. If that whole byte plane has one known value, the
// complete result is an authored clear and needs no physical snapshot.
// Follow the ordered tape before batching, including reads and COW forks.
void resolve_uniform_clears(std::span<live::LOp> ops,std::uint32_t upto,
                                   std::span<const ScenePartyParam> params);

} // namespace ps2::renderer::gpu::hw
