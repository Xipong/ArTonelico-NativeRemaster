#pragma once
#include "ps2/cpu.hpp"
#include "at1_resource_manifest.hpp"
#include "at1_resource_identity.hpp"
#include "at1_resource_provider.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Manifest-bound logical TIM2 read/decode moves to native code.
// Original guest allocator/free and TIM2/CLUT/GIF/render consumers remain owners.
namespace ps2::state { class Stream; }
namespace ps2::at1_native_resources {
// Compatibility aliases; data is owned by the generated source/package manifest.
inline constexpr auto kElfSha256 = kResourceLoader.elf_sha256;
inline constexpr auto kBlobSha256 = kResourcePackage.blob_sha256;
inline constexpr auto kBlobBytes = kResourcePackage.blob_bytes;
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
class Session {
public:
    // Parent calls only at cold boot using independently computed loaded ELF hash.
    // Missing optional file / wrong binding => disabled + original AOT fallback.
    bool configure(const std::filesystem::path &path,
                   std::string_view actual_loaded_elf_sha256, std::string &error,
                   const PackageBinding &binding = kResourcePackage);
    // EE stopped, at machine reset only: abandon old heap/stack continuations.
    void reset();
    // Version 12: bounded pending frames + package binding, before machine RAM.
    // Legacy states predate native allocations; disable until the next reset.
    void state(ps2::state::Stream &);
    // Generated source-bound seams, NOT a void observer setting c.pc.
    // prepare returns decoded size or 0 with guest state unchanged.
    std::uint32_t prepare(Cpu &cpu);
    // At real allocator continuation 0x10243c; true => generated goto epilogue.
    // Unknown frame => false, leaving original continuation exactly unchanged.
    // After allocation any alias/ABI drift is fatal, never a second allocation.
    bool finish(Cpu &cpu);
    bool ready() const { return active_ && package_.ready(); }
    std::size_t pending_count() const;
private:
    struct Pending {
        std::uint32_t frame{}, name{}, out{}, caller{}, ordinal{}, name_size{};
    };
    // Keep the concrete, reviewed package and its existing configuration/state
    // owner; the read interface permits no backend replacement during a load.
    ResourceProviderView resources() const { return ResourceProviderView::bind(package_); }
    Package package_;
    bool active_{};
    std::array<Pending, 64> pending_{};
};
Session &session();
}

