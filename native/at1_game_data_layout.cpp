#include "at1_game_data_layout.hpp"
#include "at1_model_sha256.hpp"
#include "at1_installed_stream.hpp"
#include "at1_installed_rpk.hpp"
#include "at1_archive_residency.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <atomic>
#include <future>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ps2::at1::data {

#if defined(_WIN32) || defined(__linux__)
namespace {
namespace fs = std::filesystem;

constexpr std::uint64_t sector_bytes = 2048, max_logical_bytes = 16ull << 30;
constexpr std::size_t max_index_bytes = 1u << 20, max_extents = 4096;
constexpr std::size_t max_segment_bytes = 255, max_segments = 18; // producer path limits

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

Handle checked_handle(const fs::path &path, bool directory, bool *either_kind = nullptr) {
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
    return handle;
}

class SafeRoot {
public:
    class Admission {
        friend class SafeRoot;
        static constexpr std::size_t capacity = 32;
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
    }

    bool is_unc() const { return path_.native().starts_with(L"\\\\?\\UNC\\"); }

    Handle file(const fs::path &name, bool *either_kind = nullptr, Admission *admission = nullptr) const {
        std::vector<Handle> directories;
        auto path = path_;
        for (const auto &part : name.parent_path()) {
            path /= part;
            if (admission) {
                const Handle *pinned = nullptr;
                {
                    const std::lock_guard lock(admission->mutex);
                    const auto found = admission->directories.find(path);
                    if (found != admission->directories.end()) pinned = &found->second;
                    else if (admission->directories.size() < Admission::capacity) {
                        admission->directories.emplace(path, checked_handle(path, true));
                        continue;
                    }
                }
                if (pinned) {
                    // Never erased during admission. The handle pins the name,
                    // but its attributes must still be rechecked for each walk.
                    checked_file_info(*pinned, true);
                    continue;
                }
            }
            directories.push_back(checked_handle(path, true));
        }
        return checked_handle(path / name.filename(), false, either_kind);
    }
private:
    fs::path path_;
    std::vector<Handle> held_;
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
        auto directory = root_.get();
        Handle child(invalid_handle);
        for (const auto &part : name.parent_path()) {
            child = directory_at(directory, part);
            directory = child.get();
        }
        // O_NONBLOCK prevents a crafted FIFO from blocking before fstat.
        Handle handle(openat(directory, name.filename().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
        if (!handle) fail("missing, unsafe or unreadable regular file");
        if (either_kind) {
            struct stat info{};
            if (fstat(handle.get(), &info) || !(S_ISREG(info.st_mode) || S_ISDIR(info.st_mode))) fail("invalid stream backing");
            *either_kind = S_ISDIR(info.st_mode);
        }
        return handle;
    }
private:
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

installed_rpk::FileInfo rpk_file_info(const Handle &file) {
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) fail("invalid RPK member");
    auto pair = [](DWORD hi, DWORD lo) { return (std::uint64_t(hi) << 32) | lo; };
    return {pair(info.nFileSizeHigh, info.nFileSizeLow), info.dwVolumeSerialNumber,
            pair(info.nFileIndexHigh, info.nFileIndexLow),
            pair(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime), 0};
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

} // namespace
#endif

struct Layout::State {
    std::uint64_t logical = 0;
    bool retail_index = false;
#if defined(_WIN32) || defined(__linux__)
    struct Extent {
        std::uint64_t end;
        std::string name;
        Handle file;
        std::unique_ptr<installed_stream::Bank<Handle>> bank;
        std::unique_ptr<installed_rpk::Bank<Handle>> rpk;
        void read(std::uint64_t at, char *out, std::size_t size) const {
            if (rpk) rpk->read(at, out, size);
            else if (bank) bank->read(at, out, size);
            else read_file(file, at, out, size);
        }
    };
    std::vector<Extent> extents;
    installed_rpk::Bank<Handle> *named_bank = nullptr; // owned by an extent
    std::optional<installed_rpk::RawIndex> raw_rpk_index;
    std::size_t raw_rpk_extent{};
    std::optional<installed_rpk::FileInfo> raw_rpk_info;
    mutable archive_residency::Cache archive{installed_rpk::member_count};
    std::optional<std::size_t> stream_extent;
    std::optional<installed_stream::MemberIndex> raw_stream_index;

