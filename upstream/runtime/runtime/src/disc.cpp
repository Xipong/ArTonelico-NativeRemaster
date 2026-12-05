#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "load_stats.hpp"
#include "at1_io_tail.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_installed_stream.hpp"
#include "at1_sha256.hpp"
#include <filesystem>
#include <fstream>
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
std::map<std::string, Entry> g_index;
std::map<std::string, Entry, std::less<>> g_files;
// In logical order, but each entry selects one validated, held named file.
std::set<std::size_t> g_movie_components;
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
    for (const auto &[host, guest] : {std::pair{"system/MODULES/", "MODULES/"}, {"movies/", "MOVIE/"},
                                       {"audio/voice/", "VPACK/"}, {"audio/", "SOUND/"}}) {
        const std::string_view prefix = host;
        if (path.starts_with(prefix) && path.size() > prefix.size())
            return guest + std::string(path.substr(prefix.size()));
    }
    throw std::runtime_error("unmapped installed component: " + std::string(path));
}

// An EXE-only update can encounter an installation made before tracks.at1.
// Convert that authenticated installation record once, before mounting assets.
void upgrade_music_catalog(const std::filesystem::path &directory) {
    namespace fs = std::filesystem;
    namespace music = at1::installed_stream;
    const auto bank = directory / music::component_path;
    const auto target = bank / music::track_catalog;
    if (!fs::is_directory(bank) || fs::exists(target)) return;
    const auto source = bank / "stream.layout.bin";
    if (!os::path_without_links(source) || !fs::is_regular_file(source)) return;
    std::array<std::uint8_t, 26414> old{};
    std::ifstream input(source, std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(old.data()), old.size()) ||
        input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("cannot read the installed music index");
    constexpr ::at1::identity::Hash digest{
        0x57,0x3d,0x11,0x88,0x8a,0x1e,0x63,0x18,0x57,0x37,0x8a,0x32,0x19,0x02,0x52,0xd8,
        0xd1,0xa4,0x80,0x21,0x98,0x6e,0xdc,0x08,0xf1,0x73,0xc9,0xb3,0x93,0x8b,0xd0,0xb0};
    if (::at1::identity::sha256(old) != digest)
        throw std::runtime_error("the installed music index differs from the retail import");
    // The pinned record contains the 121 original file sizes and cue names.
    const auto *p = old.data() + 8 + 8 * music::member_count;
    const auto names = std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                       std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
    const auto table = old.size() - (music::component_bytes - names);
    std::array<std::uint8_t, music::member_count * 36> records{};
    for (std::size_t i = 0; i < music::member_count; ++i) {
        const auto *name = old.data() + table + 48 * i;
        const auto *end = static_cast<const std::uint8_t *>(std::memchr(name, 0, 32));
        auto *row = records.data() + 36 * i;
        std::memcpy(row, old.data() + 12 + 8 * i, 4);
        std::memcpy(row + 4, name, end - name);
    }
    std::string why;
    if (!os::path_without_links(target) ||
        (!os::create_file_once(target, records.data(), records.size(), why) && !fs::is_regular_file(target)))
        throw std::runtime_error("cannot publish tracks.at1 in the installed music directory: " + why);
}

void index_components(const at1::data::Layout &layout) {
    const bool retail = layout.matches_retail_index();
    std::set<std::string, std::less<>> directories;
    std::size_t ordinal = 0;
    for (const auto &part : layout.components()) {
        ++ordinal;
        auto name = upper(guest_name(part.path));
        if (part.offset % kSector || part.size > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("invalid installed file geometry: " + part.path);
        const Entry file{static_cast<std::uint32_t>(part.offset / kSector), static_cast<std::uint32_t>(part.size),
                         false, ordinal, g_mount};
        if (!g_files.emplace(name, file).second)
            throw std::runtime_error("duplicate installed guest file: " + name);
        if (retail && name.starts_with("MOVIE/") && name.ends_with(".SFD"))
            g_movie_components.insert(ordinal);
        for (auto slash = name.rfind('/'); slash != std::string::npos; slash = name.rfind('/')) {
            name.resize(slash);
            directories.insert(name);
        }
    }
    if (!g_files.contains("SYSTEM.CNF") || !g_files.contains("SLPS_256.04"))
        throw std::runtime_error("missing installed SYSTEM.CNF or boot.elf");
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
    g_movie_components.clear();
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
        g_native_layout = std::move(source);
        at1_encounter_hud::bind_installed(at1_encounter_hud::Atlas::load(*g_native_layout));
        std::fprintf(stderr, "[disc] %s: %zu installed files\n", path.c_str(), g_files.size());
        return true;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[disc] native mount failed: %s\n", error.what());
        close();
        return false;
    }
}

