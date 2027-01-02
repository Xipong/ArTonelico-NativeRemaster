#include "at1_game_data_layout.hpp"
#include "at1_program_image.hpp"
#include "at1_retail_elf.hpp"
#include "at1_sha256.hpp"
#include "at1_installed_stream.hpp"
#include "at1_installed_rpk.hpp"
#include "ps2/installed_components.hpp"

#include <chrono>
#include <cstdio>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::at1::data {

#if defined(_WIN32) || defined(__linux__)
namespace {
namespace fs = std::filesystem;

constexpr std::uint64_t sector_bytes = 2048, max_logical_bytes = 16ull << 30;
constexpr std::size_t max_index_bytes = 1u << 20, max_extents = 4096;
constexpr std::size_t max_segment_bytes = 255, max_segments = 18; // producer path limits
constexpr std::string_view program_row = "boot.elf"; // logical layout name only
constexpr char program_guest[] = "SLPS_256.04";

[[noreturn]] void fail(const std::string &why) { throw std::runtime_error("AT1LAY01: " + why); }

using installed_file::PinnedRoot;
using installed_file::Handle;
using installed_file::file_size;
using installed_file::read_file;
using Files = installed_file::Components<sector_bytes>;

// Inverse of tools/build_component_data.py::_component_path. Admission is the
// only host-to-guest mapping; consumers use the catalogue without rebuilding it.
std::string guest_name(std::string_view path) {
    if (path == program_row) return program_guest;
    if (path == "system/SYSTEM.CNF") return "SYSTEM.CNF";
    for (const auto &[host, guest] : {std::pair{"system/MODULES/", "MODULES/"}, {"movies/", "MOVIE/"},
                                     {"audio/voice/", "VPACK/"}, {"audio/", "SOUND/"}}) {
        const std::string_view prefix = host;
        if (path.starts_with(prefix) && path.size() > prefix.size()) {
            auto name = guest + std::string(path.substr(prefix.size()));
            for (char &c : name) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            return name;
        }
    }
    fail("unmapped installed component: " + std::string(path));
}

std::string installed_key(std::string_view raw) {
    std::string key(raw);
    for (char &c : key) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (key.starts_with("CDROM0:")) key.erase(0, 7);
    if (key.ends_with(";1")) key.resize(key.size() - 2);
    std::replace(key.begin(), key.end(), '\\', '/');
    key.erase(0, key.find_first_not_of('/'));
    // Path admission already excludes dot segments, empty pieces, device
    // names and aliases. Only an exact admitted catalogue key can resolve.
    return key;
}

} // namespace
#endif

struct Layout::State {
    bool retail_index = false;
#if defined(_WIN32) || defined(__linux__)
    Files files;

    std::optional<NativeFileInfo> find(std::string_view name) const {
        if (const auto ordinal = files.find(name)) {
            const auto &file = files[*ordinal];
            return NativeFileInfo{static_cast<std::uint32_t>(file.start / sector_bytes),
                static_cast<std::uint32_t>(file.size), false, *ordinal + 1, 0,
                retail_index && name.starts_with("MOVIE/") && name.ends_with(".SFD")};
        }
        if (retail_index) {
            // CDVD and IOMAN expose original directory geometry, not host
            // directory sizes. Only the byte-authenticated index admits it.
            static constexpr struct { std::string_view name; std::uint32_t sector, bytes; } directories[]{
                {"MODULES",262,158}, {"MOVIE",265,796}, {"MOVIE/BLST",272,154}, {"MOVIE/CS",270,1140},
                {"MOVIE/CSL",271,1314}, {"MOVIE/ED",273,282}, {"MOVIE/EFF",268,1176}, {"MOVIE/EVENT",274,1248},
                {"MOVIE/MBG",269,566}, {"MOVIE/OP",275,652}, {"SOUND",264,200}, {"SOUND/SSE",266,152},
                {"SOUND/STREAM",267,156}, {"VPACK",263,676}};
            const auto it = std::lower_bound(std::begin(directories), std::end(directories), name,
                [](const auto &directory, std::string_view key) { return directory.name < key; });
            if (it != std::end(directories) && it->name == name)
                return NativeFileInfo{it->sector, it->bytes, true};
        }
        return std::nullopt;
    }

