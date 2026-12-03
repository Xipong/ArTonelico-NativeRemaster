#pragma once

#include "at1_model_sha256.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1::installed_stream {

inline constexpr std::string_view component_path = "audio/STREAM/STREAM.AFS";
inline constexpr std::uint64_t component_offset = 1895225344;
inline constexpr std::uint32_t component_bytes = 703291392;
inline constexpr std::string_view component_sha256 =
    "ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def";
inline constexpr std::string_view compatibility_file = "stream.layout.bin";
inline constexpr std::size_t member_count = 121, compatibility_bytes = 26414, header_bytes = 2048;

inline constexpr bool matches_component(std::string_view path, std::uint64_t offset,
                                        std::uint64_t bytes, std::string_view sha256) {
    return path == component_path && offset == component_offset && bytes == component_bytes &&
           sha256 == component_sha256;
}

struct MemberRange { std::uint32_t offset, bytes; };
using MemberIndex = std::array<MemberRange, member_count>;

namespace detail {

[[noreturn]] inline void fail(const char *why) { throw std::runtime_error(why); }

inline std::uint32_t u32(std::span<const std::uint8_t, header_bytes> header, std::size_t offset) {
    const auto *p = header.data() + offset;
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

inline constexpr std::size_t name_row_bytes = 48, name_bytes = 32;

struct Roster {
    std::uint32_t names_offset;
    MemberIndex members;
};

inline Roster parse_header(std::span<const std::uint8_t, header_bytes> header) {
    if (std::memcmp(header.data(), "AFS\0", 4) || u32(header, 4) != member_count)
        fail("wrong AFS header");
    constexpr std::size_t table_end = 8 + member_count * 8;
    const auto names_offset = u32(header, table_end), names_size = u32(header, table_end + 4);
    if (names_size != member_count * name_row_bytes || names_offset > component_bytes ||
        component_bytes - names_offset > compatibility_bytes || names_size > component_bytes - names_offset)
        fail("bad AFS filename table");
    Roster roster{names_offset, {}};
    std::uint32_t end = 0, payload_bytes = 0;
    for (std::size_t i = 0; i < roster.members.size(); ++i) {
        const auto offset = u32(header, 8 + i * 8), bytes = u32(header, 12 + i * 8);
        if ((!i && offset != header_bytes) || offset < end || offset % header_bytes ||
            !bytes || offset > names_offset || bytes > names_offset - offset)
            fail("bad AFS member range");
        roster.members[i] = {offset, bytes};
        end = offset + bytes;
        payload_bytes += bytes;
    }
    if (component_bytes - payload_bytes != compatibility_bytes) fail("wrong AFS complement geometry");
    return roster;
}

} // namespace detail

inline std::optional<MemberIndex> index_raw_members(std::span<const std::uint8_t, header_bytes> header) {
    constexpr ::at1::model_resource::detail::Hash sha{
        0x78,0x32,0x65,0x37,0x22,0x52,0x14,0x0d,0x36,0xdf,0xd3,0xca,0xe8,0x4f,0x23,0xaf,
        0x7d,0x5f,0x6a,0xd8,0x6a,0xb1,0xd3,0x8c,0x3b,0x8b,0xe0,0xe0,0x0b,0xe3,0xbb,0xa6};
    if (::at1::model_resource::detail::sha256(header) != sha) return {};
    return detail::parse_header(header).members;
}

// Byte backing for archive 0, not a new CRI playback owner. File handles are
// supplied by the installed mount's existing no-follow file capability. This
// class is used under the shared mount lifetime lock with positioned I/O.
// read() is exact or throws; the guest-facing caller still stages publication.
template<class Handle>
class Bank {
public:
    using ReadFile = void (*)(const Handle &, std::uint64_t, char *, std::size_t);

