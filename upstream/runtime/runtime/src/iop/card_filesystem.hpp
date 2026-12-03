#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::card {

enum class Status { ok, absent, unformatted, corrupt, missing, exists, denied, full, range };

using Timestamp = std::array<std::uint8_t, 8>;

struct Entry {
    std::string name;
    std::uint16_t mode{};
    std::uint32_t length{};
    Timestamp created{}, modified{};
    std::uint32_t attributes{};
};

struct Result {
    Status status{};
    std::size_t count{};
};

// Operates on the mounted owner's image with its lock held. Each mutating
// call stages the affected pages and publishes them together on success.
Result free_clusters(std::span<const std::uint8_t> image);
Result list(std::span<const std::uint8_t> image, std::string_view pattern, std::size_t skip, std::span<Entry> entries);
Result count(std::span<const std::uint8_t> image, std::string_view pattern, std::size_t skip);
Status stat(std::span<const std::uint8_t> image, std::string_view path, Entry &entry);
Result read(std::span<const std::uint8_t> image, std::string_view path, std::size_t position,
            std::span<std::uint8_t> destination);
Result write(std::span<std::uint8_t> image, std::string_view path, std::size_t position,
             std::span<const std::uint8_t> source, const Timestamp &now);
Status mkdir(std::span<std::uint8_t> image, std::string_view path, const Timestamp &now);
Status create(std::span<std::uint8_t> image, std::string_view path, const Timestamp &now);
Status set_directory_mode(std::span<std::uint8_t> image, std::string_view path, std::uint16_t mode);
Status erase(std::span<std::uint8_t> image, std::string_view path, const Timestamp &now);

}
