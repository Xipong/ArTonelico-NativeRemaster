#pragma once

#include "at1_sha256.hpp"
#include "at1_ordered_admission.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1::installed_rpk {

inline constexpr std::string_view component_path = "assets/RPK.BIN";
inline constexpr std::string_view physical_path = "assets/rpk";
inline constexpr std::uint64_t component_offset = 528592896;
inline constexpr std::uint32_t component_bytes = 1366632448;
inline constexpr std::string_view component_sha256 =
    "d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784";
inline constexpr std::size_t member_count = 2805;

inline constexpr bool matches_component(std::string_view path, std::uint64_t offset,
                                        std::uint64_t bytes, std::string_view sha256) {
    return path == component_path && offset == component_offset && bytes == component_bytes &&
           sha256 == component_sha256;
}

// Inspect the actual open handle. device/inode are the host's volume/file IDs;
// write_time and change_time are opaque host stamps, not compared across hosts.
// Set change_time to zero where the host API supplies only a write stamp.
struct FileInfo {
    std::uint64_t size, device, inode, write_time, change_time;
    bool operator==(const FileInfo &) const = default;
};

struct MemberInfo {
    std::uint32_t ordinal, bytes;
};

[[noreturn]] inline void fail(const char *why) {
    throw std::runtime_error(std::string("installed RPK: ") + why);
}

// The mount supplies an owning, persistent no-follow opening capability for
// slash-separated paths relative to its physical RPK tree, including parents.
// The opener returns the identity of the handle it just checked. Member
// handles live only for admission or the current read. Each read retains its
// mount and uses positioned I/O. Failed requests can dirty out; the
// guest-facing caller stages bytes before publishing them.
template<class Handle>
class Bank {
public:
    using OpenFile = std::function<Handle(const char *, FileInfo &)>;
    using InspectFile = FileInfo (*)(const Handle &);
    using ReadFile = void (*)(const Handle &, std::uint64_t, char *, std::size_t);

    // More than one lane requires a concurrently callable opener. Each
    // admission handle remains local to its worker and closes before return.
    Bank(const Handle &boot, OpenFile open, InspectFile inspect, ReadFile read_file,
         std::size_t admission_lanes = 1)
        : open_(std::move(open)), inspect_(inspect), read_file_(read_file) {
        // The shipped EE reads this same catalog. Authenticate only its two
        // slices instead of reopening 10 MiB of ELF or storing a second index.
        constexpr std::size_t records_size = member_count * 12, names_size = 67894;
        auto storage = std::make_shared<std::vector<std::uint8_t>>(records_size + names_size);
        auto &catalog = *storage;
        read_file_(boot, 0x2e7d88, reinterpret_cast<char *>(catalog.data()), records_size);
        read_file_(boot, 0x7fd408, reinterpret_cast<char *>(catalog.data() + records_size), names_size);
        constexpr ::at1::identity::Hash sha{
            0x75,0x69,0x1f,0x7e,0xe1,0x4a,0x3f,0xe1,0xab,0x30,0x86,0x48,0xc0,0x6c,0x85,0xc4,
            0x11,0xec,0xb7,0x17,0x7f,0xa7,0x95,0xd5,0xd4,0x22,0x6e,0x67,0x9e,0x51,0x51,0xb8};
        if (::at1::identity::sha256(catalog) != sha) fail("wrong boot resource catalog");
        const auto word = [](const std::uint8_t *p) {
            return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                   std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
        };
        // Keep the authenticated NUL-terminated spelling once. Both ordinal
        // and name lookup use views into this mount's immutable catalog.
        catalog_ = std::move(storage);
        const auto *names = reinterpret_cast<const char *>(catalog.data() + records_size);
        members_ = ordered_admission(member_count, admission_lanes, [&](std::size_t i) {
            const auto *record = catalog.data() + i * 12;
            const auto *path = names + (word(record) - 0x8fc408u);
            FileInfo info{};
            const auto file = open_(path, info);
            if (info.size != word(record + 8))
                throw std::runtime_error(std::string("installed RPK member size mismatch: ") + path);
            return Member{word(record + 8), std::string_view(path), info};
        });
        // Publish the exact same first-ordinal-wins lookup after all leaves
        // have been verified, never from the worker completion order.
        for (std::size_t i = 0; i < members_.size(); ++i) {
            auto &slot = named_[name_slot(members_[i].path)];
            if (!slot) slot = static_cast<std::uint16_t>(i + 1);
        }
    }

    std::optional<MemberInfo> find(std::string_view path) const {
        const auto found = named_[name_slot(path)];
        if (!found) return {};
        const auto ordinal = std::uint32_t(found - 1);
        return MemberInfo{ordinal, members_[ordinal].bytes};
    }

    void read_member(std::uint32_t ordinal, std::uint64_t offset, char *out, std::size_t size) const {
        if (ordinal >= members_.size()) fail("unknown named member");
        const auto &member = members_[ordinal];
        const auto length = member.bytes;
        if (offset > length || size > length - offset || (size && !out))
            fail("read outside named member");
        if (!size) return;
        const auto file = open_verified(member);
        read_file_(file, offset, out, size);
        if (inspect_(file) != member.info)
            throw std::runtime_error("installed RPK member changed while reading: " + std::string(member.path));
    }

    // Resident payloads still authenticate the current leaf and its ancestors.
    // A changed file or substituted path cannot reuse bytes from admission.
    Handle open_member(std::uint32_t ordinal, std::size_t size) const {
        if (ordinal >= members_.size() || size != members_[ordinal].bytes)
            fail("wrong named archive member extent");
        return open_verified(members_[ordinal]);
    }

private:
    struct Member {
        std::uint32_t bytes;
        std::string_view path;
        FileInfo info;
    };
    Handle open_verified(const Member &member) const {
        FileInfo info{};
        auto file = open_(member.path.data(), info);
        if (info != member.info)
            throw std::runtime_error("installed RPK member changed since admission: " + std::string(member.path));
        return file;
    }
    // The authenticated roster has a fixed population and never deletes a
    // member. Store ordinals directly in one table; zero terminates a probe.
    static constexpr auto name_slots = std::bit_ceil(member_count * 2);
    static_assert(member_count < UINT16_MAX);
    std::size_t name_slot(std::string_view name) const {
        auto slot = std::hash<std::string_view>{}(name) & (name_slots - 1);
        while (named_[slot] && members_[named_[slot] - 1].path != name)
            slot = (slot + 1) & (name_slots - 1);
        return slot;
    }
    std::shared_ptr<const std::vector<std::uint8_t>> catalog_;
    std::array<std::uint16_t, name_slots> named_{};
    OpenFile open_;
    InspectFile inspect_;
    ReadFile read_file_;
    std::vector<Member> members_;
};

} // namespace ps2::at1::installed_rpk