bool open_installation(const std::string &path) {
    try {
        const auto directory = os::path(path);
        upgrade_music_catalog(directory);
        return open(os::utf8(directory / "disc.at1layout"));
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[game-data] %s\n", error.what());
        close();
        return false;
    }
}

bool is_open() { return static_cast<bool>(g_native_layout); }

void require_installed_game() {
    if (!g_native_layout || !g_native_layout->matches_retail_index())
        throw std::runtime_error("[disc] the installed game data is unavailable");
}
std::uint64_t mount_revision() { return g_mount; }

NativeRead prepare_sector_read(std::uint32_t sector, std::uint32_t count) {
    if (!g_native_layout) return {};
    return {g_mount, g_native_layout->prepare_file_sectors(sector, count)};
}
bool native_read_current(std::uint64_t mount) {
    return g_native_layout && mount == g_mount;
}

namespace {

NativeFile hold_file(std::optional<Entry> file) {
    if (!g_native_layout || !file || file->directory || !file->component || file->mount != g_mount)
        return {};
    return {g_mount, file->size, [layout = g_native_layout, component = file->component - 1, movie = g_movie_components.contains(file->component)]
            (std::uint64_t offset, void *out, std::size_t bytes) {
        const hitch_history::Scope read(movie ? "movie-staged" : "file-staged", "native-io", 0, component, bytes, std::chrono::milliseconds(1));
        layout->read_component(component, offset, out, bytes);
    }};
}

std::optional<Entry> installed_movie(const std::string &name) {
    const auto file = find(name);
    return file && g_movie_components.contains(file->component) ? file : std::nullopt;
}

}

std::optional<std::array<std::uint8_t,32>> component_declared_sha256(const Entry &file) {
    if (!g_native_layout || file.directory || !file.component || file.mount != g_mount)
        return std::nullopt;
    return g_native_layout->component_declared_sha256(file.component - 1);
}

NativeFile open_native_file(const std::string &name) {
    return hold_file(find(name));
}

NativeFile open_native_movie(const std::string &name) {
    return hold_file(installed_movie(name));
}

std::optional<std::uint32_t> native_movie_sector(const std::string &name) {
    const auto file = installed_movie(name);
    if (file) return file->sector;
    return {};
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

ArchiveRead prepare_archive_read(ArchiveMember member) {
    if (!g_native_layout || !member.bytes) return {};
    return {g_mount, [layout = g_native_layout, member] {
        const hitch_history::Scope read("archive-resource", "native-io", 0, member.ordinal, member.bytes,
                                      std::chrono::milliseconds(1));
        return layout->archive_resource({member.ordinal, member.bytes});
    }};
}

AssetBytes named_resource(std::string_view name, std::size_t limit) {
    if (!g_native_layout) return {};
    at1_io_tail::ReadScope trace("rpk-named", 0, 0, name);
    const auto bytes = g_native_layout->named_resource(name, limit);
    trace.bytes_read(bytes ? bytes->size() : 0);
    return bytes;
}

void read_sectors(std::uint32_t sector, std::uint32_t count, const ByteSink &sink) {
    if (!g_native_layout) throw std::runtime_error("[disc] no installation for sector transfer");
    if (!count) return;
    auto source = g_native_layout->prepare_file_sectors(sector, count);
    if (!source || !sink) throw std::runtime_error("[disc] sector transfer outside installed file or missing sink");
    const auto offset = std::uint64_t{sector} * kSector;
    const auto size = std::size_t{count} * kSector;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    StagedRead bytes(size);
    {
        const at1_io_tail::ReadScope trace("disc-layout", offset, size);
        source(bytes.get());
    }
    sink(0, bytes.get(), size);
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

} // namespace ps2::disc
