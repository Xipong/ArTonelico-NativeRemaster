#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "load_stats.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_game_data_pak.hpp"
#include <memory>
#include <stdexcept>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string_view>

namespace ps2::disc {

namespace {

std::shared_ptr<at1::data::Pak> g_native_pak;
std::shared_ptr<at1::data::Layout> g_native_layout;
Reader g_reader;
Probe g_probe;
std::uint64_t g_size = 0;
std::uint32_t g_layer1 = 0;
std::map<std::string, Entry> g_index;
// A two-layer disc has a file system on each layer, often with the same paths in both. The plain search (cdvdman's sceCdSearchFile,
// fileio's cdrom0:) reads layer 0's only, so g_index keeps layer 0's entry when both have a path; g_index1 holds layer 1's entries for
// sceCdLayerSearchFile with layer 1 (ps2sdk cdvdman.c, AFL-2.0: sceCdSearchFile is sceCdLayerSearchFile(..., 0), and only layer 1 adds
// the layer's start). Before 2026-11-10 layer 1's entry replaced layer 0's, and Champions of Norrath (public issue 57) got the layer 1
// copy of \BG\DATA, read its directory (whose sectors count from layer 1's start) and loaded its data from the wrong layer.
std::map<std::string, Entry> g_index1;
bool g_walking_layer1 = false;
bool g_indexed = false;  // the reads while the file system is being read are not the game's

std::uint32_t u32(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The image is untrusted (a damaged rip, or a crafted file): a directory that cannot be right is left out with one line, never
// read past its buffer. No real directory is near this size (a record is at least 34 bytes: 16 MiB is half a million names).
constexpr std::uint32_t kMaxDirectory = 16u << 20;

void damaged(const std::string &prefix, std::uint32_t sector, const char *why) {
    static int lines = 0;
    if (lines++ < 20) std::fprintf(stderr, "[disc] damaged directory '%s' at sector %u: %s (left out)\n", prefix.c_str(), sector, why);
}

void walk(std::uint32_t base, std::uint32_t lba, std::uint32_t size, const std::string &prefix, int depth, std::set<std::uint64_t> &seen) {
    if (depth > 16) return;
    // A directory that points back at itself or at a parent would be walked again and again: each extent is walked once.
    if (!seen.insert(std::uint64_t{base} + lba).second) return;
    if (size > kMaxDirectory) return damaged(prefix, base + lba, "too large");
    std::vector<std::uint8_t> data((size + kSector - 1) / kSector * kSector);
    if (!read(base + lba, static_cast<std::uint32_t>(data.size() / kSector), data.data())) return;
    std::size_t off = 0;
    while (off < size) {
        const std::uint8_t length = data[off];
        if (!length) {
            off = (off / kSector + 1) * kSector;
            continue;
        }
        // ISO 9660 (ECMA-119 9.1): a directory record is 33 bytes plus the name (at least one byte), all inside the directory.
        if (length < 34 || off + length > data.size()) return damaged(prefix, base + lba, "a record runs past its end");
        const std::uint8_t *rec = &data[off];
        off += length;
        const std::uint8_t name_len = rec[32];
        if (33u + name_len > length) {
            damaged(prefix, base + lba, "a name runs past its record");
            continue;
        }
        std::string name(reinterpret_cast<const char *>(rec + 33), name_len);
        if (name_len == 1 && (name[0] == 0 || name[0] == 1)) continue;
        const auto semi = name.find(';');
        if (semi != std::string::npos) name = name.substr(0, semi);
        const std::string path = prefix + upper(name);
        const bool dir = rec[25] & 2;
        const Entry entry{base + u32(rec + 2), u32(rec + 10), dir};
        if (g_walking_layer1) {
            g_index1[path] = entry;
            g_index.emplace(path, entry);  // layer 0's entry wins
        } else {
            g_index[path] = entry;
        }
        if (dir) walk(base, u32(rec + 2), u32(rec + 10), path + "/", depth + 1, seen);
    }
}

void index_layer(std::uint32_t pvd_sector, std::uint32_t base) {
    std::uint8_t pvd[kSector];
    if (!read(pvd_sector, 1, pvd) || std::memcmp(pvd, "\x01" "CD001", 6) != 0) return;
    const std::uint32_t root_lba = u32(pvd + 158);
    std::uint32_t root_size = u32(pvd + 166);
    if (root_size < 34) {
        std::uint8_t sec[kSector];
        if (read(base + root_lba, 1, sec) && sec[0] >= 34 && u32(sec + 2) == root_lba)
            root_size = u32(sec + 10);
    }
    std::set<std::uint64_t> seen;
    walk(base, root_lba, root_size, "", 0, seen);
}

void self_check();

void clear_mount() {
    g_reader = {};
    g_probe = {};
    g_native_pak.reset();
    g_native_layout.reset();
    g_index.clear();
    g_index1.clear();
    g_size = 0;
    g_layer1 = 0;
    g_indexed = false;
    g_walking_layer1 = false;
}

template<class Source>
bool mount_native(const std::string &name, const std::filesystem::path &path, std::shared_ptr<Source> &mounted) {
    try {
        auto source = std::make_shared<Source>();
        std::string why;
        if (!source->open(path, why)) {
            std::fprintf(stderr, "[disc] %s: %s\n", name.c_str(), why.c_str());
            return false;
        }
        if (!open(name, source->logical_bytes(), [source](std::uint64_t at, void *out, std::size_t n) {
                return source->read(at, out, n);
            })) return false;
        mounted = std::move(source);
        return true;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[disc] native index read failed: %s\n", error.what());
        clear_mount();
        return false;
    }
}

}

bool open(const std::string &path) {
    // Captured ownership closes all backing handles on replacement, including
    // failed native mounts. An explicit native suffix always owns dispatch.
    clear_mount();
    const auto host_path = os::path(path);
    const auto extension = upper(os::utf8(host_path.extension()));
    if (extension == ".AT1LAYOUT") return mount_native(path, host_path, g_native_layout);
    if (extension == ".AT1PAK") return mount_native(path, host_path, g_native_pak);

    std::shared_ptr<std::FILE> file(os::open(path, "rb"), [](std::FILE *f) { if (f) std::fclose(f); });
    if (!file) return false;
    std::uint8_t magic[8]{};
    const auto magic_size = std::fread(magic, 1, sizeof(magic), file.get());
    // Recognize the family, not just the supported version. No raw ISO fallback
    // for a damaged/unknown native container, even with a non-native suffix.
    if (magic_size >= 6 && !std::memcmp(magic, "AT1LAY", 6)) return mount_native(path, host_path, g_native_layout);
    if (magic_size >= 6 && !std::memcmp(magic, "AT1PAK", 6)) return mount_native(path, host_path, g_native_pak);
#if defined(_WIN32)
    const long long end = _fseeki64(file.get(), 0, SEEK_END) == 0 ? _ftelli64(file.get()) : -1;
#else
    const long long end = fseeko(file.get(), 0, SEEK_END) == 0 ? static_cast<long long>(ftello(file.get())) : -1;
#endif
    if (end < 0) return false;
    return open(path, static_cast<std::uint64_t>(end), [file](std::uint64_t offset, void *out, std::size_t bytes) -> std::size_t {
#if defined(_WIN32)
        if (_fseeki64(file.get(), static_cast<long long>(offset), SEEK_SET) != 0) return 0;
#else
        if (fseeko(file.get(), static_cast<off_t>(offset), SEEK_SET) != 0) return 0;
#endif
        return std::fread(out, 1, bytes, file.get());
    });
}

bool open(const std::string &name, std::uint64_t size, Reader reader, Probe probe) {
    clear_mount();
    g_reader = std::move(reader);
    g_probe = std::move(probe);
    g_size = size;
    std::uint8_t pvd[kSector]{};
    if (size < 17 * kSector || !read(16, 1, pvd) || std::memcmp(pvd, "\x01" "CD001\x01", 7)) {
        clear_mount();
        return false;
    }
    index_layer(16, 0);
    const std::uint32_t layer0 = u32(pvd + 80);
    for (std::uint32_t s = layer0; s < layer0 + 64 && static_cast<std::uint64_t>(s) * kSector < g_size; ++s) {
        std::uint8_t probe[kSector];
        if (read(s, 1, probe) && std::memcmp(probe, "\x01" "CD001", 6) == 0) {
            g_layer1 = s - 16;
            g_walking_layer1 = true;
            index_layer(s, g_layer1);
            g_walking_layer1 = false;
            break;
        }
    }
    std::fprintf(stderr, "[disc] %s: %zu files, %llu sectors, layer 1 at %u\n", name.c_str(), g_index.size(),
                 static_cast<unsigned long long>(g_size / kSector), g_layer1);
    g_indexed = true;
    if (!os::env("PS2_DISC_CHECK").empty()) self_check();
    return true;
}

bool is_open() { return static_cast<bool>(g_reader); }
bool is_native_data() { return g_native_pak || g_native_layout; }

void read_exact_bytes(std::uint64_t offset, void *out, std::size_t size) {
    if (!g_reader || offset > g_size || size > g_size - offset || (size && !out))
        throw std::runtime_error("[disc] exact byte read outside image or closed reader");
    if (!size) return;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    const auto got = g_reader(offset, out, size);
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] exact disc read of %zu bytes at offset %llu took %.1f ms\n", size,
                         static_cast<unsigned long long>(offset), ms);
    }
    if (got != size) throw std::runtime_error("[disc] short exact byte read");
}