    Layout::ArchiveLease archive_resource(Layout::ArchiveMember member) const {
        if (named_bank) {
            return archive.acquire(member.ordinal, member.bytes,
                [&] { named_bank->validate_member(member.ordinal, member.bytes); },
                [&](auto *out) { named_bank->read_member(member.ordinal, reinterpret_cast<char *>(out), member.bytes); });
        }
        if (raw_rpk_index && raw_rpk_info) {
            const auto &file = extents[raw_rpk_extent].file;
            return archive.acquire(member.ordinal, member.bytes,
                [&] {
                    raw_rpk_index->validate_member(member.ordinal, member.bytes);
                    if (rpk_file_info(file) != *raw_rpk_info)
                        fail("RPK backing changed since admission");
                },
                [&](auto *out) {
                    raw_rpk_index->read_member(member.ordinal, reinterpret_cast<char *>(out), member.bytes,
                        [&](std::uint64_t at, char *dest, std::size_t size) { read_file(file, at, dest, size); });
                });
        }
        throw std::runtime_error("named RPK member requires the pinned mounted layout");
    }
#endif
};

Layout::Layout() = default;
Layout::~Layout() = default;

bool Layout::open(const std::filesystem::path &path, std::string &why) {
    const std::unique_lock lock(mutex_);
    state_.reset();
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
        auto candidate = std::make_unique<State>();
        candidate->logical = decimal(logical);
        // The directory catalog is specific to one admitted SLPS-25604 import.
        // Hash the index bytes already in memory, never a claimed digest field.
        constexpr ::at1::model_resource::detail::Hash retail_index_sha{
            0x39,0x2e,0xca,0x23,0xb0,0x35,0xd0,0xd5,0x9a,0x23,0x0e,0x77,0xfe,0x0a,0x9c,0xbf,
            0xba,0x68,0x53,0x13,0x29,0x3e,0x8b,0xa7,0xca,0x0e,0xdc,0x80,0xf5,0x22,0xbc,0xba};
        candidate->retail_index = storage.size() == 12989 && ::at1::model_resource::detail::sha256(
            {reinterpret_cast<const std::uint8_t *>(storage.data()), storage.size()}) == retail_index_sha;
        check_sha(digest);
        if (!candidate->logical || candidate->logical > max_logical_bytes || candidate->logical % sector_bytes)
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
            if (decimal(offset) != end || !size || size > candidate->logical - end)
                fail("unordered, noncontiguous or out-of-bounds extent");
            check_sha(sha);
            end += size;
            rows.push_back({end, name, sha, path_key(name)});
        }
        if (end != candidate->logical) fail("extents do not cover logical disc");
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

        candidate->extents.reserve(rows.size());
        // One mount attempt only. Never capture this in the installed RPK's
        // persistent opener.
        SafeRoot::Admission admission;
        const auto start_at = [&](std::size_t i) { return i ? rows[i - 1].end : 0; };
        const auto is_rpk = [&](std::size_t i) {
            const auto &row = rows[i];
            const auto start = start_at(i);
            return candidate->retail_index && installed_rpk::matches_component(row.name, start, row.end - start, row.sha);
        };
        const auto is_stream = [&](std::size_t i) {
            const auto &row = rows[i];
            const auto start = start_at(i);
            return installed_stream::matches_component(row.name, start, row.end - start, row.sha);
        };
        const auto open_row = [&](std::size_t i) -> State::Extent {
            const auto &row = rows[i];
            try {
                if (is_rpk(i)) {
                    // Only the retail index can bind the alternate physical root. Detection
                    // is not authorization: every file open below revalidates its ancestors.
                    const auto split_path = path.parent_path() / fs::path(installed_rpk::physical_path);
                    if (fs::symlink_status(split_path).type() != fs::file_type::not_found) {
                        if (fs::symlink_status(path.parent_path() / fs::path(row.name)).type() != fs::file_type::not_found)
                            fail("ambiguous RPK: both original file and split tree are present");
                        auto pinned = std::make_shared<SafeRoot>(split_path);
                        auto open = [pinned](std::string_view n) { return pinned->file(fs::path(n)); };
                        return {row.end, std::string(row.name), Handle(invalid_handle), {},
                                std::make_unique<installed_rpk::Bank<Handle>>(open, rpk_file_info, read_file)};
                    }
                }
                bool directory = false;
                auto part = root.file(fs::path(row.name), is_stream(i) ? &directory : nullptr, &admission);
                std::unique_ptr<installed_stream::Bank<Handle>> bank;
                if (directory) {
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
                    bank = std::make_unique<installed_stream::Bank<Handle>>(child, file_size, read_file);
                } else if (file_size(part) != row.end - start_at(i)) fail("component file size mismatch");
                return {row.end, std::string(row.name), std::move(part), std::move(bank), {}};
            } catch (const std::exception &error) {
                fail(std::string(row.name) + ": " + error.what());
            }
        };
        const auto append = [&](State::Extent extent) {
            if (extent.rpk) candidate->named_bank = extent.rpk.get();
            const auto ordinal = candidate->extents.size();
            if (is_stream(ordinal)) {
                if (!extent.bank) {
                    std::array<std::uint8_t, installed_stream::header_bytes> header{};
                    read_file(extent.file, 0, reinterpret_cast<char *>(header.data()), header.size());
                    candidate->raw_stream_index = installed_stream::index_raw_members(header);
                }
                if (extent.bank || candidate->raw_stream_index) candidate->stream_extent = ordinal;
            }
            candidate->extents.push_back(std::move(extent));
        };

