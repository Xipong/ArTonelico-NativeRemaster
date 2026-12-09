#pragma once
// Owning, manifest-admitted resource bytes. No EE Cpu or guest continuation API.
#include "at1_resource_manifest.hpp"
#include "at1_resource_identity.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::at1_native_resources {
std::string package_sha256(std::span<const std::uint8_t> bytes);
class Package {
public:
    // The descriptor is a reviewed build input. Never read an untrusted hash
    // next to a blob and treat it as an authenticity check.
    bool load(std::vector<std::uint8_t> bytes, std::string &error,
              const PackageBinding &binding = kResourcePackage);
    std::span<const std::uint8_t> payload(std::size_t ordinal) const;
    std::span<const at1::resources::SourceAsset> assets() const {
        return catalog_ ? std::span<const at1::resources::SourceAsset>(catalog_->assets) :
            std::span<const at1::resources::SourceAsset>{};
    }
    const at1::resources::SourceAsset *find(std::string_view logical_name) const;
    std::string_view digest() const { return catalog_ ? catalog_->package_sha256 : std::string_view{}; }
    // One immutable admitted inventory serves both guest delivery and render
    // provenance. A retained catalog survives Package reload without rebuilding
    // metadata or retaining a mutable loader.
    std::shared_ptr<const at1::resources::SourceCatalog> source_catalog() const { return catalog_; }
    bool ready() const { return bool(catalog_); }
private:
    std::vector<std::uint32_t> name_index_;
    std::shared_ptr<const at1::resources::SourceCatalog> catalog_;
};
}
