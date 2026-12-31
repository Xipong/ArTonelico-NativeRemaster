#include "at1_game_data_layout.hpp"
#include "at1_program_image.hpp"
#include "at1_retail_elf.hpp"
#include "at1_sha256.hpp"
#include "at1_installed_stream.hpp"
#include "at1_installed_rpk.hpp"
#include "at1_archive_residency.hpp"
#include "at1_ordered_admission.hpp"
#include "at1_relative_file_win32.hpp"

#include <chrono>
#include <cstdio>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#if __has_include(<linux/openat2.h>)
#include <linux/openat2.h>
#endif
#include <unistd.h>
#endif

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

#ifdef _WIN32
using NativeHandle = HANDLE;
const NativeHandle invalid_handle = INVALID_HANDLE_VALUE;
void close_handle(NativeHandle h) { CloseHandle(h); }
#else
using NativeHandle = int;
constexpr NativeHandle invalid_handle = -1;
void close_handle(NativeHandle h) { close(h); }
static_assert(sizeof(off_t) >= 8, "AT1LAY01 needs 64-bit host file offsets");
#endif

class Handle {
public:
    explicit Handle(NativeHandle value) : value_(value) {}
    Handle(Handle &&other) noexcept : value_(std::exchange(other.value_, invalid_handle)) {}
    Handle &operator=(Handle &&other) noexcept {
        std::swap(value_, other.value_);
        return *this;
    }
    ~Handle() { if (value_ != invalid_handle) close_handle(value_); }
    NativeHandle get() const { return value_; }
    explicit operator bool() const { return value_ != invalid_handle; }
private:
    NativeHandle value_;
};

#ifdef _WIN32
BY_HANDLE_FILE_INFORMATION checked_file_info(const Handle &handle, bool directory, bool either_kind = false) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle.get(), &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (!either_kind && bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory))
        fail(directory ? "missing, unsafe or unreadable directory" : "missing, unsafe or unreadable regular file");
    return info;
}

Handle checked_handle(const fs::path &path, bool directory, bool *either_kind = nullptr,
                      BY_HANDLE_FILE_INFORMATION *observed = nullptr) {
    // Open the final object itself, not the target of a junction/symlink.
    // No delete sharing: a validated directory cannot be swapped out while
    // opening a descendant by name. Keep these handles until admission ends.
    // FILE_LIST_DIRECTORY makes the directory handle participate in Win32
    // sharing checks; FILE_READ_ATTRIBUTES alone does not pin its name.
    const DWORD access = directory ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES : GENERIC_READ;
    const DWORD sharing = directory ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE;
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS |
                        (directory ? 0 : FILE_FLAG_OVERLAPPED);
    Handle handle(CreateFileW(path.c_str(), access, sharing, nullptr, OPEN_EXISTING, flags, nullptr));
    if (!handle || GetFileType(handle.get()) != FILE_TYPE_DISK)
        fail(directory ? "missing, unsafe or unreadable directory" : "missing, unsafe or unreadable regular file");
    const auto info = checked_file_info(handle, directory, either_kind != nullptr);
    if (either_kind) *either_kind = bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    if (observed) *observed = info;
    return handle;
}