        for (std::size_t i = 0; i < rows.size();) {
#ifdef _WIN32
            // Only the byte-authenticated index benefits from speculative opens.
            // Special stream/RPK rows are barriers, even with unsplit backing.
            if (candidate->retail_index && root.is_unc() && !is_rpk(i) && !is_stream(i)) {
                auto last = i + 1;
                while (last < rows.size() && !is_rpk(last) && !is_stream(last)) ++last;
                const auto count = last - i;
                struct Result { std::optional<State::Extent> extent; std::exception_ptr error; };
                std::vector<Result> results(count);
                std::atomic<std::size_t> next{0};
                const auto validate = [&] {
                    for (;;) {
                        const auto n = next.fetch_add(1, std::memory_order_relaxed);
                        if (n >= count) return;
                        try {
                            results[n].extent.emplace(open_row(i + n));
                        } catch (...) {
                            results[n].error = std::current_exception();
                            // Every earlier row already owns a worker or has finished.
                            next.store(count, std::memory_order_relaxed);
                            return;
                        }
                    }
                };
                constexpr std::size_t max_workers = 8; // includes the caller
                std::array<std::future<void>, max_workers - 1> workers;
                for (std::size_t w = 0; w + 1 < std::min(count, max_workers); ++w) {
                    try {
                        workers[w] = std::async(std::launch::async, validate);
                    } catch (const std::system_error &) {
                        break; // the caller and any started workers can drain the queue
                    }
                }
                validate();
                for (auto &worker : workers) if (worker.valid()) worker.get();
                for (auto &result : results) {
                    if (result.error) std::rethrow_exception(result.error);
                    append(std::move(*result.extent));
                }
                i = last;
                continue;
            }
#endif
            append(open_row(i++));
        }
        if (candidate->retail_index && !candidate->named_bank) {
            const auto &extents = candidate->extents;
            const auto elf = std::find_if(extents.begin(), extents.end(), [](const auto &extent) {
                return extent.name == "boot.elf";
            });
            const auto raw = std::find_if(extents.begin(), extents.end(), [](const auto &extent) {
                return extent.name == installed_rpk::component_path;
            });
            if (elf == extents.end() || raw == extents.end()) fail("retail named RPK inputs missing");
            candidate->raw_rpk_extent = static_cast<std::size_t>(raw - extents.begin());
            if (!is_rpk(candidate->raw_rpk_extent)) fail("wrong retail named RPK extent");
            candidate->raw_rpk_index.emplace(installed_rpk::RawIndex::from_retail_elf(
                [&](std::uint64_t offset, char *out, std::size_t length) {
                    read_file(elf->file, offset, out, length);
                }));
            candidate->raw_rpk_info = rpk_file_info(raw->file);
        }
        state_ = std::move(candidate);
        return true;
    } catch (const std::exception &error) {
        why = error.what();
        return false;
    }
#else
    (void)path;
    why = "AT1LAY01 requires Windows or Linux";
    return false;
#endif
}

std::uint64_t Layout::logical_bytes() const {
    const std::shared_lock lock(mutex_);
    return state_ ? state_->logical : 0;
}

bool Layout::matches_retail_index() const {
    const std::shared_lock lock(mutex_);
    return state_ && state_->retail_index;
}

std::vector<Layout::Component> Layout::components() const {
    const std::shared_lock lock(mutex_);
    std::vector<Component> result;
#if defined(_WIN32) || defined(__linux__)
    if (state_) {
        result.reserve(state_->extents.size());
        std::uint64_t start = 0;
        for (const auto &extent : state_->extents) {
            result.push_back({extent.name, start, extent.end - start});
            start = extent.end;
        }
    }
#endif
    return result;
}

