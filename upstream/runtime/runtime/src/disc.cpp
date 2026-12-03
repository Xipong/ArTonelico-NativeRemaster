#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "load_stats.hpp"
#include "at1_io_tail.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_encounter_hud.hpp"
#include <memory>
#include <stdexcept>

#include <algorithm>
#include <utility>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string_view>

namespace ps2::disc {

namespace {

std::shared_ptr<at1::data::Layout> g_native_layout;
std::uint64_t g_size = 0;
std::map<std::string, Entry> g_index;
std::map<std::string, Entry, std::less<>> g_files;
std::map<std::uint32_t, Entry> g_file_extents;
// In logical order, but each entry selects one validated, held named file.
std::vector<Entry> g_movies;
std::uint64_t g_mount = 0;

// One bounded staging buffer per reader thread, reused by sector, named
// file and movie packet reads. A sink can recurse: its outer host bytes must
// remain intact until it returns, so a nested or large read owns a temporary.
struct ReadScratch {
    static constexpr std::size_t limit = 1u << 20;
    std::unique_ptr<std::uint8_t[]> bytes;
    std::size_t capacity = 0;
    bool busy = false;
};
thread_local ReadScratch g_read_scratch;

class StagedRead {
public:
    explicit StagedRead(std::size_t size) {
        if (!size) return;
        auto &scratch = g_read_scratch;
        if (scratch.busy || size > ReadScratch::limit) {
            independent_ = std::make_unique_for_overwrite<std::uint8_t[]>(size);
            return;
        }
        if (scratch.capacity < size) {
            // Keep the allocation within the consumer's admitted byte count.
            scratch.bytes = std::make_unique_for_overwrite<std::uint8_t[]>(size);
            scratch.capacity = size;
        }
        borrowed_ = &scratch;
        borrowed_->busy = true;
    }
    ~StagedRead() { if (borrowed_) borrowed_->busy = false; }
    StagedRead(const StagedRead &) = delete;
    StagedRead &operator=(const StagedRead &) = delete;
    std::uint8_t *get() const { return borrowed_ ? borrowed_->bytes.get() : independent_.get(); }
private:
    ReadScratch *borrowed_ = nullptr;
    std::unique_ptr<std::uint8_t[]> independent_;
};

std::string upper(std::string s) {
    for (char &c : s) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return s;
}

// Inverse of tools/build_component_data.py::_component_path. Never resolve a
// guest-supplied pathname on the host. Only the admitted layout can name files.
std::string guest_name(std::string_view path) {
    if (path == "boot.elf") return "SLPS_256.04";
    if (path == "system/SYSTEM.CNF") return "SYSTEM.CNF";
    if (path == "assets/RPK.BIN") return "RPK.BIN";
    for (const auto &[host, guest] : {std::pair{"system/MODULES/", "MODULES/"}, {"movies/", "MOVIE/"},
                                       {"audio/voice/", "VPACK/"}, {"audio/", "SOUND/"}}) {
        const std::string_view prefix = host;
        if (path.starts_with(prefix) && path.size() > prefix.size())
            return guest + std::string(path.substr(prefix.size()));
    }
    throw std::runtime_error("unmapped installed component: " + std::string(path));
}

void index_components(const at1::data::Layout &layout) {
    const bool retail = layout.matches_retail_index();
    std::set<std::string, std::less<>> directories;
    std::size_t ordinal = 0, gaps = 0;
    for (const auto &part : layout.components()) {
        ++ordinal;
        if (part.path == "_disc/gap-" + std::to_string(gaps) + ".bin") {
            ++gaps;
            continue;
        }
        auto name = upper(guest_name(part.path));
        if (part.offset % kSector || part.size > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("invalid installed file geometry: " + part.path);
        const Entry file{static_cast<std::uint32_t>(part.offset / kSector), static_cast<std::uint32_t>(part.size),
                         false, ordinal, g_mount};
        if (!g_files.emplace(name, file).second)
            throw std::runtime_error("duplicate installed guest file: " + name);
        g_file_extents.emplace(file.sector, file);
        if (retail && name.starts_with("MOVIE/") && name.ends_with(".SFD"))
            g_movies.push_back(file);
        for (auto slash = name.rfind('/'); slash != std::string::npos; slash = name.rfind('/')) {
            name.resize(slash);
            directories.insert(name);
        }
    }
    if (!g_files.contains("SYSTEM.CNF") || !g_files.contains("SLPS_256.04") || !g_files.contains("RPK.BIN"))
        throw std::runtime_error("missing installed SYSTEM.CNF, boot.elf or assets/RPK.BIN");
    for (const auto &name : directories)
        if (g_files.contains(name)) throw std::runtime_error("installed guest file aliases a directory: " + name);
    if (retail) {
        // The guest stat/CDVD APIs expose original directory sizes and LBAs,
        // not OS directory sizes. Only this pinned import has these values.
        static constexpr struct { const char *name; std::uint32_t sector, bytes; } catalog[]{
            {"MODULES",262,158}, {"VPACK",263,676}, {"SOUND",264,200}, {"MOVIE",265,796},
            {"SOUND/SSE",266,152}, {"SOUND/STREAM",267,156}, {"MOVIE/EFF",268,1176},
            {"MOVIE/MBG",269,566}, {"MOVIE/CS",270,1140}, {"MOVIE/CSL",271,1314},
            {"MOVIE/BLST",272,154}, {"MOVIE/ED",273,282}, {"MOVIE/EVENT",274,1248}, {"MOVIE/OP",275,652}};
        for (const auto &d : catalog) g_index.emplace(d.name, Entry{d.sector, d.bytes, true});
    }
}

}

void close() {
    ++g_mount;
    g_native_layout.reset();
    at1_encounter_hud::bind_installed();
    g_index.clear();
    g_files.clear();
    g_file_extents.clear();
    g_movies.clear();
    g_size = 0;
}

bool open(const std::string &path) {
    close();
    try {
        const auto host_path = os::path(path);
        if (upper(os::utf8(host_path.extension())) != ".AT1LAYOUT") {
            std::fprintf(stderr, "[disc] unsupported input %s: expected a .at1layout component index\n", path.c_str());
            return false;
        }
        auto source = std::make_shared<at1::data::Layout>();
        std::string why;
        if (!source->open(host_path, why)) {
            std::fprintf(stderr, "[disc] %s: %s\n", path.c_str(), why.c_str());
            return false;
        }
        index_components(*source);
        g_size = source->logical_bytes();
        g_native_layout = std::move(source);
        at1_encounter_hud::bind_installed(at1_encounter_hud::Atlas::load(*g_native_layout));
        std::fprintf(stderr, "[disc] %s: %zu installed files, %llu compatibility sectors\n", path.c_str(),
                     g_files.size(), static_cast<unsigned long long>(g_size / kSector));
        return true;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[disc] native mount failed: %s\n", error.what());
        close();
        return false;
    }
}

bool is_open() { return static_cast<bool>(g_native_layout); }
std::uint64_t mount_revision() { return g_mount; }

void read_exact_bytes(std::uint64_t offset, void *out, std::size_t size) {
    if (!g_native_layout || offset > g_size || size > g_size - offset || (size && !out))
        throw std::runtime_error("[disc] exact byte read outside installed data or closed mount");
    if (!size) return;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    const auto got = [&] {
        const at1_io_tail::ReadScope trace("disc-exact", offset, size);
        return g_native_layout->read(offset, out, size);
    }();
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] exact disc read of %zu bytes at offset %llu took %.1f ms\n", size,
                         static_cast<unsigned long long>(offset), ms);
    }
    if (got != size) throw std::runtime_error("[disc] short exact byte read");
}

