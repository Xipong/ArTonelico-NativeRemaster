#include "ps2/disc.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "load_stats.hpp"
#include "at1_io_tail.hpp"
#include "at1_game_data_layout.hpp"
#include <filesystem>
#include "at1_encounter_hud.hpp"
#include <memory>
#include <stdexcept>

#include <utility>
#include <cstdio>
#include <string_view>

namespace ps2::disc {

namespace {

std::shared_ptr<at1::data::Layout> g_native_layout;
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

}

void close() {
    ++g_mount;
    g_native_layout.reset();
    at1_encounter_hud::bind_installed();
}

struct PreparedInstallation::State {
    std::shared_ptr<at1::data::Layout> layout;
    at1_encounter_hud::Atlas atlas;
    std::string path;
};

PreparedInstallation PreparedInstallation::prepare_path(const std::string &path) {
    try {
        const auto host_path = os::path(path);
        if (upper(os::utf8(host_path.extension())) != ".AT1LAYOUT") {
            std::fprintf(stderr, "[disc] unsupported input %s: expected a .at1layout component index\n", path.c_str());
            return {};
        }
        auto source = std::make_shared<at1::data::Layout>();
        std::string why;
        if (!source->open(host_path, why)) {
            std::fprintf(stderr, "[disc] %s: %s\n", path.c_str(), why.c_str());
            return {};
        }
        if (!source->find("SYSTEM.CNF") || !source->find("SLPS_256.04"))
            throw std::runtime_error("missing installed SYSTEM.CNF or boot.elf");
        auto atlas = at1_encounter_hud::Atlas::load(*source);
        PreparedInstallation result;
        result.state_ = std::make_shared<State>(State{std::move(source), std::move(atlas), path});
        return result;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[disc] native mount failed: %s\n", error.what());
        return {};
    }
}

bool PreparedInstallation::commit() {
    if (!state_) return false;
    auto accepted = std::exchange(state_, {});
    g_native_layout = std::move(accepted->layout);
    at1_encounter_hud::bind_installed(std::move(accepted->atlas));
    std::fprintf(stderr, "[disc] %s: %zu installed files\n", accepted->path.c_str(), g_native_layout->component_count());
    return true;
}

bool open(const std::string &path) {
    close();
    return PreparedInstallation::prepare_path(path).commit();
}

PreparedInstallation prepare_installation(const std::string &directory) {
    try {
        return PreparedInstallation::prepare_path(os::utf8(os::path(directory) / "disc.at1layout"));
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[game-data] %s\n", error.what());
        return {};
    }
}

bool publish_installation(PreparedInstallation prepared) {
    close();
    return prepared.commit();
}

bool open_installation(const std::string &path) {
    try {
        const auto directory = os::path(path);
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
void report_archive_stats() {
    if (g_native_layout) g_native_layout->report_archive_stats();
}

NativeRead prepare_sector_read(std::uint32_t sector, std::uint32_t count) {
    if (!g_native_layout) return {};
    return {g_mount, g_native_layout->prepare_file_sectors(sector, count)};
}
bool native_read_current(std::uint64_t mount) {
    return g_native_layout && mount == g_mount;
}

namespace {

NativeFile hold_file(const at1::data::Layout &layout, std::optional<Entry> file) {
    if (!file || file->directory || !file->component) return {};
    auto source = layout.open_component(file->component - 1);
    if (!source.read || source.size != file->size) return {};
    return {file->mount, source.size,
        [read = std::move(source.read), sector = file->sector, movie = file->movie]
        (std::uint64_t offset, void *out, std::size_t bytes) {
            // ReadScope also owns hitch timing; every consumer records this
            // source read once, at its original component address.
            const at1_io_tail::ReadScope trace(movie ? "movie-staged" : "disc-component",
                                               std::uint64_t{sector} * kSector + offset, bytes);
            read(offset, out, bytes);
        }};
}

NativeFile hold_file(std::optional<Entry> file) {
    if (!g_native_layout || !file || file->mount != g_mount) return {};
    return hold_file(*g_native_layout, file);
}

std::optional<Entry> installed_movie(const std::string &name) {
    const auto file = find(name);
    return file && file->movie ? file : std::nullopt;
}

}

std::optional<std::array<std::uint8_t,32>> component_declared_sha256(const Entry &file) {
    if (!g_native_layout || file.directory || !file.component || file.mount != g_mount)
        return std::nullopt;
    return g_native_layout->component_declared_sha256(file.component - 1);
}

NativeFile PreparedInstallation::program() const {
    if (!state_) return {};
    return hold_file(*state_->layout, state_->layout->find("SLPS_256.04"));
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
    auto source = g_native_layout->open_stream_member(member);
    if (source.read) source.mount = g_mount;
    return source;
}

StreamBank prepare_stream_bank() {
    if (!g_native_layout) return {};
    return [layout = g_native_layout, mount = g_mount](std::uint32_t member) {
        auto source = layout->open_stream_member(member);
        if (source.read) source.mount = mount;
        return source;
    };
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

std::function<void()> prepare_archive_warm(ArchiveMember member) {
    if (!g_native_layout) return {};
    return g_native_layout->prepare_archive_warm({member.ordinal, member.bytes});
}

static AssetBytes read_named(const at1::data::Layout &layout, std::string_view name, std::size_t limit) {
    at1_io_tail::ReadScope trace("rpk-named", 0, 0, name);
    const auto bytes = layout.named_resource(name, limit);
    trace.bytes_read(bytes ? bytes->size() : 0);
    return bytes;
}

AssetBytes PreparedInstallation::named_resource(std::string_view name, std::size_t limit) const {
    return state_ ? read_named(*state_->layout, name, limit) : AssetBytes{};
}

AssetBytes named_resource(std::string_view name, std::size_t limit) {
    return g_native_layout ? read_named(*g_native_layout, name, limit) : AssetBytes{};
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
    const auto file = open_native_file(path);
    if (!file.read) return false;
    // Limits belong to the consumer (a small configuration, module or EE ELF),
    // not to an unchecked component length. Check before allocating.
    if (file.size > limit) {
        std::fprintf(stderr, "[disc] %s: %llu bytes is too large to load whole (damaged installed data?)\n",
                     path.c_str(), static_cast<unsigned long long>(file.size));
        return false;
    }
    if (!file.size) return true;
    std::vector<std::uint8_t> data(file.size);
    read_native_file(file, 0, data.data(), data.size());
    out = std::move(data);
    return true;
}

void read_native_file(const NativeFile &file, std::uint64_t offset, void *out, std::size_t size) {
    if (!file.read || offset > file.size || size > file.size - offset || (size && !out))
        throw std::runtime_error("[disc] read outside named file");
    if (file.mount && !native_read_current(file.mount))
        throw std::runtime_error("[disc] named file belongs to a different mount");
    if (!size) return;
    const cost::Timer time_it(cost::kDisc);
    if (cost::g_on) cost::g_disc_bytes += size;
    const auto started = hitch::on() ? hitch::Clock::now() : hitch::Clock::time_point{};
    file.read(offset, out, size);
    if (hitch::on()) {
        const double ms = hitch::ms_since(started);
        if (ms > hitch::threshold_ms() / 3)
            std::fprintf(stderr, "[hitch] named file read of %zu bytes at file offset %llu took %.1f ms\n",
                         size, static_cast<unsigned long long>(offset), ms);
    }
}

void read_native_file(const NativeFile &file, std::uint64_t offset, std::size_t size, const ByteSink &sink) {
    if (offset > file.size || size > file.size - offset || (size && !sink))
        throw std::runtime_error("[disc] span read outside named file or missing sink");
    StagedRead bytes(size);
    read_native_file(file, offset, bytes.get(), size);
    if (size) sink(0, bytes.get(), size);
}

std::optional<Entry> find(const std::string &raw) {
    auto file = g_native_layout ? g_native_layout->find(raw) : std::nullopt;
    if (file && file->component) file->mount = g_mount;
    return file;
}

} // namespace ps2::disc
