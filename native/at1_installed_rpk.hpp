#pragma once

#include "at1_sha256.hpp"
#include "ps2/installed_catalog.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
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

using FileInfo = installed_file::Identity;

[[noreturn]] inline void fail(const char *why) {
    throw std::runtime_error(std::string("installed RPK: ") + why);
}

template<class Handle>
class Bank : public installed_file::Catalog<Handle, member_count> {
    using Base = installed_file::Catalog<Handle, member_count>;
    using Source = installed_file::Source<Handle>;
    using Bytes = std::vector<std::uint8_t>;
    static constexpr std::size_t records_size = member_count * 12, names_size = 67894;

    static std::shared_ptr<const Bytes> authenticate(const Handle &index, typename Source::Inspect inspect,
                                                     typename Source::Read read_file) {
        // The installed index is the exact EE records followed by their names.
        // Authenticate the whole file before following any pointer or path.
        if (inspect(index).size != records_size + names_size) fail("wrong resource catalog size");
        auto storage = std::make_shared<std::vector<std::uint8_t>>(records_size + names_size);
        auto &catalog = *storage;
        read_file(index, 0, reinterpret_cast<char *>(catalog.data()), catalog.size());
        constexpr ::at1::identity::Hash sha{
            0x75,0x69,0x1f,0x7e,0xe1,0x4a,0x3f,0xe1,0xab,0x30,0x86,0x48,0xc0,0x6c,0x85,0xc4,
            0x11,0xec,0xb7,0x17,0x7f,0xa7,0x95,0xd5,0xd4,0x22,0x6e,0x67,0x9e,0x51,0x51,0xb8};
        if (::at1::identity::sha256(catalog) != sha) fail("wrong resource catalog SHA-256");
        return storage;
    }

    static installed_file::CatalogEntry entry(const Bytes &catalog, std::size_t i) {
        const auto word = [](const std::uint8_t *p) {
            return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                   std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
        };
        const auto *names = reinterpret_cast<const char *>(catalog.data() + records_size);
        const auto *record = catalog.data() + i * 12;
        return {names + (word(record) - 0x8fc408u), word(record + 8)};
    }
public:
    Bank(const Handle &index, typename Base::OpenFile open, typename Source::Inspect inspect,
         typename Source::Read read_file, std::size_t admission_lanes = 1, typename Base::PrepareFile prepare = {})
        : Base(authenticate(index, inspect, read_file), entry, std::move(open), inspect, read_file,
               std::min<std::size_t>(admission_lanes, 8), 64u << 20, std::move(prepare)) {}
};

} // namespace ps2::at1::installed_rpk
