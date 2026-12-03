#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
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
};

// Mount only an installed .at1layout component roster. ISO/PAK parsing belongs
// to the offline importer, not to the running game or a developer fallback.
bool open(const std::string &path);
void close();
bool is_open();
std::uint64_t mount_revision();
// Named PC assets; null output queries size. Zero indicates an unavailable member.
std::uint32_t named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output);
// Resolve SYSTEM.CNF without loading a second ELF buffer.
bool read_boot_program(std::string &program, std::string &why);
// Exact host byte I/O for native file consumers. No sector padding, temporary
// allocation, or second cache. Throws on a closed/out-of-range/short read or a
// backing-source error. A failed multi-extent read may have filled part
// of out; guest consumers must publish their staging buffer only on success.
void read_exact_bytes(std::uint64_t offset, void *out, std::size_t size);
struct NativeFile {
    std::uint64_t mount{};
    std::uint64_t size{};
    std::function<void(std::uint64_t, void *, std::size_t)> read;
};
NativeFile open_native_file(const std::string &name);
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
std::optional<ArchiveMember> archive_member(std::string_view name);
NativeRead prepare_archive_read(ArchiveMember member);
NativeRead prepare_native_read(std::uint64_t offset, std::size_t size);
// Use the installed EE movie mapping for full named-file ranges. Mixed
// movie/layout ranges keep their existing synchronous publication path.
NativeRead prepare_native_ee_read(std::uint32_t sector, std::uint32_t count);
bool native_read_current(std::uint64_t mount);
using ByteSink = std::function<void(std::size_t offset, const std::uint8_t *data, std::size_t size)>;
// Stage the exact logical range. Closed mount, source and allocation
// errors throw before the first callback. The sink
// owns publication policy and may use each pointer only during this call.
void read_native_bytes(std::uint64_t offset, std::size_t size, const ByteSink &sink);
// EE movie transport: translate the guest's sector packet through the pinned
// installed movie catalog, then read file-relative bytes on its held handles.
// Returns false without I/O if the packet intersects no admitted movie.
// Mixed packets preserve exact neighboring bytes and publish only on success.
bool read_native_movie(std::uint32_t sector, std::uint32_t count, const ByteSink &sink);
// File-relative reads select a single held component, not the LBA reader.
void read_native_file(const Entry &file, std::uint64_t offset, void *out, std::size_t size);
void read_native_file(const Entry &file, std::uint64_t offset, std::size_t size, const ByteSink &sink);
// Reattach an old save's sector + size to an exact file in the current roster.
Entry restore_file(Entry saved);
// Bounded whole-file load for module/LOADFILE consumers. Reads exact installed
// file bytes and publishes out only on success; source errors propagate with
// out empty. Missing/directory/oversized entries return false with out empty.
bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out);
std::optional<Entry> find(const std::string &path);  // Exact installed guest name.

}
