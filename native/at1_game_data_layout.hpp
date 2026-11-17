#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace ps2::at1::data {

// AT1LAY01 maps original ISO byte ranges to component files starting at file
// offset zero. Mount retains the validated file handles, not just their names.
// SHA-256 fields are checked for wire syntax; full verification belongs to the
// offline producer/exporter. A mount is not a hash or a snapshot of file content.
class Layout {
public:
    Layout();
    ~Layout();
    bool open(const std::filesystem::path &path, std::string &why);
    std::uint64_t logical_bytes() const;
    // Exact logical read or exception. Failure may have filled part of out.
    std::size_t read(std::uint64_t offset, void *out, std::size_t size);

private:
    struct State;
    std::unique_ptr<State> state_;
    mutable std::mutex mutex_;
};

} // namespace ps2::at1::data