    std::unique_ptr<installed_rpk::Bank<Handle>> named_bank;
    std::optional<installed_file::CatalogRoot> resource_root;
    std::unique_ptr<installed_stream::Bank<Handle>> stream_bank;
#endif
};

Layout::Layout() = default;
Layout::~Layout() = default;

std::shared_ptr<const Layout::State> Layout::snapshot() const {
    const std::shared_lock lock(mutex_);
    return state_;
}

bool Layout::open(const std::filesystem::path &path, std::string &why) {
    std::shared_ptr<const State> accepted;
    why.clear();
#if defined(_WIN32) || defined(__linux__)
    try {
        PinnedRoot root(path.has_parent_path() ? path.parent_path() : fs::path("."));
        const auto index = root.file(path.filename());
        const auto bytes = file_size(index);
        if (!bytes || bytes > max_index_bytes) fail("index size outside limits");
        std::string storage(static_cast<std::size_t>(bytes), '\0');
        read_file(index, 0, storage.data(), storage.size());
        const auto rows = installed_file::parse_layout(storage, "AT1LAY01", sector_bytes,
            {max_logical_bytes, max_extents, max_segment_bytes, max_segments});
        auto candidate = std::make_shared<State>();
        // The directory catalog is specific to one admitted SLPS-25604 import.
        // Hash the index bytes already in memory, never a claimed digest field.
        constexpr ::at1::identity::Hash retail_index_sha{
            0x39,0x2e,0xca,0x23,0xb0,0x35,0xd0,0xd5,0x9a,0x23,0x0e,0x77,0xfe,0x0a,0x9c,0xbf,
            0xba,0x68,0x53,0x13,0x29,0x3e,0x8b,0xa7,0xca,0x0e,0xdc,0x80,0xf5,0x22,0xbc,0xba};
        candidate->retail_index = storage.size() == 12989 && ::at1::identity::sha256(
            {reinterpret_cast<const std::uint8_t *>(storage.data()), storage.size()}) == retail_index_sha;

        PinnedRoot::Admission admission{32};
        const auto is_rpk = [](const installed_file::Extent &row) {
            return installed_rpk::matches_component(row.name, row.start, row.size, row.sha);
        };
        const auto is_stream = [](const installed_file::Extent &row) {
            return installed_stream::matches_component(row.name, row.start, row.size, row.sha);
        };
        const auto open_row = [&](const installed_file::Extent &row, installed_file::Component &file,
                                  std::string_view padding_name) {
            if (!padding_name.empty()) {
                const auto padding = root.file(fs::path(padding_name), nullptr, &admission);
                read_file(padding, 0, file.last_sector.data(), file.last_sector.size());
            }
            if (row.name == program_row) {
                // Reconstruct once before publication. File and sector leases
                // retain these exact bytes, independent of later disk changes.
                auto program = ::at1::program_image::restore([&](std::string_view relative, std::size_t limit) {
                    const auto part = root.file(fs::path(relative), nullptr, &admission);
                    const auto size = file_size(part);
                    if (size > limit) fail("program component exceeds limit: " + std::string(relative));
                    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
                    read_file(part, 0, reinterpret_cast<char *>(data.data()), data.size());
                    return data;
                });
                if (program.size() != file.size) fail("program size mismatch");
                const auto actual = ::at1::identity::sha256(program);
                if (actual != file.declared_sha256 ||
                    ((candidate->retail_index || file.size == RetailElf::file_size) && actual != RetailElf::digest))
                    fail("program SHA-256 mismatch");
                file.snapshot = std::make_shared<const std::vector<std::uint8_t>>(std::move(program));
                return;
            }
            if (row.name == installed_rpk::component_path) {
                if (!is_rpk(row)) fail("invalid source identity for installed resources");
                // This authenticated roster needs all its distinct parent pins,
                // not just the first 32 used for ordinary component admission.
                auto &catalog = candidate->resource_root.emplace(
                    path.parent_path() / fs::path(installed_rpk::physical_path),
                    std::numeric_limits<std::size_t>::max());
#ifdef _WIN32
                const std::size_t lanes = root.is_unc() ? 8 : 4;
#else
                constexpr std::size_t lanes = 1;
#endif
                const auto started = std::chrono::steady_clock::now();
                candidate->named_bank = std::make_unique<installed_rpk::Bank<Handle>>(
                    root.file(::at1::program_image::resource_index_path, nullptr, &admission),
                    catalog, installed_file::inspect, read_file, lanes,
                    [catalog](const char *name) { return catalog.prepare(name); });
                std::fprintf(stderr, "[game-data] RPK admission members=%zu lanes=%zu ms=%.3f\n",
                    installed_rpk::member_count, lanes,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
                return;
            }
            if (row.name == installed_stream::component_path && !is_stream(row))
                fail("invalid source identity for installed music");
            bool directory = false;
            auto part = root.file(fs::path(row.name), is_stream(row) ? &directory : nullptr, &admission);
            if (is_stream(row)) {
                if (!directory) fail("expected installed ADX directory");
                auto child = [&](std::string_view name) {
                    return installed_file::open_child(root, row.name, part, name, admission);
                };
                candidate->stream_bank = std::make_unique<installed_stream::Bank<Handle>>(child, file_size, read_file);
                return;
            }
            file.handle = std::move(part);
        };
        // Only a byte-authenticated index may open ordinary rows concurrently.
        candidate->files = Files::admit(rows, candidate->retail_index && root.is_unc() ? 8 : 1,
            [](const auto &row) { return row.name.starts_with("_disc/"); },
            [&](const auto &row) { return is_rpk(row) || is_stream(row); }, open_row, guest_name);
        accepted = std::move(candidate);
    } catch (const std::exception &error) {
        why = error.what();
    }
#else
    (void)path;
    why = "AT1LAY01 requires Windows or Linux";
#endif
    const bool opened = bool(accepted);
    {
        const std::unique_lock lock(mutex_);
        state_.swap(accepted);
    }
    return opened;
}

bool Layout::matches_retail_index() const {
    const std::shared_lock lock(mutex_);
    return state_ && state_->retail_index;
}

std::size_t Layout::component_count() const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (state_) return state_->files.size();
#endif
    return 0;
}