class SafeRoot {
public:
    class Admission {
        friend class SafeRoot;
    public:
        enum class Source { layout, retail_catalog };
        explicit Admission(Source source = Source::layout) : source_(source) {}
    private:
        // The authenticated resource catalog bounds its own set of distinct parents.
        // A caller-supplied layout can name many more and keeps its transient cap.
        bool can_pin() const { return source_ == Source::retail_catalog || directories.size() < 32; }
        // A pinned parent needs only the directory/reparse attributes, not
        // a second file-ID/size/timestamp query. Some UNC providers do not
        // implement the narrow query; remember that and use the exact
        // existing full metadata check instead.
        void check_directory(const Handle &pinned) {
            if (attribute_query.load(std::memory_order_relaxed)) {
                FILE_ATTRIBUTE_TAG_INFO info{};
                if (GetFileInformationByHandleEx(pinned.get(),FileAttributeTagInfo,&info,sizeof info)) {
                    if (!(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
                        (info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                        fail("missing, unsafe or unreadable directory");
                    return;
                }
                const auto error=GetLastError();
                if (error==ERROR_INVALID_FUNCTION || error==ERROR_NOT_SUPPORTED ||
                    error==ERROR_INVALID_PARAMETER || error==ERROR_CALL_NOT_IMPLEMENTED)
                    attribute_query.store(false,std::memory_order_relaxed);
            }
            checked_file_info(pinned,true);
        }
        const Source source_;
        std::atomic<bool> attribute_query{true};
        std::mutex mutex;
        std::map<fs::path, Handle> directories;
    };

    explicit SafeRoot(const fs::path &root) {
        const auto name = fs::absolute(root).lexically_normal().make_preferred().native();
        std::size_t end;
        // A drive or UNC share is the trusted volume boundary, not a normal
        // directory. Walk and pin every descendant from there. The extended
        // path spelling avoids Win32 aliasing of trailing dots/spaces.
        if (name.size() >= 3 && name[1] == L':' && name[2] == L'\\') {
            end = 3;
            path_ = L"\\\\?\\" + name.substr(0, end);
        } else if (name.starts_with(L"\\\\")) {
            const auto server = name.find(L'\\', 2);
            if (server == std::wstring::npos || server == 2 || name[2] == L'.' || name[2] == L'?')
                fail("invalid UNC layout path");
            end = name.find(L'\\', server + 1);
            if (end == std::wstring::npos) end = name.size();
            if (end == server + 1) fail("missing UNC share");
            path_ = L"\\\\?\\UNC\\" + name.substr(2, end - 2) + L"\\";
        } else {
            fail("layout path has no drive or UNC share");
        }
        for (const auto &part : fs::path(name.substr(end)).relative_path()) {
            if (part.empty()) continue;
            path_ /= part;
            held_.push_back(checked_handle(path_, true));
        }
        if (!held_.empty()) relative_allowed_ = RelativeFileOpen::admit_root(held_.back().get(), name);
    }

    bool is_unc() const { return path_.native().starts_with(L"\\\\?\\UNC\\"); }
    RelativeFileOpen::Stats relative_stats() const { return relative_.stats(); }

    // The catalog compiles the UTF-16 relative spelling once. The native
    // opener performs one confined lookup from the admitted root, removing
    // repeated parent-path construction and per-parent attribute RPCs. The
    // existing absolute traversal remains mandatory for UNC, remote/mapped
    // drives and unrecognized volumes, and for unsupported local providers.
    Handle catalog_file(const fs::path &name, Admission &admission,
                        BY_HANDLE_FILE_INFORMATION &observed) const {
        if (!held_.empty()) {
            if (const auto raw = relative_.open(held_.back().get(), name.native(), relative_allowed_)) {
                Handle file(*raw);
                if (GetFileType(file.get()) != FILE_TYPE_DISK)
                    fail("missing, unsafe or unreadable regular file");
                observed = checked_file_info(file, false);
                return file;
            }
        }
        return file(name, nullptr, &admission, &observed);
    }

    Handle file(const fs::path &name, bool *either_kind = nullptr, Admission *admission = nullptr,
                BY_HANDLE_FILE_INFORMATION *observed = nullptr) const {
        std::vector<Handle> directories;
        auto path = path_;
        for (const auto &part : name.parent_path()) {
            path /= part;
            if (admission) {
                const Handle *pinned = nullptr;
                bool room;
                {
                    const std::lock_guard lock(admission->mutex);
                    const auto found = admission->directories.find(path);
                    if (found != admission->directories.end()) pinned = &found->second;
                    room = admission->can_pin();
                }
                if (pinned) {
                    // Never erased during the owner's lifetime. The handle pins
                    // the name; every traversal still checks its attributes.
                    admission->check_directory(*pinned);
                    continue;
                }
                if (room) {
                    // Opening a parent on a network share may block. Keep the
                    // map lock out of that I/O, including simultaneous misses.
                    auto opened = checked_handle(path, true);
                    {
                        const std::lock_guard lock(admission->mutex);
                        if (admission->can_pin()) {
                            admission->directories.try_emplace(path, std::move(opened));
                            continue;
                        }
                    }
                    directories.push_back(std::move(opened));
                    continue;
                }
            }
            directories.push_back(checked_handle(path, true));
        }
        return checked_handle(path / name.filename(), false, either_kind, observed);
    }
private:
    fs::path path_;
    std::vector<Handle> held_;
    bool relative_allowed_{};
    RelativeFileOpen relative_;
};

std::uint64_t file_size(const Handle &file) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size) || size.QuadPart < 0) fail("cannot determine file size");
    return static_cast<std::uint64_t>(size.QuadPart);
}

