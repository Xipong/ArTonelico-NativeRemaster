#pragma once

#include "at1_sha256.hpp"
#include "ps2/os.hpp"
#include <at1/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace ps2::renderer::gpu::vulkan_pipeline_cache {

inline constexpr char filename[] = "native-vulkan-pipeline-cache.bin";
inline constexpr std::array<std::uint8_t, 8> version{'A', 'T', '1', 'V', 'K', 'P', 'C', 1};
inline constexpr auto header_size = version.size() + at1::identity::Hash{}.size();

inline std::vector<std::uint8_t> encode(std::span<const std::uint8_t> seed) {
    const auto digest = at1::identity::sha256(seed);
    std::vector<std::uint8_t> bytes;
    bytes.reserve(header_size + seed.size());
    bytes.insert(bytes.end(), version.begin(), version.end());
    bytes.insert(bytes.end(), digest.begin(), digest.end());
    bytes.insert(bytes.end(), seed.begin(), seed.end());
    return bytes;
}

inline std::span<const std::uint8_t> decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size() <= header_size || bytes.size() > header_size + AT1_VK_PIPELINE_CACHE_MAX_BYTES ||
        !std::equal(version.begin(), version.end(), bytes.begin())) return {};
    const auto seed = bytes.subspan(header_size);
    const auto digest = at1::identity::sha256(seed);
    if (!std::equal(digest.begin(), digest.end(), bytes.begin() + version.size())) return {};
    return seed;
}

inline std::vector<std::uint8_t> load() {
    const auto path = os::path(filename);
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory || status.type() == std::filesystem::file_type::not_found) return {};
    if (error || !std::filesystem::is_regular_file(status) || !os::path_without_links(path)) return {};
    const auto length = std::filesystem::file_size(path, error);
    if (error || length <= header_size || length > header_size + AT1_VK_PIPELINE_CACHE_MAX_BYTES) return {};
    const auto close = [](std::FILE *stream) { std::fclose(stream); };
    const std::unique_ptr<std::FILE, decltype(close)> file(os::open(filename, "rb"), close);
    if (!file) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    if (std::fread(bytes.data(), 1, bytes.size(), file.get()) != bytes.size() ||
        std::fgetc(file.get()) != EOF || std::ferror(file.get())) return {};
    return bytes;
}

// The PLAYER has already entered its exclusively owned user-data directory.
// Return whether a successful exit should publish the driver's accumulated cache.
inline bool enable(At1VkDevice device) {
    auto mode = os::env("AT1_VK_PIPELINE_CACHE");
    // Normal PLAYER launches reuse driver-bound programs. Keep explicit cold
    // and profiling runs available without making every player launch cold.
    if (mode.empty()) mode = "persist";
    if (mode == "off") return false;
    const bool write = mode == "record" || mode == "persist";
    const bool read = mode == "replay" || mode == "persist";
    if (!write && !read) {
        std::fputs("[at1-vulkan-cache] expected record, replay, persist or off\n", stderr);
        return false;
    }
    if (os::env("AT1_VK_GPU_PROFILE") == "1") {
        std::fputs("[at1-vulkan-cache] skipped for GPU profiling\n", stderr);
        return false;
    }
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    const auto bytes = read ? load() : std::vector<std::uint8_t>{};
    const auto seed = decode(bytes);
    const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    std::fprintf(stderr, "[at1-vulkan-cache] mode=%s file_bytes=%zu verified_bytes=%zu read_ms=%.3f\n",
        mode.c_str(), bytes.size(), seed.size(), ms);
    return at1VkDeviceEnablePipelineCache(device, seed.data(), seed.size()) && write;
}

inline void save(At1VkDevice device) {
    std::size_t written = 0;
    const auto start = std::chrono::steady_clock::now();
    const auto saved = at1VkDeviceExportPipelineCache(device,
        +[](const std::uint8_t *seed, std::size_t size, void *userdata) noexcept {
            auto &published = *static_cast<std::size_t *>(userdata);
            try {
                if (!os::path_without_links(os::path(filename))) return;
                const auto bytes = encode({seed, size});
                const std::string staging = std::string(filename) + ".stage-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
                std::string reason;
                if (!os::create_file_once(os::path(staging), bytes.data(), bytes.size(), reason)) return;
                if (os::move_replacing(staging, filename, &reason)) {
                    published = bytes.size();
                } else {
                    std::error_code error;
                    std::filesystem::remove(os::path(staging), error);
                }
            } catch (const std::exception &) {
                // Cache storage is optional and cannot fail gameplay or saves.
            }
        }, &written);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "[at1-vulkan-cache] export=%d written_bytes=%zu save_ms=%.3f\n", int(saved), written, ms);
}

} // namespace ps2::renderer::gpu::vulkan_pipeline_cache
