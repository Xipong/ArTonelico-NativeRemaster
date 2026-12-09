#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::disc {

inline constexpr std::uint32_t kSector = 2048;

struct Entry {
    std::uint32_t sector;
    std::uint32_t size;
    bool directory;
    std::size_t component = 0; // Native component ordinal + 1; never serialized.
    std::uint64_t mount = 0;
    bool movie = false;
};

// Mount only an installed .at1layout component roster. ISO/PAK parsing belongs
// to the offline importer, not to the running game or a developer fallback.
bool open(const std::string &path);
bool open_installation(const std::string &directory);
void close();
bool is_open();
void require_installed_game();
std::uint64_t mount_revision();
using AssetBytes = std::shared_ptr<const std::vector<std::uint8_t>>;
AssetBytes named_resource(std::string_view name, std::size_t limit);
struct NativeFile {
    std::uint64_t mount{};
    std::uint64_t size{};
    std::function<void(std::uint64_t, void *, std::size_t)> read;
};
NativeFile open_native_file(const std::string &name);
// Return the installed index's declared identity for a current component.
// This does not authenticate the payload; install/import verification owns that.
std::optional<std::array<std::uint8_t,32>> component_declared_sha256(const Entry &file);
// Open an SFD from the authenticated retail movie catalog.
NativeFile open_native_movie(const std::string &name);
// Archive 0 ADX, relative to one bounded member of the mounted source.
NativeFile open_native_stream_member(std::uint32_t member);
// Render/IOP owner prepares an exact worker read against the held mounted
// layout. The worker only calls read; the owner checks mount before publishing.
struct NativeRead {
    std::uint64_t mount{};
    std::function<void(void *)> read;
};
// Archive ordinals are stable across raw and split installs of the admitted
// retail layout. Work owns the mount while the caller owns publication.
struct ArchiveMember { std::uint32_t ordinal, bytes; };
struct ArchiveRead {
    std::uint64_t mount{};
    std::function<AssetBytes()> read;
};
std::optional<ArchiveMember> archive_member(std::string_view name);
ArchiveRead prepare_archive_read(ArchiveMember member);
NativeRead prepare_sector_read(std::uint32_t sector, std::uint32_t count);
bool native_read_current(std::uint64_t mount);
using ByteSink = std::function<void(std::size_t offset, const std::uint8_t *data, std::size_t size)>;
// Stage complete sectors of a single installed file. Closed mount, source and allocation
// errors throw before the first callback. The sink
// owns publication policy and may use each pointer only during this call.
void read_sectors(std::uint32_t sector, std::uint32_t count, const ByteSink &sink);
// The CRI device-control ABI may request the original location as metadata.
std::optional<std::uint32_t> native_movie_sector(const std::string &name);
// File-relative reads select a single held component, not the LBA reader.
void read_native_file(const Entry &file, std::uint64_t offset, void *out, std::size_t size);
void read_native_file(const Entry &file, std::uint64_t offset, std::size_t size, const ByteSink &sink);
// Bounded whole-file load for module/LOADFILE consumers. Reads exact installed
// file bytes and publishes out only on success; source errors propagate with
// out empty. Missing/directory/oversized entries return false with out empty.
bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out);
std::optional<Entry> find(const std::string &path);  // Exact installed guest name.

}