std::optional<NativeFileInfo> Layout::find(std::string_view name) const {
#if defined(_WIN32) || defined(__linux__)
    const auto key = installed_key(name);
    const std::shared_lock lock(mutex_);
    if (state_) return state_->find(key);
#else
    (void)name;
#endif
    return std::nullopt;
}

std::optional<std::array<std::uint8_t,32>> Layout::component_declared_sha256(std::size_t ordinal) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (state_ && ordinal < state_->files.size()) return state_->files[ordinal].declared_sha256;
#else
    (void)ordinal;
#endif
    return std::nullopt;
}

Layout::ArchiveLease Layout::program_image() const {
#if defined(_WIN32) || defined(__linux__)
    const std::shared_lock lock(mutex_);
    if (state_) {
        if (const auto ordinal = state_->files.find(program_guest))
            return state_->files[*ordinal].snapshot;
    }
#endif
    return {};
}

Layout::ArchiveLease Layout::named_resource(std::string_view name, std::size_t limit) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    const auto member = mount && mount->named_bank ? mount->named_bank->find(name) : std::nullopt;
    if (member) {
        if (member->bytes > limit) fail("named resource exceeds consumer limit");
        return mount->named_bank->acquire(member->ordinal, member->bytes);
    }
#endif
    return {};
}

