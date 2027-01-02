#pragma once

#include "../upstream/runtime/core/runtime/include/ps2/native_file.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::at1::data {

// Owns the admitted catalogue, its open files and the authenticated in-memory
// program. CDVD requests use historic sector coordinates; lookup never resolves
// a guest name on disk.
class Layout {
public:
    Layout();
    ~Layout();
    bool open(const std::filesystem::path &path, std::string &why);
    // Actual index-byte identity, not the self-declared logical/payload hashes.
    bool matches_retail_index() const;
    std::size_t component_count() const;
    // Exact admitted guest names, including the pinned retail directories.
    // Metadata carries no publication revision until its owner stamps mount.
    std::optional<NativeFileInfo> find(std::string_view name) const;
    // Ordinals select the validated held files, without crossing extents.
    // Identity declared by the admitted install index, not a new payload scan.
    std::optional<std::array<std::uint8_t, 32>> component_declared_sha256(std::size_t ordinal) const;
    NativeFile open_component(std::size_t ordinal) const;
    void read_resource_range(std::string_view name, std::uint64_t offset, std::span<std::uint8_t> output) const;
    struct ArchiveMember { std::uint32_t ordinal, bytes; };
    std::optional<ArchiveMember> archive_member(std::string_view name) const;
    // Mounted immutable payload owner. Revalidates backing identity on reuse;
    // guest allocations and async publication retain their own read-only lease.
    using ArchiveLease = std::shared_ptr<const std::vector<std::uint8_t>>;
    // Same bytes as the guest's SLPS file. A restart can retain the image
    // independently of the mount and its open files.
    ArchiveLease program_image() const;
    ArchiveLease named_resource(std::string_view name, std::size_t limit) const;
    ArchiveLease archive_resource(ArchiveMember member) const;
    // Optional host-only preparation. The task pins exactly this mounted state.
    std::function<void()> prepare_archive_warm(ArchiveMember member) const;
    void report_archive_stats() const;
    // Archive 0 track ordinals address the individual installed ADX files.
    NativeFile open_stream_member(std::uint32_t ordinal) const;
    // The IOP can request the last full sector of a source file.
    std::function<void(void *)> prepare_file_sectors(std::uint32_t sector, std::uint32_t count) const;

private:
    struct State;
    std::shared_ptr<const State> snapshot() const;
    std::shared_ptr<const State> state_;
    // Serializes publication. Slow validation, I/O and retirement own a
    // complete mount outside this lock.
    mutable std::shared_mutex mutex_;
};

} // namespace ps2::at1::data