NativeRead prepare_native_read(std::uint64_t offset, std::size_t size) {
    if (!size || !g_native_layout || offset > g_size || size > g_size - offset) return {};
    return {g_mount, [layout=g_native_layout, offset, size](void *out) {
        if (layout->read(offset, out, size) != size)
            throw std::runtime_error("[disc] short staged byte read");
    }};
}
namespace {
std::uint64_t movie_start(const Entry &file) { return std::uint64_t{file.sector} * kSector; }
auto first_movie(std::uint64_t at) {
    return std::upper_bound(g_movies.begin(), g_movies.end(), at,
        [](std::uint64_t address, const Entry &file) { return address < movie_start(file) + file.size; });
}
}

NativeRead prepare_native_ee_read(std::uint32_t sector, std::uint32_t count) {
    const auto begin = std::uint64_t{sector} * kSector;
    const auto size = std::uint64_t{count} * kSector;
    const auto end = begin + size;
    if (!size || !g_native_layout || end > g_size || size > std::numeric_limits<std::size_t>::max()) return {};
    const auto movie = first_movie(begin);
    if (movie == g_movies.end() || movie_start(*movie) >= end)
        return prepare_native_read(begin, static_cast<std::size_t>(size));
    const auto start = movie_start(*movie);
    if (begin < start || end > start + movie->size) return {}; // mixed packet
    if (movie->directory || !movie->component || movie->mount != g_mount) return {};
    return {g_mount, [layout=g_native_layout, component=movie->component-1, offset=begin-start,
                      size=static_cast<std::size_t>(size)](void *out) {
        layout->read_component(component, offset, out, size);
    }};
}