void Layout::read_resource_range(std::string_view name, std::uint64_t offset, std::span<std::uint8_t> output) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    if (mount && mount->named_bank) {
        if (const auto member = mount->named_bank->find(name)) {
            mount->named_bank->read_member(member->ordinal, offset, reinterpret_cast<char *>(output.data()), output.size());
            return;
        }
    }
#endif
    throw std::runtime_error("missing installed resource: " + std::string(name));
}

std::optional<Layout::ArchiveMember> Layout::archive_member(std::string_view name) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    const auto member = state_ && state_->named_bank ? state_->named_bank->find(name) : std::nullopt;
    if (member) return ArchiveMember{member->ordinal, member->bytes};
#else
    (void)name;
#endif
    return {};
}

Layout::ArchiveLease Layout::archive_resource(ArchiveMember member) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    if (mount && mount->named_bank) return mount->named_bank->acquire(member.ordinal, member.bytes);
#else
    (void)member;
#endif
    throw std::runtime_error("named RPK member requires the pinned mounted layout");
}

std::function<void()> Layout::prepare_archive_warm(ArchiveMember member) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    if (mount && mount->named_bank && mount->named_bank->can_warm(member.ordinal, member.bytes)) {
        return [mount, member] { (void)mount->named_bank->acquire(member.ordinal, member.bytes, true); };
    }
#else
    (void)member;
#endif
    return {};
}

void Layout::report_archive_stats() const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount=snapshot();
    if (!mount || !mount->named_bank) return;
    const auto s=mount->named_bank->stats();
    const auto u=[](std::uint64_t n) {return static_cast<unsigned long long>(n);};
    const auto ms=[](std::uint64_t n) {return double(n)/1e6;};
    std::fprintf(stderr,
        "[rpk-residency] requests=%llu hits=%llu joined=%llu loads=%llu evictions=%llu "
        "validation_failures=%llu load_failures=%llu read_bytes=%llu resident_bytes=%zu budget=%zu "
        "validate_ms=%.3f read_ms=%.3f revalidate_ms=%.3f join_ms=%.3f\n",
        u(s.requests),u(s.hits),u(s.joined),u(s.loads),u(s.evictions),u(s.validation_failures),
        u(s.load_failures),u(s.read_bytes),s.resident_bytes,s.budget,
        ms(s.validate_ns),ms(s.read_ns),ms(s.revalidate_ns),ms(s.join_ns));
#ifdef _WIN32
    if (mount->resource_root) {
        const auto opens = mount->resource_root->relative_stats();
        std::fprintf(stderr,
            "[rpk-open] relative_attempts=%llu relative_opened=%llu unsupported=%llu rejected=%llu\n",
            u(opens.attempts), u(opens.opened), u(opens.unsupported), u(opens.rejected));
    }
#endif
#endif
}

NativeFile Layout::open_stream_member(std::uint32_t ordinal) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    const auto size = mount && mount->stream_bank ? mount->stream_bank->member_size(ordinal) : 0;
    if (size) {
        return {0, size, [bank = std::shared_ptr<const installed_stream::Bank<Handle>>(mount, mount->stream_bank.get()), ordinal]
                (std::uint64_t offset, void *out, std::size_t bytes) {
            bank->read_member(ordinal, offset, out, bytes);
        }};
    }
#else
    (void)ordinal;
#endif
    return {};
}

NativeFile Layout::open_component(std::size_t ordinal) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    if (mount && ordinal < mount->files.size()) {
        const auto &part = mount->files[ordinal];
        return {0, part.size, [file = std::shared_ptr<const installed_file::Component>(mount, &part)]
                (std::uint64_t offset, void *out, std::size_t bytes) {
            file->read(offset, static_cast<char *>(out), bytes);
        }};
    }
#else
    (void)ordinal;
#endif
    return {};
}

std::function<void(void *)> Layout::prepare_file_sectors(std::uint32_t sector, std::uint32_t count) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (state_) return state_->files.prepare_sectors(state_, sector, count);
#else
    (void)sector;
    (void)count;
#endif
    return {};
}

} // namespace ps2::at1::data
