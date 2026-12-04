#pragma once
#include "at1_resource_manifest.hpp"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace ps2::at1_native_resources {
// The caller authenticates the returned bytes against its compiled package binding.
std::vector<std::uint8_t> read_package_file(const std::filesystem::path &path,
                                         const PackageBinding &binding);
// Authenticate the loose index before using its filenames; Package must still
// authenticate the complete reconstructed content.
std::vector<std::uint8_t> read_loose_package_file(const std::filesystem::path &path,
                                                const PackageBinding &binding,
                                                std::string_view index_sha256);
}
