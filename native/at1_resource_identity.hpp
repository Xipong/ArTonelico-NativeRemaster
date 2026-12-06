#pragma once
// Authenticated package candidates, not a claim that a GIF pointer came from EE RAM.
// The render thread receives immutable source bytes; neither texture IDs nor VRAM
// addresses establish identity. Publication is at cold-boot package configuration.
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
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
};
struct SourceCatalog {
    std::string package_sha256;
    std::uint32_t root_ordinal{}, root_sector{}, member_table_offset{};
    std::vector<SourceAsset> assets;
};
// Boot/EE and render owners can exchange candidates without borrowing Package
// storage or adding serialized state. State load still invalidates GS knowledge.
// Keep atomic_load/store's default sequential consistency on both library
// generations. On C++20 libraries these calls use the generic atomic overloads,
// avoiding the deprecated shared_ptr overloads. Windows libc++ versions without
// this specialization retain their original supported publication mechanism.
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
inline std::atomic<std::shared_ptr<const SourceCatalog>> source_catalog;
#else
inline std::shared_ptr<const SourceCatalog> source_catalog;
#endif
}
