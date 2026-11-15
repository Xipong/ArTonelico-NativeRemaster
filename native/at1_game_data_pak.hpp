#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace ps2::at1::data {

// AT1PAK01 is a logical-sector transport, not a new EE/VU engine. Header SHA
// is provenance only; actual loaded ELF identity is checked by the host.
class Pak {
public:
    static constexpr std::uint32_t block_bytes = 65536;
    static constexpr std::size_t cache_blocks = 4;
    bool open(const std::filesystem::path &path, std::string &why);
    // Exact read or exception, including EOF overruns, truncation and CRC errors.
    // Zeroes are synthesized ONLY for explicitly indexed zero blocks.
    std::size_t read(std::uint64_t offset, void *out, std::size_t size);
    std::uint64_t logical_bytes() const { return logical_; }
    std::uint64_t physical_bytes() const { return physical_; }
    struct Stats { std::uint64_t physical_reads = 0, physical_bytes = 0, cache_hits = 0; };
    Stats stats() const;

private:
    struct Entry { std::uint64_t offset; std::uint32_t size, crc; };
    struct Cache {
        std::uint64_t block = UINT64_MAX;
        std::array<std::uint8_t, block_bytes> bytes{};
    };
    void exact(std::uint64_t offset, void *out, std::size_t size);
    mutable std::mutex mutex_;
    std::ifstream file_;
    std::uint64_t logical_ = 0, physical_ = 0;
    std::vector<Entry> index_;
    std::array<Cache, cache_blocks> cache_{};
    std::size_t next_ = 0;
    Stats stats_;
};

} // namespace ps2::at1::data
