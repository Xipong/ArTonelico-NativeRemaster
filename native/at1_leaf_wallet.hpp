#pragma once

#include <algorithm>
#include <cstdint>

namespace ps2::at1_leaf_wallet {

inline constexpr std::int32_t limit = 9'999'999;

// Older shops could already have credited more than the retail limit.
// Such balances can be spent down, but cannot earn a further surplus.
constexpr std::int32_t after_delta(std::int32_t balance, std::int32_t delta) {
    const std::int64_t total = std::int64_t(balance) + delta;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(total, 0, std::max(balance, limit)));
}

} // namespace ps2::at1_leaf_wallet
