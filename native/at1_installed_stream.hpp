#pragma once

#include "ps2/retained_bank.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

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
class Bank : public installed_file::RetainedBank<Handle, member_count, 32> {
    using Base = installed_file::RetainedBank<Handle, member_count, 32>;
public:
    template<class Open, class Size>
    Bank(Open open, Size size, typename Base::ReadFile read_file)
        : Base(track_catalog, ".adx", std::move(open), std::move(size), read_file) {}
};

} // namespace ps2::at1::installed_stream
