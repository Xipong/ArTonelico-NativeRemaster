#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::at1::data {

// AT1LAY01 maps original ISO byte ranges to component files starting at file
// offset zero. Mount retains the validated file handles, not just their names.
// SHA-256 fields are checked for wire syntax; full verification belongs to the
// offline producer/exporter. A mount is not a hash or a snapshot of file content.
class Layout {
public:
    struct Component {
        std::string path;
        std::uint64_t offset, size;
    };

    Layout();
    ~Layout();
    bool open(const std::filesystem::path &path, std::string &why);
    std::uint64_t logical_bytes() const;
    // Actual index-byte identity, not the self-declared logical/payload hashes.
    bool matches_retail_index() const;
    // Ordinals select the validated held files, without crossing extents.
    std::vector<Component> components() const;
    void read_component(std::size_t ordinal, std::uint64_t offset, void *out, std::size_t size);
    using ScanSink = std::function<void(std::span<const std::uint8_t>)>;
    // Complete file-relative stream, in order, with bounded temporary storage.
    // Sink spans live only during the callback. The layout lock remains held;
    // callbacks must not reenter this Layout or mount/disc operations.
    void scan_component(std::size_t ordinal, std::span<std::uint8_t> buffer, const ScanSink &sink);
    std::uint32_t named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output) const;
    // Exact logical read or exception. Failure may have filled part of out.
    std::size_t read(std::uint64_t offset, void *out, std::size_t size);

private:
    struct State;
    std::unique_ptr<State> state_;
    mutable std::mutex mutex_;
};

} // namespace ps2::at1::data
