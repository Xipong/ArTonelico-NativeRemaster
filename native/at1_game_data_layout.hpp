#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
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
    std::uint32_t named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output) const;
    void read_resource_range(std::string_view name, std::uint64_t offset, std::span<std::uint8_t> output) const;
    struct ArchiveMember { std::uint32_t ordinal, bytes; };
    std::optional<ArchiveMember> archive_member(std::string_view name) const;
    // Mounted immutable payload owner. Revalidates backing identity on reuse;
    // guest allocations and async publication retain their own read-only lease.
    using ArchiveLease = std::shared_ptr<const std::vector<std::uint8_t>>;
    ArchiveLease archive_resource(ArchiveMember member) const;
    // Archive 0 track ordinals address the individual installed ADX files.
    std::uint32_t stream_member_size(std::uint32_t ordinal) const;
    void read_stream_member(std::uint32_t ordinal, std::uint64_t offset, void *out, std::size_t size) const;
    // Exact logical read or exception. Failure may have filled part of out.
    std::size_t read(std::uint64_t offset, void *out, std::size_t size);

private:
    struct State;
    std::unique_ptr<State> state_;
    // Admission/reopen is exclusive. Each exact read holds the accepted
    // state alive, but readers have independent positioned backing I/O.
    mutable std::shared_mutex mutex_;
};

} // namespace ps2::at1::data
