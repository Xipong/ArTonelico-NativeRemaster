#pragma once
#include "at1_resource_manifest.hpp"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace ps2::at1_native_resources {
// Cold-boot transport only: reconstruct an owned blob from one file or the
// fixed native-directory layout. Throws on read/geometry/size failure.
// Returned bytes are NOT admitted resources. The caller must use Package's
// compiled binding admission before exposing any payload, and Session retains
// its independent loaded-ELF gate. No guest, renderer or global state is touched.
// The file checks are not an atomic filesystem snapshot or no-follow guarantee;
// the subsequent complete-blob digest remains required. No hot reload.
std::vector<std::uint8_t> read_package_file(const std::filesystem::path &path,
                                         const PackageBinding &binding);
}
