#pragma once
#include "ps2/cpu.hpp"
#include "at1_resource_manifest.hpp"
#include "at1_resource_identity.hpp"
#include "at1_resource_package.hpp"
#include "at1_archive_io.hpp"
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
// Runtime fixtures share the generated loader's retail ELF binding directly.
inline constexpr auto kElfSha256 = kResourceLoader.elf_sha256;
class Session {
public:
    // Parent calls only at cold boot using independently computed loaded ELF hash.
    // An unavailable optional package leaves selection with the installed archive.
    bool configure(const std::filesystem::path &path,
                   std::string_view actual_loaded_elf_sha256, std::string &error,
                   const PackageBinding &binding = kResourcePackage);
    // EE stopped, at machine reset only: abandon old heap/stack continuations.
    void reset();
    // Checkpoint prefix: bounded pending frames and package binding before machine RAM.
    // restore=false validates an incoming prefix without replacing live
    // allocation continuations or package selection during preflight.
    void state(ps2::state::Stream &, bool restore = true);
    // Generated source-bound seams, NOT a void observer setting c.pc.
    // prepare returns decoded size or 0 with guest state unchanged.
    std::uint32_t prepare(Cpu &cpu);
    // At real allocator continuation 0x10243c; true => generated goto epilogue.
    // An unknown frame returns false without publishing a destination.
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
    // Derived from admitted frames, never serialized separately.
    std::uint64_t occupied_{};
    std::size_t pending_index(std::uint32_t frame) const noexcept;
};
Session &session();
std::uint32_t begin_source(Cpu &);
void finish_source(Cpu &);

template<class Allocate, class PackedLzr, class Packed, class RootLzr, class Root>
unsigned load_source(Cpu &cpu, unsigned entry, std::span<const at1_archive_io::PackedMember> members,
                     Allocate allocate, PackedLzr packed_lzr, Packed packed, RootLzr root_lzr, Root root) {
    if (entry == 0x102298 && begin_source(cpu)) return allocate() ? 0x10243c : 0;
    const auto source = at1_archive_io::resolve(members, cpu.r[17].w[0]);
    at1_archive_io::warm_source(source.root_name);
    cpu.r[4].sd[0] = static_cast<std::int32_t>(source.root_name);
    cpu.r[5].d[0] = cpu.r[18].d[0];
    cpu.r[6].d[0] = 0;
    cpu.r[16].sd[0] = static_cast<std::int32_t>(source.member_row);
    cpu.budget -= 10;
    if (source.member_row) {
        if (source.compressed) return packed_lzr() ? 0x102388 : 0;
        return packed() ? 0x1023d4 : 0;
    }
    if (source.compressed) return root_lzr() ? 0x1024b0 : 0;
    return root() ? 0x1024d8 : 0;
}
}