bool native_read_current(std::uint64_t mount) {
    return g_native_layout && mount == g_mount;
}

NativeFile open_native_file(const std::string &name) {
    const auto file = find(name);
    if (!g_native_layout || !file || file->directory || !file->component || file->mount != g_mount)
        return {};
    return {g_mount, file->size, [layout = g_native_layout, component = file->component - 1]
            (std::uint64_t offset, void *out, std::size_t bytes) {
        layout->read_component(component, offset, out, bytes);
    }};
}

NativeFile open_native_stream_member(std::uint32_t member) {
    if (!g_native_layout) return {};
    const auto size = g_native_layout->stream_member_size(member);
    if (!size) return {};
    return {g_mount, size, [layout = g_native_layout, member](std::uint64_t offset, void *out, std::size_t bytes) {
        layout->read_stream_member(member, offset, out, bytes);
    }};
}

std::optional<ArchiveMember> archive_member(std::string_view name) {
    if (!g_native_layout) return {};
    const auto member = g_native_layout->archive_member(name);
    if (!member) return {};
    return ArchiveMember{member->ordinal, member->bytes};
}

NativeRead prepare_archive_read(ArchiveMember member) {
    if (!g_native_layout || !member.bytes) return {};
    return {g_mount, [layout = g_native_layout, member](void *out) {
        layout->read_archive_member({member.ordinal, member.bytes}, out);
    }};
}

std::uint32_t named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output) {
    if (!g_native_layout) return 0;
    if (!output) return g_native_layout->named_resource(name, limit, nullptr);
    at1_io_tail::ReadScope trace("rpk-named", 0, 0, name);
    const auto bytes = g_native_layout->named_resource(name, limit, output);
    trace.bytes_read(bytes);
    return bytes;
}

void read_native_bytes(std::uint64_t offset, std::size_t size, const ByteSink &sink) {
    if (!g_native_layout) throw std::runtime_error("[disc] no installed data for sector transfer");
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    // Stage the entire request before publishing any bytes to the guest,
    // including requests that cross component boundaries.
    if (offset > g_size || size > g_size - offset || (size && !sink))
        throw std::runtime_error("[disc] span read outside logical disc or missing sink");
    if (size) {
        StagedRead bytes(size);
        {
            const at1_io_tail::ReadScope trace("disc-layout", offset, size);
            if (g_native_layout->read(offset, bytes.get(), size) != size)
                throw std::runtime_error("[disc] short staged byte read");
        }
        sink(0, bytes.get(), size);
    }
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] native transfer of %zu bytes at offset %llu took %.1f ms\n", size,
                         static_cast<unsigned long long>(offset), ms);
    }
}

bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out) {
    out.clear();
    const auto entry = find(path);
    if (!g_native_layout || !entry || entry->directory) return false;
    // Limits belong to the consumer (a small configuration, module or EE ELF),
    // not to an unchecked component length. Check before allocating.
    if (entry->size > limit) {
        std::fprintf(stderr, "[disc] %s: %u bytes is too large to load whole (damaged installed data?)\n", path.c_str(), entry->size);
        return false;
    }
    if (!entry->size) return true;
    std::vector<std::uint8_t> data(entry->size);
    read_native_file(*entry, 0, data.data(), data.size());
    out = std::move(data);
    return true;
}

void read_native_file(const Entry &file, std::uint64_t offset, void *out, std::size_t size) {
    if (!g_native_layout || file.directory || offset > file.size || size > file.size - offset || (size && !out))
        throw std::runtime_error("[disc] read outside named file or closed mount");
    if (!file.component || file.mount != g_mount)
        throw std::runtime_error("[disc] named file belongs to a different mount");
    if (!size) return;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    {
        const at1_io_tail::ReadScope trace("disc-component", std::uint64_t{file.sector} * kSector + offset, size);
        g_native_layout->read_component(file.component - 1, offset, out, size);
    }
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] named file read of %zu bytes at file offset %llu took %.1f ms\n",
                         size, static_cast<unsigned long long>(offset), ms);
    }
}

void read_native_file(const Entry &file, std::uint64_t offset, std::size_t size, const ByteSink &sink) {
    if (offset > file.size || size > file.size - offset || (size && !sink))
        throw std::runtime_error("[disc] span read outside named file or missing sink");
    StagedRead bytes(size);
    read_native_file(file, offset, bytes.get(), size);
    if (size) sink(0, bytes.get(), size);
}

