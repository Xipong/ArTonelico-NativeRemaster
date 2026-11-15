#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Only read/decode of nine logical font TIM2 resources moves to native code.
// Original guest allocator/free and TIM2/CLUT/GIF/render consumers remain owners.
namespace ps2::state { class Stream; }
namespace ps2::at1_native_resources {
inline constexpr std::string_view kElfSha256 =
    "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
inline constexpr std::string_view kBlobSha256 =
    "b743513dafc1b53a23cd0bc374d7ff2d274bd7a60b595c70ac8589c5878d0071";
inline constexpr std::uint32_t kBlobBytes = 159008;
struct Asset {
    std::string source_name, logical_name;
    std::uint32_t ordinal{}, sector{}, compressed_size{}, decoded_size{}, offset{};
};
class Package {
public:
    bool load(std::span<const std::uint8_t> bytes, std::string &error);
    std::span<const std::uint8_t> payload(std::size_t ordinal) const;
    const std::array<Asset, 9> &assets() const { return assets_; }
    bool ready() const { return bytes_.size() == kBlobBytes; }
private:
    std::vector<std::uint8_t> bytes_;
    std::array<Asset, 9> assets_{};
};
class Session {
public:
    // Parent calls only at cold boot using independently computed loaded ELF hash.
    // Missing optional file / wrong binding => disabled + original AOT fallback.
    bool configure(const std::filesystem::path &path,
                   std::string_view actual_loaded_elf_sha256, std::string &error);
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
    Package package_;
    bool active_{};
    std::array<Pending, 64> pending_{};
};
Session &session();
}
