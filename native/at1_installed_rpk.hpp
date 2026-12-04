#pragma once

#include "at1_model_sha256.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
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
// No member handles are retained. Admission and every span inspect a single
// open leaf and release it before the next one. Live reads use the shared
// mount lifetime lock and positioned I/O. Failed requests can dirty out; the
// guest-facing caller stages bytes before publishing them.
template<class Handle>
class Bank {
public:
    using OpenFile = std::function<Handle(std::string_view)>;
    using InspectFile = FileInfo (*)(const Handle &);
    using ReadFile = void (*)(const Handle &, std::uint64_t, char *, std::size_t);

    Bank(const Handle &boot, OpenFile open, InspectFile inspect, ReadFile read_file)
        : open_(std::move(open)), inspect_(inspect), read_file_(read_file) {
        // The shipped EE reads this same catalog. Authenticate only its two
        // slices instead of reopening 10 MiB of ELF or storing a second index.
        constexpr std::size_t records_size = member_count * 12, names_size = 67894;
        std::vector<std::uint8_t> catalog(records_size + names_size);
        read_file_(boot, 0x2e7d88, reinterpret_cast<char *>(catalog.data()), records_size);
        read_file_(boot, 0x7fd408, reinterpret_cast<char *>(catalog.data() + records_size), names_size);
        constexpr ::at1::model_resource::detail::Hash sha{
            0x75,0x69,0x1f,0x7e,0xe1,0x4a,0x3f,0xe1,0xab,0x30,0x86,0x48,0xc0,0x6c,0x85,0xc4,
            0x11,0xec,0xb7,0x17,0x7f,0xa7,0x95,0xd5,0xd4,0x22,0x6e,0x67,0x9e,0x51,0x51,0xb8};
        if (::at1::model_resource::detail::sha256(catalog) != sha) fail("wrong boot resource catalog");
        const auto word = [](const std::uint8_t *p) {
            return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                   std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
        };
        members_.reserve(member_count);
        const auto *names = reinterpret_cast<const char *>(catalog.data() + records_size);
        for (std::size_t i = 0; i < member_count; ++i) {
            const auto *record = catalog.data() + i * 12;
            const auto *path = names + (word(record) - 0x8fc408u);
            const auto file = open_(path);
            const auto info = inspect_(file);
            if (info.size != word(record + 8))
                throw std::runtime_error(std::string("installed RPK member size mismatch: ") + path);
            named_.emplace(path, i);
            members_.push_back({word(record + 8), path, info});
        }
    }

    std::optional<MemberInfo> find(std::string_view path) const {
        const auto found = named_.find(path);
        if (found == named_.end()) return {};
        const auto &member = members_[found->second];
        return MemberInfo{static_cast<std::uint32_t>(found->second), member.bytes};
    }

    void read_member(std::uint32_t ordinal, std::uint64_t offset, char *out, std::size_t size) const {
        if (ordinal >= members_.size()) fail("unknown named member");
        const auto &member = members_[ordinal];
        const auto length = member.bytes;
        if (offset > length || size > length - offset || (size && !out))
            fail("read outside named member");
        if (size) read_member(member, offset, out, size);
    }

    // Resident payloads still authenticate the current leaf and its ancestors.
    // A changed file or substituted path cannot reuse bytes from admission.
    void validate_member(std::uint32_t ordinal, std::size_t size) const {
        if (ordinal >= members_.size() || size != members_[ordinal].bytes)
            fail("wrong named archive member extent");
        const auto &member = members_[ordinal];
        const auto file = open_(member.path);
        if (inspect_(file) != member.info)
            throw std::runtime_error("installed RPK member changed since admission: " + member.path);
    }

private:
    struct Member {
        std::uint32_t bytes;
        std::string path;
        FileInfo info;
    };
    void read_member(const Member &member, std::uint64_t offset, char *dest, std::size_t size) const {
        const auto file = open_(member.path);
        if (inspect_(file) != member.info)
            throw std::runtime_error("installed RPK member changed since admission: " + member.path);
        read_file_(file, offset, dest, size);
        if (inspect_(file) != member.info)
            throw std::runtime_error("installed RPK member changed while reading: " + member.path);
    }
    std::map<std::string, std::size_t, std::less<>> named_;
    OpenFile open_;
    InspectFile inspect_;
    ReadFile read_file_;
    std::vector<Member> members_;
};

} // namespace ps2::at1::installed_rpk
