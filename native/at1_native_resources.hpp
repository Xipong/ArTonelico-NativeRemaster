#pragma once
#include "ps2/cpu.hpp"
#include "at1_resource_manifest.hpp"
#include "at1_resource_identity.hpp"
#include "at1_resource_provider.hpp"
#include "at1_resource_package.hpp"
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
class Session {
public:
    // Parent calls only at cold boot using independently computed loaded ELF hash.
    // Missing optional file / wrong binding => disabled + original AOT fallback.
    bool configure(const std::filesystem::path &path,
                   std::string_view actual_loaded_elf_sha256, std::string &error,
                   const PackageBinding &binding = kResourcePackage);
    // EE stopped, at machine reset only: abandon old heap/stack continuations.
    void reset();
    // Checkpoint prefix: bounded pending frames and package binding before machine RAM.
    // Legacy states predate native allocations; disable until the next reset.
    // restore=false validates an incoming prefix without replacing live
    // allocation continuations or package selection during preflight.
    void state(ps2::state::Stream &, bool restore = true);
    // Generated source-bound seams, NOT a void observer setting c.pc.
    // prepare returns decoded size or 0 with guest state unchanged.
    std::uint32_t prepare(Cpu &cpu);
    // At real allocator continuation 0x10243c; true => generated goto epilogue.
    // Unknown frame => false, leaving original continuation exactly unchanged.
    // After allocation any alias/ABI drift is fatal, never a second allocation.
    bool finish(Cpu &cpu);
    bool ready() const { return active_ != 0; }
    std::size_t pending_count() const;
private:
    struct Pending {
        std::uint32_t frame{}, name{}, out{}, caller{}, ordinal{}, name_size{};
    };
    // Slot 0 is the existing manifest-selected package. Optional originals
    // have stable slots; a pending frame never stores a host pointer.
    static constexpr std::size_t package_count = 3;
    std::array<Package, package_count> packages_;
    std::array<char,64> state_binding(std::uint32_t mask) const;
    std::uint32_t installed_{}, active_{};
    std::array<Pending, 64> pending_{};
};
Session &session();
}