bool read_native_bytes(std::uint64_t offset, std::size_t size, const ByteSink &sink) {
    // Keep the mounted source alive even if a sink replaces the disc. Pak pins
    // every verified block before the first callback, including across eviction.
    const auto pak = g_native_pak;
    const auto layout = g_native_layout;
    if (!pak && !layout) return false;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    if (pak) {
        pak->read_spans(offset, size, sink);
    } else {
        // Components have no cached block snapshots. Stage this request only
        // so no partial read can reach a guest sink, including across files.
        if (offset > g_size || size > g_size - offset || (size && !sink))
            throw std::runtime_error("[disc] span read outside logical disc or missing sink");
        if (size) {
            auto bytes = std::make_unique_for_overwrite<std::uint8_t[]>(size);
            layout->read(offset, bytes.get(), size);
            sink(0, bytes.get(), size);
        }
    }
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] native transfer of %zu bytes at offset %llu took %.1f ms\n", size,
                         static_cast<unsigned long long>(offset), ms);
    }
    return true;
}

bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out) {
    out.clear();
    const auto entry = find(path);
    if (!g_reader || !entry || entry->directory) return false;
    // Limits belong to the consumer (a small configuration, module or EE ELF),
    // not to the image's unchecked file length. Check before allocating.
    if (entry->size > limit) {
        std::fprintf(stderr, "[disc] %s: %u bytes is too large to load whole (damaged image?)\n", path.c_str(), entry->size);
        return false;
    }
    if (!entry->size) return true;
    std::vector<std::uint8_t> data;
    if (is_native_data()) {
        const auto offset = std::uint64_t{entry->sector} * kSector;
        if (offset > g_size || entry->size > g_size - offset)
            throw std::runtime_error("[disc] native file extent outside image");
        data.resize(entry->size);
        read_exact_bytes(offset, data.data(), data.size());
        out = std::move(data);
        return true;
    }
    // Keep the legacy short-read/zero-fill contract, including its boolean.
    // Some callers discard a false result; the IOP module reader used the
    // zero-filled file even then. Do not silently change either convention.
    const auto count = (std::uint64_t{entry->size} + kSector - 1) / kSector;
    if (count > std::numeric_limits<std::size_t>::max() / kSector) return false;
    data.resize(static_cast<std::size_t>(count) * kSector);
    const bool ok = read(entry->sector, static_cast<std::uint32_t>(count), data.data());
    data.resize(entry->size);
    out = std::move(data);
    return ok;
}

bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    if (!g_reader) return false;
    const cost::Timer time_it(cost::kDisc);
    const std::size_t want = static_cast<std::size_t>(count) * kSector;
    if (cost::g_on) cost::g_disc_bytes += want;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    const std::size_t got = g_reader(static_cast<std::uint64_t>(sector) * kSector, out, want);
    if (hitch::on()) {  // PS2_HITCH_LOG=<ms>: a disc read that held the game up (one third of the limit, since a frame has other work too)
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] disc read of %u sectors at sector %u (%.1f MB) took %.1f ms\n", count, sector, want / 1048576.0, ms);
    }
    if (got < want) std::memset(static_cast<std::uint8_t *>(out) + got, 0, want - got);
    // A game on a two-layer disc reads the second layer with the same sector numbers, which simply continue: the layer
    // boundary is not a gap in the image. Say so once, and say it when a read comes back short (the rest is filled with
    // zeros, which would otherwise go unnoticed). PS2_TRACE_DISC=1 prints every read in layer 1 and past the 4 GiB line.
    static const bool trace = !os::env("PS2_TRACE_DISC").empty();
    static std::uint32_t short_reads = 0, layer1_reads = 0;
    if (g_indexed && g_layer1 && count && sector + count > g_layer1 && (!layer1_reads++ || trace))
        std::fprintf(stderr, "[disc] read in layer 1: sector %u count %u (read %u)\n", sector, count, layer1_reads);
    if (got < want && count && short_reads++ < 20)
        std::fprintf(stderr, "[disc] short read: sector %u count %u, %zu of %zu bytes (the rest is zero)\n", sector, count, got, want);
    return got > 0 || !count;
}

