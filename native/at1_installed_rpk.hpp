#pragma once

#include "at1_model_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <span>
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
inline constexpr std::string_view compatibility_file = "rpk.layout.bin";
inline constexpr std::size_t member_count = 2805, table_bytes = 105250;
inline constexpr std::size_t gap_bytes = 2182512, compatibility_bytes = table_bytes + gap_bytes;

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

template<class Read>
std::uint32_t read_named(std::uint32_t size, std::size_t limit, std::vector<std::uint8_t> *output, Read &&read) {
    if (size > limit) fail("named resource exceeds consumer limit");
    if (output) {
        std::vector<std::uint8_t> bytes(size);
        read(reinterpret_cast<char *>(bytes.data()), size);
        *output = std::move(bytes);
    }
    return size;
}

// The raw import uses the retail ELF's exact member spans against the held
// archive file. It needs neither compatibility bytes nor a virtual disc LBA.
class RawIndex {
public:
    template<class Read>
    static RawIndex from_retail_elf(Read &&read) {
        constexpr std::uint32_t table_address = 0x3e6d88, names_address = 0x8fc408, elf_load_bias = 0xff000;
        constexpr std::uint32_t names_end = 0x90cd3e;
        using ::at1::model_resource::detail::Hash;
        using ::at1::model_resource::detail::sha256;
        constexpr Hash table_sha{
            0xd6,0xe7,0xba,0x60,0x63,0x1b,0x8d,0x5d,0x30,0x50,0x00,0xd2,0x5a,0x9a,0xa6,0xda,
            0x91,0x9e,0xba,0x21,0x18,0xce,0x74,0xf9,0x48,0xda,0xc4,0xb6,0xc2,0xf1,0x0b,0x12};
        constexpr Hash names_sha{
            0x85,0x78,0x3f,0x21,0x46,0x43,0xec,0xe4,0x8e,0xee,0xd1,0x9e,0x62,0xf6,0x17,0x35,
            0x36,0xa5,0xd4,0xb0,0xde,0xf5,0x0c,0xeb,0x8b,0x39,0x0b,0xd2,0xfd,0x97,0x95,0x4f};
        std::vector<std::uint8_t> table(member_count * 12), names(names_end - names_address);
        read(table_address - elf_load_bias, reinterpret_cast<char *>(table.data()), table.size());
        read(names_address - elf_load_bias, reinterpret_cast<char *>(names.data()), names.size());
        if (sha256(table) != table_sha || sha256(names) != names_sha) fail("wrong retail ELF member index");
        return from_ranges(table, names, names_address, component_bytes);
    }

    static RawIndex from_ranges(std::span<const std::uint8_t> table, std::span<const std::uint8_t> names,
                                std::uint32_t names_address, std::uint32_t archive_bytes) {
        if (table.empty() || table.size() % 12 || table.size() / 12 > member_count)
            fail("invalid ELF member table size");
        const auto word = [&](std::size_t at) {
            return std::uint32_t(table[at]) | (std::uint32_t(table[at + 1]) << 8) |
                   (std::uint32_t(table[at + 2]) << 16) | (std::uint32_t(table[at + 3]) << 24);
        };
        RawIndex result;
        std::uint32_t end = 0;
        for (std::size_t at = 0; at < table.size(); at += 12) {
            const auto name_pointer = word(at);
            const auto name_at = name_pointer - names_address;
            const auto offset = std::uint64_t(word(at + 4)) * 2048;
            const auto size = word(at + 8);
            if (name_pointer < names_address || name_at >= names.size() || offset < end || offset >= archive_bytes ||
                !size || size > archive_bytes - offset)
                fail("invalid ELF member range");
            const auto *name = reinterpret_cast<const char *>(names.data() + name_at);
            const auto *nul = static_cast<const char *>(std::memchr(name, 0, names.size() - name_at));
            if (!nul || nul == name) fail("invalid ELF member name");
            if (!result.named_.emplace(std::string(name, nul), static_cast<std::uint32_t>(result.members_.size())).second)
                fail("duplicate ELF member name");
            result.members_.push_back({static_cast<std::uint32_t>(offset), size});
            end = static_cast<std::uint32_t>(offset) + size;
        }
        return result;
    }

    template<class Read>
    std::uint32_t named(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output, Read &&read) const {
        const auto member = find(name);
        if (!member) return 0;
        return read_named(member->bytes, limit, output, [&](char *out, std::size_t size) {
            read_member(member->ordinal, out, size, read);
        });
    }

    std::optional<MemberInfo> find(std::string_view name) const {
        const auto found = named_.find(name);
        if (found == named_.end()) return {};
        return MemberInfo{found->second, members_[found->second].bytes};
    }

    template<class Read>
    void read_member(std::uint32_t ordinal, char *out, std::size_t size, Read &&read) const {
        validate_member(ordinal, size);
        if (!out) fail("null named archive member destination");
        read(members_[ordinal].offset, out, size);
    }