std::uint32_t Layout::named_resource(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *output) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    std::optional<installed_rpk::MemberInfo> member;
    if (state_ && state_->named_bank) member = state_->named_bank->find(name);
    else if (state_ && state_->raw_rpk_index) member = state_->raw_rpk_index->find(name);
    if (member) {
        if (member->bytes > limit) fail("named resource exceeds consumer limit");
        if (output) {
            const auto bytes = state_->archive_resource({member->ordinal, member->bytes});
            output->assign(bytes->begin(), bytes->end());
        }
        return member->bytes;
    }
#endif
    return 0;
}

std::optional<Layout::ArchiveMember> Layout::archive_member(std::string_view name) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    std::optional<installed_rpk::MemberInfo> member;
    if (state_ && state_->named_bank) member = state_->named_bank->find(name);
    else if (state_ && state_->raw_rpk_index) member = state_->raw_rpk_index->find(name);
    if (member) return ArchiveMember{member->ordinal, member->bytes};
#else
    (void)name;
#endif
    return {};
}

Layout::ArchiveLease Layout::archive_resource(ArchiveMember member) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (state_) return state_->archive_resource(member);
#else
    (void)member;
#endif
    throw std::runtime_error("named RPK member requires the pinned mounted layout");
}

void Layout::read_archive_member(ArchiveMember member, void *out) const {
    if (!out) throw std::runtime_error("null named RPK destination");
    const auto bytes = archive_resource(member);
    std::memcpy(out, bytes->data(), bytes->size());
}

std::uint32_t Layout::stream_member_size(std::uint32_t ordinal) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (!state_ || !state_->stream_extent || ordinal >= installed_stream::member_count) return 0;
    const auto &extent = state_->extents[*state_->stream_extent];
    return extent.bank ? extent.bank->member_size(ordinal) : (*state_->raw_stream_index)[ordinal].bytes;
#else
    (void)ordinal;
    return 0;
#endif
}

void Layout::read_stream_member(std::uint32_t ordinal, std::uint64_t offset, void *out, std::size_t size) const {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (!state_ || !state_->stream_extent || ordinal >= installed_stream::member_count)
        fail("missing stream member or closed reader");
    const auto &extent = state_->extents[*state_->stream_extent];
    if (extent.bank) {
        extent.bank->read_member(ordinal, offset, out, size);
        return;
    }
    const auto &member = (*state_->raw_stream_index)[ordinal];
    if (offset > member.bytes || size > member.bytes - offset || (size && !out))
        fail("read outside STREAM.AFS member");
    if (size) read_file(extent.file, member.offset + offset, static_cast<char *>(out), size);
#else
    (void)ordinal;
    (void)offset;
    (void)out;
    (void)size;
    throw std::runtime_error("AT1LAY01 requires Windows or Linux");
#endif
}

void Layout::read_component(std::size_t ordinal, std::uint64_t offset, void *out, std::size_t size) {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (!state_ || ordinal >= state_->extents.size()) fail("invalid component ordinal or closed reader");
    const auto &extent = state_->extents[ordinal];
    const auto length = extent.end - (ordinal ? state_->extents[ordinal - 1].end : 0);
    if (offset > length || size > length - offset || (size && !out)) fail("read outside named component");
    if (size) extent.read(offset, static_cast<char *>(out), size);
#else
    (void)ordinal;
    (void)offset;
    (void)out;
    (void)size;
    throw std::runtime_error("AT1LAY01 requires Windows or Linux");
#endif
}

std::size_t Layout::read(std::uint64_t offset, void *out, std::size_t size) {
    const std::shared_lock lock(mutex_);
#if defined(_WIN32) || defined(__linux__)
    if (!state_ || offset > state_->logical || size > state_->logical - offset || (size && !out))
        fail("read outside logical disc or closed reader");
    if (!size) return 0;
    const auto &extents = state_->extents;
    auto extent = std::upper_bound(extents.begin(), extents.end(), offset,
                                   [](std::uint64_t at, const State::Extent &part) { return at < part.end; });
    auto start = extent == extents.begin() ? 0 : (extent - 1)->end;
    auto *dst = static_cast<char *>(out);
    std::size_t left = size;
    while (left) {
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(left, extent->end - offset));
        extent->read(offset - start, dst, n);
        left -= n;
        dst += n;
        offset += n;
        start = extent->end;
        ++extent;
    }
    return size;
#else
    (void)offset;
    (void)out;
    (void)size;
    throw std::runtime_error("AT1LAY01 requires Windows or Linux");
#endif
}

} // namespace ps2::at1::data