namespace {

// FNV-1a of one sector, to compare with the same sector read by another program (scripts/disc.py reads the image with
// plain Python). The 4 GiB line lies in the second layer of a two-layer disc, and a read there is the one a 32-bit offset
// would get wrong.
std::uint64_t checksum(std::uint32_t sector) {
    std::uint8_t data[kSector];
    read(sector, 1, data);
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const std::uint8_t b : data) h = (h ^ b) * 0x100000001B3ull;
    return h;
}

void self_check() {
    const std::uint32_t last = static_cast<std::uint32_t>(g_size / kSector ? g_size / kSector - 1 : 0);
    for (const std::uint32_t s : {0u, 16u, g_layer1, g_layer1 + 16u, (1u << 21) - 1u, 1u << 21, (1u << 21) + 1u, last})
        if (s <= last) std::fprintf(stderr, "[disc-check] sector %u fnv1a %016llx\n", s, static_cast<unsigned long long>(checksum(s)));
    for (const auto &[path, entry] : g_index)
        if (g_layer1 && !entry.directory && entry.sector >= g_layer1) {
            const std::uint32_t end = entry.sector + (entry.size ? (entry.size - 1) / kSector : 0);
            std::fprintf(stderr, "[disc-check] layer 1 file %s: sectors %u to %u, first %016llx, last %016llx\n", path.c_str(), entry.sector, end,
                         static_cast<unsigned long long>(checksum(entry.sector)), static_cast<unsigned long long>(checksum(end)));
        }
}

}

bool ready(std::uint32_t sector, std::uint32_t count) {
    return !g_probe || g_probe(static_cast<std::uint64_t>(sector) * kSector, static_cast<std::size_t>(count) * kSector);
}

