#pragma once
// Owning, manifest-admitted resource bytes. No EE Cpu or guest continuation API.
#include "at1_resource_manifest.hpp"
#include "at1_resource_identity.hpp"
#include "at1_resource_provider.hpp"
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
    bool load(std::span<const std::uint8_t> bytes, std::string &error,
              const PackageBinding &binding = kResourcePackage);
    // Same admission, but retain the caller's already-read allocation. The cold
    // boot file consumer must not copy the complete authenticated blob again.
    bool load_owned(std::vector<std::uint8_t> bytes, std::string &error,
                    const PackageBinding &binding = kResourcePackage);
    std::span<const std::uint8_t> payload(std::size_t ordinal) const;
    const std::vector<Asset> &assets() const { return assets_; }
    const Asset *find(std::string_view logical_name) const;
    std::string_view digest() const { return digest_; }
    // Cold-boot owner only, like load: reuse the immutable snapshot rather than
    // clone every decoded TIM2 again. Published snapshots survive Package reload.
    std::shared_ptr<const at1::resources::SourceCatalog> source_catalog() const;
    bool ready() const { return !bytes_.empty() && !assets_.empty(); }
private:
    std::vector<std::uint8_t> bytes_;
    std::vector<Asset> assets_;
    std::vector<std::uint32_t> name_index_;
    std::string digest_;
    mutable std::shared_ptr<const at1::resources::SourceCatalog> catalog_;
    bool load_impl(std::span<const std::uint8_t>, std::string &, const PackageBinding &,
                   std::vector<std::uint8_t> *owned);
};
}