void read_file(const Handle &file, std::uint64_t offset, char *out, std::size_t size) {
    // An explicit offset removes the shared cursor. Each calling thread
    // owns its event, and the operation completes before it returns or
    // reuses that event; separate consumers never wait on the same signal.
    struct ReadEvent {
        HANDLE value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~ReadEvent() { if (value) CloseHandle(value); }
    };
    if (!size) return;
    thread_local const ReadEvent event;
    if (!event.value) fail("cannot allocate component read event");
    while (size) {
        OVERLAPPED op{};
        op.Offset = static_cast<DWORD>(offset);
        op.OffsetHigh = static_cast<DWORD>(offset >> 32);
        op.hEvent = event.value;
        const auto n = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20));
        if (!ReadFile(file.get(), out, n, nullptr, &op) && GetLastError() != ERROR_IO_PENDING)
            fail("short component read");
        DWORD got = 0;
        if (!GetOverlappedResult(file.get(), &op, &got, TRUE) || got != n)
            fail("short component read");
        out += n;
        offset += n;
        size -= n;
    }
}
#else
Handle directory_at(NativeHandle parent, const fs::path &name) {
    Handle directory(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!directory) fail("missing, unsafe or unreadable directory");
    return directory;
}

class SafeRoot {
public:
    struct Admission {}; // POSIX keeps its existing openat walk.

    explicit SafeRoot(const fs::path &root) : root_(directory_at(AT_FDCWD, "/")) {
        for (const auto &part : fs::absolute(root).relative_path()) {
            if (part.empty() || part == ".") continue;
            root_ = directory_at(root_.get(), part);
        }
    }

    Handle file(const fs::path &name, bool *either_kind = nullptr, Admission * = nullptr) const {
        auto handle = open_leaf(name);
        if (!handle) fail("missing, unsafe or unreadable regular file");
        if (either_kind) {
            struct stat info{};
            if (fstat(handle.get(), &info) || !(S_ISREG(info.st_mode) || S_ISDIR(info.st_mode))) fail("invalid stream backing");
            *either_kind = S_ISDIR(info.st_mode);
        }
        return handle;
    }
    // RPK names are terminated strings in the authenticated catalog. Feed
    // them straight to the same confined lookup on every live validation.
    Handle catalog_file(const char *name) const {
        if (auto result = open_beneath(name)) return std::move(*result);
        return file(fs::path(name));
    }
private:
    static constexpr int leaf_flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    std::optional<Handle> open_beneath(const char *name) const {
#if defined(SYS_openat2) && defined(RESOLVE_NO_SYMLINKS)
        static thread_local bool supported = true;
        if (supported) {
            constexpr open_how how{leaf_flags, 0, RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS};
            const int fd = static_cast<int>(syscall(SYS_openat2, root_.get(), name, &how, sizeof(how)));
            if (fd >= 0) return Handle(fd);
            if (errno != ENOSYS && errno != EPERM) fail("missing or unsafe installed path");
            supported = false;
        }
#endif
        return std::nullopt;
    }
    Handle open_leaf(const fs::path &name) const {
        if (name.has_parent_path()) {
            if (auto result = open_beneath(name.c_str())) return std::move(*result);
        }
        auto directory = root_.get();
        Handle child(invalid_handle);
        for (const auto &part : name.parent_path()) {
            child = directory_at(directory, part);
            directory = child.get();
        }
        return Handle(openat(directory, name.filename().c_str(), leaf_flags));
    }
    Handle root_;
};

std::uint64_t file_size(const Handle &file) {
    struct stat info{};
    if (fstat(file.get(), &info) || !S_ISREG(info.st_mode) || info.st_size < 0) fail("not a readable regular file");
    return static_cast<std::uint64_t>(info.st_size);
}

void read_file(const Handle &file, std::uint64_t offset, char *out, std::size_t size) {
    while (size) {
        const auto n = std::min<std::size_t>(size, 1u << 20);
        const auto got = pread(file.get(), out, n, static_cast<off_t>(offset));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) fail("short component read");
        out += got;
        offset += static_cast<std::uint64_t>(got);
        size -= static_cast<std::size_t>(got);
    }
}
#endif

