#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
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

using Reader = std::function<std::size_t(std::uint64_t offset, void *out, std::size_t size)>;
using Probe = std::function<bool(std::uint64_t offset, std::size_t size)>;

// Native path mount accepts only a .at1layout component index. The callback
// overload is for Web and developer sources; it does not open host files.
bool open(const std::string &path);
// CPU fixtures for split, arbitrary logical layouts. Not a launcher mode.
bool open_component_fixture(const std::string &path);
bool open(const std::string &name, std::uint64_t size, Reader reader, Probe probe = {});
void close();
bool is_open();
bool is_native_data();
// Named PC assets; null output queries size. Zero indicates an unavailable member.
std::uint32_t named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output);
// Resolve SYSTEM.CNF without loading a second ELF buffer.
bool read_boot_program(std::string &program, std::string &why);
bool read(std::uint32_t sector, std::uint32_t count, void *out);
// Exact host byte I/O for native file consumers. No sector padding, temporary
// allocation, or second cache. Throws on a closed/out-of-range/short read or a
// backing-source error. A failed multi-extent read may have filled part
// of out; guest consumers must publish their staging buffer only on success.
void read_exact_bytes(std::uint64_t offset, void *out, std::size_t size);
using ByteSink = std::function<void(std::size_t offset, const std::uint8_t *data, std::size_t size)>;
// Stage the exact component request. Returns false without invoking the sink
// for callback sources.
// Native source/allocation errors throw before the first callback. The sink
// owns publication policy and may use each pointer only during this call.
bool read_native_bytes(std::uint64_t offset, std::size_t size, const ByteSink &sink);
// EE movie transport: translate the guest's sector packet through the pinned
// installed movie catalog, then read file-relative bytes on its held handles.
// Returns false without I/O if the packet intersects no admitted movie.
// Mixed packets preserve exact neighboring bytes and publish only on success.
bool read_native_movie(std::uint32_t sector, std::uint32_t count, const ByteSink &sink);
// File-relative reads select a single held component, not the LBA reader.
void read_native_file(const Entry &file, std::uint64_t offset, void *out, std::size_t size);
bool read_native_file(const Entry &file, std::uint64_t offset, std::size_t size, const ByteSink &sink);
using ScanSink = std::function<void(std::span<const std::uint8_t>)>;
// Full mounted component stream for source authentication. The sink runs under
// the mount lock and must not reenter disc I/O. No cached hash or source bytes.
void scan_native_file(const Entry &file, std::span<std::uint8_t> buffer, const ScanSink &sink);
// Reattach an old save's sector + size to an exact file in the current roster.
Entry restore_file(Entry saved);
// Bounded whole-file load for existing module/LOADFILE consumers. Native data
// reads exact file bytes and publishes out only on success; container errors
// propagate with out empty. Callback sources keep read()'s sector zero padding:
// false can still leave a zero-filled file, so the caller retains its existing
// decision whether to accept that buffer. Missing/directory/oversized entries
// return false with out empty. Empty files succeed without backing I/O.
bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out);
bool ready(std::uint32_t sector, std::uint32_t count);
std::optional<Entry> find(const std::string &path);  // layer 0's file system first, as cdvdman's sceCdSearchFile
std::optional<Entry> find(const std::string &path, int layer);  // sceCdLayerSearchFile: layer 1's entry when it has one
std::uint32_t layer1_start();
std::uint64_t sector_count();

// Developer/test utility: read SYSTEM.CNF's BOOT2 file from the mounted logical disc without extracting it.
// Host allocation limits: 64 KiB for SYSTEM.CNF and 128 MiB for the ELF (including non-loadable/debug data).
// On failure outputs are cleared and why explains the problem.
bool read_boot_elf(std::string &program, std::vector<std::uint8_t> &elf, std::string &why);

}