namespace {
std::string index_key(const std::string &raw) {
    std::string path = raw;
    const auto colon = path.find(':');
    if (colon != std::string::npos) path = path.substr(colon + 1);
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto semi = path.find(';');
    if (semi != std::string::npos) path = path.substr(0, semi);
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    return upper(path);
}
}

std::optional<Entry> find(const std::string &raw) {
    auto it = g_index.find(index_key(raw));
    if (it == g_index.end()) return std::nullopt;
    return it->second;
}

std::optional<Entry> find(const std::string &raw, int layer) {
    if (layer != 0) {
        const auto it = g_index1.find(index_key(raw));
        if (it != g_index1.end()) return it->second;
    }
    return find(raw);  // layer 0, a one-layer disc, or a path only layer 0 has (as before)
}

namespace {

bool read_boot_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out, std::string &why) {
    const auto entry = find(path);
    if (!entry || entry->directory) {
        why = path + ": file not found in the disc image";
        return false;
    }
    const std::uint64_t offset = std::uint64_t{entry->sector} * kSector;
    if (!entry->size || entry->size > limit || offset > g_size || entry->size > g_size - offset) {
        why = path + ": empty, too large or outside the disc image";
        return false;
    }
    out.resize(entry->size);
    // Boot is host I/O. Guest read() pads short sector reads with zeroes; here every file byte must be present.
    if (g_reader(offset, out.data(), out.size()) != out.size()) {
        out.clear();
        why = path + ": short read from the disc image";
        return false;
    }
    return true;
}

std::string_view trim_boot_value(std::string_view text) {
    const auto begin = text.find_first_not_of(" \t\r\n");
    return begin == std::string_view::npos ? std::string_view{} : text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

}

bool read_boot_program(std::string &program, std::string &why) {
    program.clear();
    why.clear();
    if (!is_open()) {
        why = "no disc image is open";
        return false;
    }
    // These are host allocation limits for untrusted file metadata, not PS2 hardware limits.
    std::vector<std::uint8_t> cnf;
    if (!read_boot_file("SYSTEM.CNF", 64u << 10, cnf, why)) return false;
    std::string_view text(reinterpret_cast<const char *>(cnf.data()), cnf.size());
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    text = text.substr(0, text.find('\0'));  // tolerate a padded configuration file
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const auto equal = line.find('=');
        if (equal == std::string_view::npos || upper(std::string(trim_boot_value(line.substr(0, equal)))) != "BOOT2") continue;
        const auto value = trim_boot_value(line.substr(equal + 1));
        const auto colon = value.find(':');
        if (value.empty() || (colon != std::string_view::npos && upper(std::string(value.substr(0, colon))) != "CDROM0")) {
            why = "SYSTEM.CNF: BOOT2 must name a file on cdrom0";
            return false;
        }
        const std::string path(value);
        const auto member = find(path);
        if (!member || member->directory) {
            why = path + ": BOOT2 file is absent";
            return false;
        }
        program = path;
        if (colon == std::string_view::npos)
            program = std::string("cdrom0:") + ((path.front() == '\\' || path.front() == '/') ? "" : "\\") + path;
        return true;
    }
    why = "SYSTEM.CNF does not name a BOOT2 program";
    return false;
}

bool read_boot_elf(std::string &program, std::vector<std::uint8_t> &elf, std::string &why) {
    elf.clear();
    try {
        if (!read_boot_program(program, why)) return false;
        if (!read_boot_file(program, 128u << 20, elf, why) || elf.size() < 52 ||
            std::memcmp(elf.data(), "\x7F" "ELF\x01\x01", 6)) {
            if (why.empty()) why = program + ": not a little endian ELF32 file";
            program.clear();
            elf.clear();
            return false;
        }
        return true;
    } catch (const std::exception &error) {
        why = error.what();
        program.clear();
        elf.clear();
        return false;
    }
}

std::uint32_t layer1_start() { return g_layer1; }
std::uint64_t sector_count() { return g_size / kSector; }

}
