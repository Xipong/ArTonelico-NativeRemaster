#pragma once

#include "ps2/disc.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>

namespace disc_fixture {
// Keep an intact prefix so retries exercise a partially consumed installed
// asset. The descriptor still names the same held file after truncation.
inline constexpr std::uint64_t intact_prefix = 4u * 65536 - 31u * 2048;
inline void truncate_payload(const std::filesystem::path &layout, std::uint64_t tail) {
    std::filesystem::resize_file(layout.parent_path() / "system/MODULES/FIXTURE.IRX", intact_prefix + tail);
}
inline void repair_payload(const std::filesystem::path &layout, std::span<const std::uint8_t> image) {
    std::fstream file(layout.parent_path() / "system/MODULES/FIXTURE.IRX", std::ios::in | std::ios::out | std::ios::binary);
    const auto entry = ps2::disc::find("MODULES/FIXTURE.IRX");
    if (!entry) throw std::runtime_error("missing installed fixture");
    const auto bytes = image.subspan(std::uint64_t(entry->sector) * 2048, entry->size);
    file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (!file) throw std::runtime_error("repair installed fixture");
}
} // namespace disc_fixture
