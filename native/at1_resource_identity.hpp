#pragma once
// Authenticated package candidates, not a claim that a GIF pointer came from EE RAM.
// The render thread receives immutable source bytes; neither texture IDs nor VRAM
// addresses establish identity. Publication is at cold-boot package configuration.
#include "../upstream/runtime/runtime/include/at1_published_lease.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace at1::resources {
// An authenticated package owns the allocation. Copying a catalog or retaining
// one TIM2 after remount keeps exactly that generation of storage alive.
class Tim2Bytes {
public:
    Tim2Bytes() = default;
    Tim2Bytes(const Tim2Bytes &) = default;
    Tim2Bytes &operator=(const Tim2Bytes &) = default;
    Tim2Bytes(std::shared_ptr<const std::vector<std::uint8_t>> package,
              std::size_t offset, std::size_t size) : size_(size) {
        if (!package || offset > package->size() || size > package->size() - offset)
            throw std::out_of_range("TIM2 extent outside owning package");
        if (size) bytes_ = {package, package->data() + offset};
    }
    Tim2Bytes(std::vector<std::uint8_t> bytes) : size_(bytes.size()) {
        const auto owner = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
        if (size_) bytes_ = {owner, owner->data()};
    }
    operator std::span<const std::uint8_t>() const { return {data(), size()}; }
    const std::uint8_t *data() const { return bytes_.get(); }
    std::size_t size() const { return size_; }
    std::uint8_t operator[](std::size_t index) const { return data()[index]; }
private:
    std::shared_ptr<const std::uint8_t> bytes_;
    std::size_t size_{};
};
struct SourceAsset {
    std::string asset_id, container, original_name;
    std::uint32_t package_ordinal{}, source_sector{}, compressed_bytes{};
    Tim2Bytes tim2;

    // The admitted package verifies this exact archive-to-decoded name pair.
    // EE lookup and render provenance share the same record; neither owns a
    // second name, decoded extent, or inventory of the package.
    std::string_view logical_name() const noexcept {
        const std::string_view source=original_name;
        return source.ends_with(".lzr") ? source.substr(0,source.size()-4) : std::string_view{};
    }
};
struct SourceCatalog {
    std::string package_sha256;
    std::uint32_t root_ordinal{}, root_sector{}, member_table_offset{};
    std::vector<SourceAsset> assets;
};
// Boot/EE and render owners can exchange candidates without borrowing Package
// storage or adding serialized state. State load still invalidates GS knowledge.
// A stopped graphics lookup cannot hold up an EE remount or another reader.
inline ps2::PublishedLease<SourceCatalog> source_catalog;
}
