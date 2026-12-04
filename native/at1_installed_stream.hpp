#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1::installed_stream {

inline constexpr std::string_view component_path = "audio/STREAM/STREAM.AFS";
inline constexpr std::uint64_t component_offset = 1895225344;
inline constexpr std::uint32_t component_bytes = 703291392;
inline constexpr std::string_view component_sha256 =
    "ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def";
inline constexpr std::string_view track_catalog = "tracks.at1";
inline constexpr std::size_t member_count = 121;
inline constexpr bool matches_component(std::string_view path, std::uint64_t offset,
                                        std::uint64_t bytes, std::string_view sha256) {
    return path == component_path && offset == component_offset && bytes == component_bytes &&
           sha256 == component_sha256;
}

template<class Handle>
class Bank {
public:
    using ReadFile = void (*)(const Handle &, std::uint64_t, char *, std::size_t);

    // open(filename) returns a held regular file, size(handle) returns its
    // exact byte length and read_file(handle, offset, out, bytes) reads exactly.
    template<class Open, class Size>
    Bank(Open open, Size size, ReadFile read_file) : read_file_(read_file) {
        constexpr std::size_t record_bytes = 36, name_bytes = 32;
        const auto catalog = open(track_catalog);
        std::array<std::uint8_t, member_count * record_bytes> records{};
        if (size(catalog) != records.size()) throw std::runtime_error("wrong installed music catalog size");
        read_file_(catalog, 0, reinterpret_cast<char *>(records.data()), records.size());
        std::set<std::string> names;
        members_.reserve(member_count);
        for (std::size_t i = 0; i < member_count; ++i) {
            const auto *row = records.data() + i * record_bytes;
            const auto length = std::uint32_t(row[0]) | std::uint32_t(row[1]) << 8 |
                                std::uint32_t(row[2]) << 16 | std::uint32_t(row[3]) << 24;
            const auto *name = reinterpret_cast<const char *>(row + 4);
            const auto *end = static_cast<const char *>(std::memchr(name, 0, name_bytes));
            if (!end || !length) throw std::runtime_error("invalid installed music entry");
            const std::string_view path(name, end);
            constexpr std::string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
            if (path.size() <= 4 || !path.ends_with(".adx") || path.front() == '.' ||
                path.find_first_not_of(allowed) != path.npos)
                throw std::runtime_error("invalid installed track name");
            std::string key(path);
            for (auto &ch : key) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
            if (!names.emplace(std::move(key)).second) throw std::runtime_error("duplicate installed track");
            auto file = open(path);
            if (size(file) != length) throw std::runtime_error("wrong installed track size");
            members_.push_back({length, std::move(file)});
        }
    }

    std::uint32_t member_size(std::size_t ordinal) const {
        if (ordinal >= members_.size()) return 0;
        const auto &member = members_[ordinal];
        return member.bytes;
    }

    void read_member(std::size_t ordinal, std::uint64_t offset, void *out, std::size_t bytes) const {
        const auto length = member_size(ordinal);
        if (!length || offset > length || bytes > length - offset || (bytes && !out))
            throw std::runtime_error("read outside installed music track");
        if (bytes) read_file_(members_[ordinal].file, offset, static_cast<char *>(out), bytes);
    }

private:
    struct Member {
        std::uint32_t bytes;
        Handle file;
    };
    ReadFile read_file_;
    std::vector<Member> members_;
};

} // namespace ps2::at1::installed_stream