bool read_native_movie(std::uint32_t sector, std::uint32_t count, const ByteSink &sink) {
    if (!count || g_movies.empty()) return false;
    const auto begin = std::uint64_t{sector} * kSector;
    const auto size = std::uint64_t{count} * kSector;
    const auto end = begin + size;
    auto movie = first_movie(begin);
    if (movie == g_movies.end() || movie_start(*movie) >= end) return false;
    if (end > g_size || size > std::numeric_limits<std::size_t>::max() || !sink)
        throw std::runtime_error("[disc] movie packet outside mounted disc or missing sink");
    const auto bytes = static_cast<std::size_t>(size);
    const at1_io_tail::ReadScope trace("movie-packet", begin, bytes);
    const auto first = movie_start(*movie);
    if (begin >= first && end <= first + movie->size) {
        read_native_file(*movie, begin - first, bytes, sink);
        return true;
    }

    // Even a packet straddling an EOF, gap or another title publishes exactly
    // once. Only non-movie bytes use the logical layout; never zero-pad EOF.
    StagedRead staged(bytes);
    auto at = begin;
    for (; movie != g_movies.end() && movie_start(*movie) < end; ++movie) {
        const auto file_begin = movie_start(*movie);
        if (at < file_begin) {
            read_exact_bytes(at, staged.get() + (at - begin), static_cast<std::size_t>(file_begin - at));
            at = file_begin;
        }
        const auto stop = std::min(end, file_begin + movie->size);
        read_native_file(*movie, at - file_begin, staged.get() + (at - begin), static_cast<std::size_t>(stop - at));
        at = stop;
    }
    if (at < end) read_exact_bytes(at, staged.get() + (at - begin), static_cast<std::size_t>(end - at));
    sink(0, staged.get(), bytes);
    return true;
}

Entry restore_file(Entry saved) {
    const auto it = g_file_extents.find(saved.sector);
    if (it == g_file_extents.end() || it->second.size != saved.size)
        throw std::runtime_error("[disc] saved file does not identify an installed component");
    return it->second;
}

namespace {

std::string installed_key(std::string raw) {
    raw = upper(std::move(raw));
    if (raw.starts_with("CDROM0:")) raw.erase(0, 7);
    if (raw.ends_with(";1")) raw.resize(raw.size() - 2);
    std::replace(raw.begin(), raw.end(), '\\', '/');
    raw.erase(0, raw.find_first_not_of('/'));
    // Component path admission already excludes dot segments, empty pieces,
    // device names and other aliases. Only an exact roster key can resolve.
    return raw;
}
}

std::optional<Entry> find(const std::string &raw) {
    const auto key = installed_key(raw);
    if (const auto it = g_files.find(key); it != g_files.end()) return it->second;
    const auto it = g_index.find(key);
    if (it == g_index.end() || !it->second.directory) return std::nullopt;
    return it->second;
}

namespace {

bool read_boot_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out, std::string &why) {
    const auto entry = find(path);
    if (!entry || entry->directory) {
        why = path + ": file not found in installed data";
        return false;
    }
    const std::uint64_t offset = std::uint64_t{entry->sector} * kSector;
    if (!entry->size || entry->size > limit || offset > g_size || entry->size > g_size - offset) {
        why = path + ": empty, too large or outside installed data";
        return false;
    }
    out.resize(entry->size);
    read_native_file(*entry, 0, out.data(), out.size());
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
        why = "no game data is mounted";
        return false;
    }
    // These are host allocation limits for untrusted file metadata, not PS2 hardware limits.
    std::vector<std::uint8_t> cnf;
    if (!read_boot_file("SYSTEM.CNF", 64u << 10, cnf, why)) return false;
    std::string_view text(reinterpret_cast<const char *>(cnf.data()), cnf.size());
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    text = text.substr(0, text.find('\0'));  // tolerate a padded configuration file
    std::string resolved;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const auto equal = line.find('=');
        if (equal == std::string_view::npos || upper(std::string(trim_boot_value(line.substr(0, equal)))) != "BOOT2") continue;
        const auto value = trim_boot_value(line.substr(equal + 1));
        if (!resolved.empty() || installed_key(std::string(value)) != "SLPS_256.04") {
            why = "SYSTEM.CNF: invalid or ambiguous installed BOOT2 program";
            return false;
        }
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
        resolved = path;
        if (colon == std::string_view::npos)
            resolved = std::string("cdrom0:") + ((path.front() == '\\' || path.front() == '/') ? "" : "\\") + path;
    }
    if (!resolved.empty()) {
        program = std::move(resolved);
        return true;
    }
    why = "SYSTEM.CNF does not name a BOOT2 program";
    return false;
}

}