    // open(filename) returns a held regular file, size(handle) returns its
    // exact byte length and read_file(handle, offset, out, bytes) reads exactly.
    template<class Open, class Size>
    Bank(Open open, Size size, ReadFile read_file) : read_file_(read_file) {
        using detail::fail;
        if (!read_file_) fail("missing file reader");
        {
            auto compatibility = open(compatibility_file);
            if (size(compatibility) != compatibility_bytes) fail("wrong compatibility size");
            read_file_(compatibility, 0, reinterpret_cast<char *>(compatibility_.data()), compatibility_.size());
        }
        constexpr ::at1::model_resource::detail::Hash sha{
            0x57,0x3d,0x11,0x88,0x8a,0x1e,0x63,0x18,0x57,0x37,0x8a,0x32,0x19,0x02,0x52,0xd8,
            0xd1,0xa4,0x80,0x21,0x98,0x6e,0xdc,0x08,0xf1,0x73,0xc9,0xb3,0x93,0x8b,0xd0,0xb0};
        if (::at1::model_resource::detail::sha256(compatibility_) != sha)
            fail("wrong retail compatibility digest");

        // The pinned complement begins with the unmodified AFS header. Its
        // original member table gives byte offsets, lengths and ordinal order.
        // No paths come from a guest request or an unverified manifest.
        const auto roster = detail::parse_header(std::span(compatibility_).template first<header_bytes>());
        const auto names_at = compatibility_bytes - (component_bytes - roster.names_offset);

        members_.reserve(member_count);
        std::uint32_t end = 0, gap_bytes = 0;
        for (std::size_t i = 0; i < member_count; ++i) {
            const auto [offset, bytes] = roster.members[i];
            gap_bytes += offset - end;
            const auto *name_data = reinterpret_cast<const char *>(compatibility_.data() + names_at + i * detail::name_row_bytes);
            const auto *zero = static_cast<const char *>(std::memchr(name_data, 0, detail::name_bytes));
            if (!zero) fail("unterminated AFS filename");
            const std::string_view name(name_data, zero - name_data);
            constexpr std::string_view safe = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
            if (name.find_first_not_of(safe) != std::string_view::npos ||
                name.size() <= 4 || name.front() == '.' || !name.ends_with(".adx"))
                fail("bad AFS filename");
            auto file = open(name);
            if (size(file) != bytes) fail("wrong installed member size");
            members_.push_back({offset, offset + bytes, gap_bytes, std::move(file)});
            end = offset + bytes;
        }
    }

    std::uint32_t member_size(std::size_t ordinal) const {
        if (ordinal >= members_.size()) return 0;
        const auto &member = members_[ordinal];
        return member.end - member.offset;
    }

    void read_member(std::size_t ordinal, std::uint64_t offset, void *out, std::size_t bytes) const {
        const auto length = member_size(ordinal);
        if (!length || offset > length || bytes > length - offset || (bytes && !out))
            detail::fail("read outside STREAM.AFS member");
        if (bytes) read_file_(members_[ordinal].file, offset, static_cast<char *>(out), bytes);
    }

    std::size_t read(std::uint64_t offset, void *out, std::size_t bytes) const {
        if (offset > component_bytes || bytes > component_bytes - offset || (bytes && !out))
            detail::fail("read outside STREAM.AFS");
        const auto result = bytes;
        auto *dst = static_cast<char *>(out);
        auto member = std::upper_bound(members_.begin(), members_.end(), offset,
            [](std::uint64_t at, const Member &m) { return at < m.end; });
        while (bytes) {
            const auto start = member == members_.end() ? component_bytes : member->offset;
            std::size_t n;
            if (offset < start) {
                // The complement is packed in increasing AFS byte order; map
                // backwards from the end of this gap, not from the next ADX.
                const auto remaining_gap = start - offset;
                const auto gap_end = member == members_.end() ? compatibility_bytes : member->gap_end;
                n = std::min<std::size_t>(bytes, remaining_gap);
                std::memcpy(dst, compatibility_.data() + (gap_end - remaining_gap), n);
            } else {
                n = std::min<std::size_t>(bytes, member->end - offset);
                read_file_(member->file, offset - start, dst, n);
                if (offset + n == member->end) ++member;
            }
            dst += n;
            offset += n;
            bytes -= n;
        }
        return result;
    }

private:
    struct Member {
        std::uint32_t offset, end, gap_end;
        Handle file;
    };
    ReadFile read_file_;
    std::array<std::uint8_t, compatibility_bytes> compatibility_{};
    std::vector<Member> members_;
};

} // namespace ps2::at1::installed_stream