#ifdef _WIN32
installed_rpk::FileInfo rpk_identity(const BY_HANDLE_FILE_INFORMATION &info) {
    auto pair = [](DWORD hi, DWORD lo) { return (std::uint64_t(hi) << 32) | lo; };
    return {pair(info.nFileSizeHigh, info.nFileSizeLow), info.dwVolumeSerialNumber,
            pair(info.nFileIndexHigh, info.nFileIndexLow),
            pair(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime), 0};
}
#endif

installed_rpk::FileInfo rpk_file_info(const Handle &file) {
#ifdef _WIN32
    return rpk_identity(checked_file_info(file, false));
#else
    struct stat s{};
    if (fstat(file.get(), &s) || !S_ISREG(s.st_mode) || s.st_size < 0) fail("invalid RPK member");
    auto stamp = [](timespec t) { return std::uint64_t(t.tv_sec)*1000000000u + t.tv_nsec; };
    return {std::uint64_t(s.st_size), s.st_dev, s.st_ino, stamp(s.st_mtim), stamp(s.st_ctim)};
#endif
}

std::string_view line(std::string_view &text) {
    const auto end = text.find('\n');
    if (end == std::string_view::npos) fail("missing LF terminator");
    const auto row = text.substr(0, end);
    text.remove_prefix(end + 1);
    return row;
}

template<std::size_t N>
std::array<std::string_view, N> fields(std::string_view row) {
    std::array<std::string_view, N> result{};
    for (std::size_t i = 0; i < N; ++i) {
        const auto tab = row.find('\t');
        if ((tab == std::string_view::npos) != (i == N - 1)) fail("wrong field count");
        result[i] = row.substr(0, tab);
        if (tab != std::string_view::npos) row.remove_prefix(tab + 1);
    }
    return result;
}

std::uint64_t decimal(std::string_view field) {
    if (field.empty() || field.size() > 11 || (field.size() > 1 && field.front() == '0'))
        fail("invalid byte offset or size");
    std::uint64_t number = 0;
    const auto end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end) fail("invalid byte offset or size");
    return number;
}

