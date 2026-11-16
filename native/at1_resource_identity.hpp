#pragma once
// Authenticated package candidates, not a claim that a GIF pointer came from EE RAM.
// The render thread receives immutable source bytes; neither texture IDs nor VRAM
// addresses establish identity. Publication is at cold-boot package configuration.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace at1::resources {
struct SourceAsset {
    std::string asset_id, container, original_name;
    std::uint32_t package_ordinal{}, source_sector{}, compressed_bytes{};
    std::vector<std::uint8_t> tim2;
};
struct SourceCatalog {
    std::string package_sha256;
    std::uint32_t root_ordinal{}, root_sector{}, member_table_offset{};
    std::vector<SourceAsset> assets;
};
// Boot/EE and render owners can exchange candidates without borrowing Package
// storage or adding serialized state. State load still invalidates GS knowledge.
// Use the C++11 shared_ptr atomic operations: the Windows libc++ toolchain
// does not yet provide the C++20 atomic<shared_ptr> specialization.
inline std::shared_ptr<const SourceCatalog> source_catalog;
}