    void validate_member(std::uint32_t ordinal, std::size_t size) const {
        if (ordinal >= members_.size() || size != members_[ordinal].bytes)
            fail("wrong named archive member extent");
    }
private:
    struct Member { std::uint32_t offset, bytes; };
    std::vector<Member> members_;
    std::map<std::string, std::uint32_t, std::less<>> named_;
};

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

    Bank(OpenFile open, InspectFile inspect, ReadFile read_file)
        : open_(std::move(open)), inspect_(inspect), read_file_(read_file), compatibility_(compatibility_bytes) {
        if (!open_ || !inspect_ || !read_file_) fail("missing mount file operations");
        {
            const auto file = open_(compatibility_file);
            const auto info = inspect_(file);
            if (info.size != compatibility_bytes) fail("wrong compatibility size");
            read_file_(file, 0, reinterpret_cast<char *>(compatibility_.data()), compatibility_.size());
            if (inspect_(file) != info) fail("compatibility file changed while reading");
        }
        constexpr ::at1::model_resource::detail::Hash sha{
            0xb7,0x38,0xb5,0xa0,0xb1,0x08,0x88,0x06,0x37,0x30,0x1b,0xca,0x08,0x39,0x08,0x03,
            0xab,0x7c,0xa1,0xd2,0x1b,0x91,0xe7,0x0a,0x77,0xfd,0xf7,0x21,0x1c,0x1a,0xea,0x5d};
        if (::at1::model_resource::detail::sha256(compatibility_) != sha)
            fail("wrong retail compatibility digest");

        // The exact digest authenticates portable source path spellings before
        // the first member open; no lookup accepts a guest-supplied filename.
        std::string_view table(reinterpret_cast<const char *>(compatibility_.data()), table_bytes);
        if (take(table, '\n') != "AT1RPK01") fail("wrong range table header");
        members_.reserve(member_count);
        std::uint32_t end = 0, gap_end = table_bytes;
        for (std::size_t i = 0; i < member_count; ++i) {
            auto row = take(table, '\n');
            const auto offset = decimal(take(row, '\t'));
            const auto size = decimal(take(row, '\t'));
            if (offset < end || offset % 2048 || offset >= component_bytes || !size ||
                size > component_bytes - offset || row.empty() || row.find('\t') != row.npos)
                fail("invalid range table row");
            if (offset - end > compatibility_bytes - gap_end) fail("invalid gap extent");
            gap_end += offset - end;
            end = offset + size;
            members_.push_back({offset, end, gap_end, std::string(row), {}});
        }
        if (!table.empty() || component_bytes - end != compatibility_bytes - gap_end)
            fail("invalid complete range geometry");

        for (auto &member : members_) {
            named_.emplace(member.path, static_cast<std::size_t>(&member - members_.data()));
            const auto file = open_(member.path);
            member.info = inspect_(file);
            if (member.info.size != member.end - member.offset)
                throw std::runtime_error("installed RPK member size mismatch: " + member.path);
        }
    }

    std::uint32_t named(std::string_view path, std::size_t limit, std::vector<std::uint8_t> *output) const {
        const auto member = find(path);
        if (!member) return 0;
        return read_named(member->bytes, limit, output, [&](char *out, std::size_t size) {
            read_member(member->ordinal, out, size);
        });
    }

    std::optional<MemberInfo> find(std::string_view path) const {
        const auto found = named_.find(path);
        if (found == named_.end()) return {};
        const auto &member = members_[found->second];
        return MemberInfo{static_cast<std::uint32_t>(found->second), member.end - member.offset};
    }

    void read_member(std::uint32_t ordinal, char *out, std::size_t size) const {
        if (ordinal >= members_.size() || size != members_[ordinal].end - members_[ordinal].offset || !out)
            fail("wrong named archive member extent");
        read_member(members_[ordinal], 0, out, size);
    }

    // Resident payloads still authenticate the current leaf and its ancestors.
    // A changed file or substituted path cannot reuse bytes from admission.
    void validate_member(std::uint32_t ordinal, std::size_t size) const {
        if (ordinal >= members_.size() || size != members_[ordinal].end - members_[ordinal].offset)
            fail("wrong named archive member extent");
        const auto &member = members_[ordinal];
        const auto file = open_(member.path);
        if (inspect_(file) != member.info)
            throw std::runtime_error("installed RPK member changed since admission: " + member.path);
    }

    std::size_t read(std::uint64_t offset, void *out, std::size_t bytes) const {
        if (offset > component_bytes || bytes > component_bytes - offset || (bytes && !out))
            fail("range outside RPK.BIN");
        if (!bytes) return 0;
        const auto result = bytes;
        auto *dest = static_cast<char *>(out);
        auto member = std::upper_bound(members_.begin(), members_.end(), offset,
            [](std::uint64_t at, const Member &m) { return at < m.end; });
        while (bytes) {
            const auto start = member == members_.end() ? component_bytes : member->offset;
            std::size_t n;
            if (offset < start) {
                const auto left = start - offset;
                const auto gap_end = member == members_.end() ? compatibility_bytes : member->gap_end;
                n = std::min<std::size_t>(bytes, left);
                std::memcpy(dest, compatibility_.data() + gap_end - left, n);
            } else {
                n = std::min<std::size_t>(bytes, member->end - offset);
                read_member(*member, offset - member->offset, dest, n);
                if (offset + n == member->end) ++member;
            }
            dest += n;
            offset += n;
            bytes -= n;
        }
        return result;
    }

private:
    static std::string_view take(std::string_view &text, char delimiter) {
        const auto end = text.find(delimiter);
        if (end == text.npos) fail("invalid range table framing");
        const auto field = text.substr(0, end);
        text.remove_prefix(end + 1);
        return field;
    }
    static std::uint32_t decimal(std::string_view field) {
        std::uint32_t value = 0;
        const auto end = field.data() + field.size();
        const auto parsed = std::from_chars(field.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || (field.size() > 1 && field.front() == '0'))
            fail("invalid range table decimal");
        return value;
    }
    struct Member {
        std::uint32_t offset, end, gap_end;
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
    std::vector<std::uint8_t> compatibility_;
    std::vector<Member> members_;
};

} // namespace ps2::at1::installed_rpk