void check_sha(std::string_view field) {
    if (field.size() != 64 || field.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        fail("invalid SHA-256 field");
}

std::string path_key(std::string_view name) {
    std::string key(name);
    for (char &c : key) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    constexpr std::string_view first = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
    constexpr std::string_view all = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    std::size_t segments = 0;
    for (std::string_view left = key;;) {
        const auto slash = left.find('/');
        const auto part = left.substr(0, slash);
        if (++segments > max_segments || part.empty() || part.size() > max_segment_bytes ||
            first.find(part.front()) == std::string_view::npos || part.back() == '.' ||
            part.find_first_not_of(all) != std::string_view::npos)
            fail("invalid component path");
        const auto stem = part.substr(0, part.find('.'));
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
            (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
             stem.back() >= '1' && stem.back() <= '9'))
            fail("reserved component path");
        if (slash == std::string_view::npos) return key;
        left.remove_prefix(slash + 1);
    }
}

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
    struct File {
        std::uint64_t start, size;
        std::string name;
        std::array<std::uint8_t,32> declared_sha256{};
        Handle handle{invalid_handle};
        ArchiveLease program{};
        std::vector<char> last_sector{};
        bool readable() const { return handle || program; }
        void read(std::uint64_t at, char *out, std::size_t bytes) const {
            if (!readable() || at > size || bytes > size - at || (bytes && !out))
                fail("read outside named component");
            if (!bytes) return;
            if (handle) read_file(handle, at, out, bytes);
            else std::memcpy(out, program->data() + at, bytes);
        }
    };
    std::vector<File> files;
    // Sector order stays in files. Name lookup needs only an ordinal index,
    // not another set of names, geometry or file owners.
    std::vector<std::size_t> by_name;

    std::optional<std::size_t> find_component(std::string_view name) const {
        const auto it = std::lower_bound(by_name.begin(), by_name.end(), name,
            [&](std::size_t ordinal, std::string_view key) { return files[ordinal].name < key; });
        if (it != by_name.end() && files[*it].name == name) return *it;
        return std::nullopt;
    }

    void index_files() {
        by_name.reserve(files.size());
        for (auto &file : files) {
            constexpr auto max_word = std::numeric_limits<std::uint32_t>::max();
            if (file.start % sector_bytes || file.start / sector_bytes > max_word || file.size > max_word)
                fail("invalid installed file geometry: " + file.name);
            file.name = guest_name(file.name);
            by_name.push_back(by_name.size());
        }
        std::sort(by_name.begin(), by_name.end(),
            [&](std::size_t a, std::size_t b) { return files[a].name < files[b].name; });
        // Guest prefixes are disjoint and preserve the relative hierarchy.
        // The index parser already refused duplicate, case-colliding and
        // file/directory-aliasing host paths before opening any payload.
    }

    std::optional<NativeFileInfo> find(std::string_view name) const {
        if (const auto ordinal = find_component(name)) {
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
#ifdef _WIN32
    std::shared_ptr<const SafeRoot> resource_root;
#endif
    mutable archive_residency::Cache archive{installed_rpk::member_count};
    std::unique_ptr<installed_stream::Bank<Handle>> stream_bank;

    Layout::ArchiveLease archive_resource(Layout::ArchiveMember member, bool speculative = false) const {
        if (!named_bank) fail("RPK bank unavailable");
        // The admitted source retains its compiled opening capability and
        // catalog. A request owns the actual read handle through final path
        // validation, including a failed/remounted Layout in another thread.
        const auto source = named_bank->member_source(member.ordinal, member.bytes);
        std::optional<installed_file::Source<Handle>::Request> request;
        return archive.acquire(member.ordinal, member.bytes,
            [&] {
                if (request) request->verify_path();
                else request.emplace(source->request());
            },
            [&](auto *out) { request->read(0, {out, member.bytes}); }, speculative);
    }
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
        SafeRoot root(path.has_parent_path() ? path.parent_path() : fs::path("."));
        const auto index = root.file(path.filename());
        const auto bytes = file_size(index);
        if (!bytes || bytes > max_index_bytes) fail("index size outside limits");
        std::string storage(static_cast<std::size_t>(bytes), '\0');
        read_file(index, 0, storage.data(), storage.size());
        std::string_view text = storage;
        if (line(text) != "AT1LAY01") fail("unknown layout header");
        const auto [logical, digest] = fields<2>(line(text));
        auto candidate = std::make_shared<State>();
        const auto source_bytes = decimal(logical);
        // The directory catalog is specific to one admitted SLPS-25604 import.
        // Hash the index bytes already in memory, never a claimed digest field.
        constexpr ::at1::identity::Hash retail_index_sha{
            0x39,0x2e,0xca,0x23,0xb0,0x35,0xd0,0xd5,0x9a,0x23,0x0e,0x77,0xfe,0x0a,0x9c,0xbf,
            0xba,0x68,0x53,0x13,0x29,0x3e,0x8b,0xa7,0xca,0x0e,0xdc,0x80,0xf5,0x22,0xbc,0xba};
        candidate->retail_index = storage.size() == 12989 && ::at1::identity::sha256(
            {reinterpret_cast<const std::uint8_t *>(storage.data()), storage.size()}) == retail_index_sha;
        check_sha(digest);
        if (!source_bytes || source_bytes > max_logical_bytes || source_bytes % sector_bytes)
            fail("logical disc size outside limits");

        // Validate the complete index before opening component files. Store
        // views into bounded index storage, and fold only ASCII for collisions.
        struct Row { std::uint64_t end; std::string_view name, sha; std::string key; };
        std::vector<Row> rows;
        std::uint64_t end = 0;
        while (!text.empty()) {
            if (rows.size() == max_extents) fail("too many layout extents");
            const auto [offset, length, sha, name] = fields<4>(line(text));
            const auto size = decimal(length);
            if (decimal(offset) != end || !size || size > source_bytes - end)
                fail("unordered, noncontiguous or out-of-bounds extent");
            check_sha(sha);
            end += size;
            rows.push_back({end, name, sha, path_key(name)});
        }
        if (end != source_bytes) fail("extents do not cover logical disc");
        struct Node { std::string_view spelling; bool directory; };
        std::map<std::string_view, Node> nodes;
        for (const auto &row : rows) {
            auto slash = row.key.find('/');
            for (;;) {
                const bool directory = slash != std::string::npos;
                const auto name = row.name.substr(0, slash);
                const auto [it, inserted] = nodes.emplace(std::string_view(row.key).substr(0, slash), Node{name, directory});
                if (!inserted && (!directory || !it->second.directory || it->second.spelling != name))
                    fail("duplicate, case-colliding or aliasing component path");
                if (!directory) break;
                slash = row.key.find('/', slash + 1);
            }
        }

        candidate->files.reserve(rows.size());
        SafeRoot::Admission admission;
        const auto start_at = [&](std::size_t i) { return i ? rows[i - 1].end : 0; };
        const auto is_rpk = [&](std::size_t i) {
            const auto &row = rows[i];
            const auto start = start_at(i);
            return installed_rpk::matches_component(row.name, start, row.end - start, row.sha);
        };
        const auto is_stream = [&](std::size_t i) {
            const auto &row = rows[i];
            const auto start = start_at(i);
            return installed_stream::matches_component(row.name, start, row.end - start, row.sha);
        };
        const auto open_row = [&](std::size_t i) -> State::File {
            const auto &row = rows[i];
            try {
                State::File file{start_at(i), row.end - start_at(i), std::string(row.name)};
                // The index parser already validated every hex digit.
                const auto nibble = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
                for (std::size_t n=0; n<file.declared_sha256.size(); ++n)
                    file.declared_sha256[n] = static_cast<std::uint8_t>((nibble(row.sha[n*2])<<4) | nibble(row.sha[n*2+1]));
                const auto tail = (-row.end) % sector_bytes;
                if (tail && i + 1 < rows.size() && rows[i+1].name.starts_with("_disc/")) {
                    if (tail > rows[i+1].end - row.end) fail("invalid last sector");
                    const auto padding = root.file(fs::path(rows[i+1].name), nullptr, &admission);
                    file.last_sector.resize(tail);
                    read_file(padding, 0, file.last_sector.data(), tail);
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
                    file.program = std::make_shared<const std::vector<std::uint8_t>>(std::move(program));
                    return file;
                }
                if (row.name == installed_rpk::component_path) {
                    if (!is_rpk(i)) fail("invalid source identity for installed resources");
                    auto pinned = std::make_shared<SafeRoot>(path.parent_path() / fs::path(installed_rpk::physical_path));
#ifdef _WIN32
                    candidate->resource_root = pinned;
                    // The retail catalog encounters Event and fpack after its first 32
                    // parents. Keep one pin for each distinct authenticated parent.
                    auto directories = std::make_shared<SafeRoot::Admission>(
                        SafeRoot::Admission::Source::retail_catalog);
                    auto prepare = [pinned, directories](const char *name) {
                        // Admission retains every parent pin for the legacy
                        // fallback and its existing Windows lifetime contract.
                        // It is the only traversal that needs to build this path.
                        const auto path = fs::path(name).make_preferred();
                        return [pinned, directories, path](installed_rpk::FileInfo &identity) {
                            BY_HANDLE_FILE_INFORMATION observed{};
                            auto file = pinned->catalog_file(path, *directories, observed);
                            identity = rpk_identity(observed);
                            return file;
                        };
                    };
                    auto open = [pinned, directories](const char *name, installed_rpk::FileInfo &identity) {
                        BY_HANDLE_FILE_INFORMATION observed{};
                        auto file = pinned->file(fs::path(name), nullptr, directories.get(), &observed);
                        identity = rpk_identity(observed);
#else
                    auto open = [pinned](const char *name, installed_rpk::FileInfo &identity) {
                        auto file = pinned->catalog_file(name);
                        identity = rpk_file_info(file);
#endif
                        return file;
                    };
                    // The pinned root and its shared admission directory map
                    // support independent leaf opens. Do not retain 2805 handles
                    // or skip a member's identity/size check on the fast path.
                    std::size_t lanes = 1;
#ifdef _WIN32
                    lanes = root.is_unc() ? 8 : 4;
#endif
                    const auto started = std::chrono::steady_clock::now();
                    candidate->named_bank = std::make_unique<installed_rpk::Bank<Handle>>(
                        root.file(::at1::program_image::resource_index_path, nullptr, &admission),
                        open, rpk_file_info, read_file, lanes
#ifdef _WIN32
                        , prepare
#endif
                        );
                    std::fprintf(stderr, "[game-data] RPK admission members=%zu lanes=%zu ms=%.3f\n",
                        installed_rpk::member_count, lanes,
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
                    return file;
                }
                if (row.name == installed_stream::component_path && !is_stream(i))
                    fail("invalid source identity for installed music");
                bool directory = false;
                auto part = root.file(fs::path(row.name), is_stream(i) ? &directory : nullptr, &admission);
                if (is_stream(i)) {
                    if (!directory) fail("expected installed ADX directory");
                    auto child = [&](std::string_view name) {
#ifdef _WIN32
                        // The directory handle prevents rename/deletion during admission.
                        return root.file(fs::path(row.name) / fs::path(name), nullptr, &admission);
#else
                        Handle h(openat(part.get(), std::string(name).c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
                        if (!h) fail("missing or unsafe installed track");
                        return h;
#endif
                    };
                    candidate->stream_bank = std::make_unique<installed_stream::Bank<Handle>>(child, file_size, read_file);
                    return file;
                } else if (file_size(part) != row.end - start_at(i)) fail("component file size mismatch");
                file.handle = std::move(part);
                return file;
            } catch (const std::exception &error) {
                fail(std::string(row.name) + ": " + error.what());
            }
        };
        for (std::size_t i = 0; i < rows.size();) {
            if (rows[i].name.starts_with("_disc/")) { ++i; continue; }
#ifdef _WIN32
            // Only the byte-authenticated index benefits from speculative opens.
            // Special stream/RPK rows are barriers, even with unsplit backing.
            if (candidate->retail_index && root.is_unc() && !is_rpk(i) && !is_stream(i)) {
                auto last = i + 1;
                while (last < rows.size() && !rows[last].name.starts_with("_disc/") && !is_rpk(last) && !is_stream(last)) ++last;
                auto admitted = ordered_admission(last - i, 8, [&](std::size_t n) {
                    return open_row(i + n);
                });
                for (auto &extent : admitted) candidate->files.push_back(std::move(extent));
                i = last;
                continue;
            }
#endif
            auto file = open_row(i++);
            if (file.readable()) candidate->files.push_back(std::move(file));
        }
        candidate->index_files();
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
        if (const auto ordinal = state_->find_component(program_guest))
            return state_->files[*ordinal].program;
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
        return mount->archive_resource({member->ordinal, member->bytes});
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
    if (mount) return mount->archive_resource(member);
#else
    (void)member;
#endif
    throw std::runtime_error("named RPK member requires the pinned mounted layout");
}

std::function<void()> Layout::prepare_archive_warm(ArchiveMember member) const {
#if defined(_WIN32) || defined(__linux__)
    const auto mount = snapshot();
    if (mount && mount->named_bank && mount->archive.can_warm(member.ordinal, member.bytes)) {
        return [mount, member] { (void)mount->archive_resource(member, true); };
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
    const auto s=mount->archive.stats();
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
        return {0, part.size, [file = std::shared_ptr<const State::File>(mount, &part)]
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
    if (!state_ || !count) return {};
    const auto offset = std::uint64_t{sector} * sector_bytes;
    const auto size = std::uint64_t{count} * sector_bytes;
    const auto &files = state_->files;
    const auto next = std::upper_bound(files.begin(), files.end(), offset,
        [](std::uint64_t at, const State::File &file) { return at < file.start; });
    if (next == files.begin()) return {};
    const auto &file = *std::prev(next);
    const auto relative = offset - file.start;
    if (relative >= file.size) return {};
    const auto payload = std::min(size, file.size - relative);
    const auto tail = size - payload;
    if (tail > file.last_sector.size()) return {};
    // The shared mount owns the admitted source and the exact final sector.
    return [file = std::shared_ptr<const State::File>(state_, &file), relative, payload, tail](void *out) {
        if (!out) fail("missing destination for installed sector read");
        auto *dest = static_cast<char *>(out);
        file->read(relative, dest, static_cast<std::size_t>(payload));
        if (tail) std::memcpy(dest + payload, file->last_sector.data(), static_cast<std::size_t>(tail));
    };
#else
    (void)sector;
    (void)count;
    return {};
#endif
}

} // namespace ps2::at1::data
