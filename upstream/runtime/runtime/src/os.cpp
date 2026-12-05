// The parts of ps2/os.hpp that need the system's own headers, kept out of the header so that every file that includes it does
// not get windows.h too.
#include "ps2/os.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../host/input_response_qpc.hpp"
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <limits>

#ifdef _WIN32
std::uint64_t at1_input_response::qpc() noexcept {
    LARGE_INTEGER tick{};
    return QueryPerformanceCounter(&tick) ? static_cast<std::uint64_t>(tick.QuadPart) : 0;
}
#endif

namespace ps2::os {

#ifdef PS2_SAVE_FILES_TEST
// Defined by ps2savetest only. The player has no fault-injection switch.
void cut_before_publish_for_test();
#endif

namespace {

#ifdef _WIN32
std::string system_message(DWORD code) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<wchar_t *>(&text), 0, nullptr);
    std::string message = text ? utf8(text) : "error " + std::to_string(code);
    if (text) LocalFree(text);
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r' || message.back() == '.')) message.pop_back();
    return message;
}
#endif

}

bool move_replacing(const std::string &from, const std::string &to, std::string *why) {
#ifdef _WIN32
    // MOVEFILE_WRITE_THROUGH: the call returns once the move is on the disk, not just in the system's cache
    if (MoveFileExW(path(from).c_str(), path(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    if (why) *why = system_message(GetLastError());
    return false;
#else
    std::error_code error;
    std::filesystem::rename(path(from), path(to), error);
    if (error) {
        if (why) *why = error.message();
        return false;
    }
    // the new name is part of the folder, so the folder is synced too (a file's own fsync does not cover its name)
    std::filesystem::path folder = path(to).parent_path();
    if (folder.empty()) folder = ".";
    const int fd = ::open(folder.c_str(), O_RDONLY);
    if (fd >= 0) {
        fsync(fd);
        ::close(fd);
    }
    return true;
#endif
}

bool replace_file(const std::string &target, const void *data, std::size_t size, std::string *why) {
    struct Bytes { const void *data; std::size_t size; } bytes{data,size};
    return replace_file_from(target,[](std::FILE *f,const void *source) noexcept {
        const auto &bytes=*static_cast<const Bytes *>(source);
        return !bytes.size || std::fwrite(bytes.data,1,bytes.size,f)==bytes.size;
    },&bytes,why);
}

bool replace_file_from(const std::string &target, FileWriter writer, const void *source, std::string *why) {
    const std::string temp = target + ".tmp";
    std::FILE *f = open(temp, "wb");
    if (!f) {
        if (why) *why = "cannot create " + temp;
        return false;
    }
    bool ok = writer(f,source);
    ok = std::fflush(f) == 0 && ok;
#ifdef _WIN32
    ok = _commit(_fileno(f)) == 0 && ok;
#else
    ok = fsync(fileno(f)) == 0 && ok;
#endif
    ok = std::fclose(f) == 0 && ok;
    std::error_code error;
    if (!ok) {
        if (why) *why = "cannot write " + temp + " (is the disk full?)";
        std::filesystem::remove(path(temp), error);
        return false;
    }
#ifdef PS2_SAVE_FILES_TEST
    cut_before_publish_for_test();
#endif
    // On Windows a virus scanner often opens a file that was just written for a moment, and the rename then fails with "the file
    // is used by another process" (seen with a 45 MB save state); it is tried again for up to a second.
    std::string failed;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (move_replacing(temp, target, &failed)) return true;
    }
    if (why) *why = "cannot replace " + target + ": " + failed;
    std::filesystem::remove(path(temp), error);
    return false;
}

bool path_without_links(const std::filesystem::path &target) {
    namespace fs = std::filesystem;
    std::error_code error;
    fs::path at = fs::absolute(target, error).lexically_normal();
    if (error) return false;
    fs::path root = at.root_path();
#ifdef _WIN32
    // The first component below a UNC server is the share (volume) root.
    if (at.root_name().native().starts_with(L"\\\\")) {
        const fs::path tail = at.relative_path();
        if (tail.empty()) return false;
        root /= *tail.begin();
    }
#endif
    for (; !at.empty() && at != root; at = at.parent_path()) {
#ifdef _WIN32
        const DWORD attrs = GetFileAttributesW(at.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) return false;
        } else {
            const DWORD code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND) return false;
        }
#else
        const auto status = fs::symlink_status(at, error);
        if (fs::is_symlink(status) || (error && error != std::errc::no_such_file_or_directory)) return false;
#endif
    }
    return true;
}

bool create_file_once(const std::filesystem::path &target, const void *data, std::size_t size, std::string &why) {
    namespace fs = std::filesystem;
    // Never reuse the ordinary save .tmp file. Only this invocation owns its staging file.
    fs::path temp = target;
    temp += ".pc-init-";
#ifdef _WIN32
    if (size > std::numeric_limits<DWORD>::max()) { why = "image too large"; return false; }
    temp += std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { why = system_message(GetLastError()); return false; }
    DWORD written = 0;
    const bool written_all = WriteFile(h, data, static_cast<DWORD>(size), &written, nullptr) && written == size && FlushFileBuffers(h);
    const bool ok = CloseHandle(h) && written_all;
#else
    temp += "XXXXXX";
    std::string temp_name = temp.native();
    const int fd = mkstemp(temp_name.data());
    if (fd < 0) { why = std::strerror(errno); return false; }
    temp = temp_name;
    const auto *next = static_cast<const std::uint8_t *>(data);
    while (size) {
        const ssize_t n = ::write(fd, next, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        next += n;
        size -= static_cast<std::size_t>(n);
    }
    const bool synced = !size && fsync(fd) == 0;
    const bool ok = ::close(fd) == 0 && synced;
#endif
    bool published = false;
    if (!ok) why = "cannot write and sync the new card image";
    else {
#ifdef PS2_SAVE_FILES_TEST
        cut_before_publish_for_test();
#endif
#ifdef _WIN32
        // Deliberately omit REPLACE_EXISTING and COPY_ALLOWED.
        if (MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
        why = system_message(GetLastError());
#else
        // link() installs the already synced image, atomically failing if any entry won the name.
        published = ::link(temp.c_str(), target.c_str()) == 0;
        if (!published) why = std::strerror(errno);
#endif
    }
    std::error_code error;
    fs::remove(temp, error);
#ifndef _WIN32
    if (published) {
        const fs::path folder = target.parent_path();
        const int dir = ::open(folder.empty() ? "." : folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir >= 0) { fsync(dir); ::close(dir); }
    }
#endif
    return published;
}

bool FileLock::take(const std::string &file, bool &busy, std::string &why, bool no_links) {
    release();
    busy = false;
#ifdef _WIN32
    const HANDLE h = CreateFileW(path(file).c_str(), GENERIC_READ | GENERIC_WRITE | (no_links ? DELETE : 0), 0, nullptr, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL | (no_links ? FILE_FLAG_OPEN_REPARSE_POINT : FILE_FLAG_DELETE_ON_CLOSE), nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        busy = code == ERROR_SHARING_VIOLATION;
        why = system_message(code);
        return false;
    }
    if (no_links) {
        FILE_ATTRIBUTE_TAG_INFO attrs{};
        if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &attrs, sizeof attrs) ||
            (attrs.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            why = "cannot use the lock as a regular, non-reparse file";
            CloseHandle(h);
            return false;
        }
        // Do not mark it delete-pending while it is held. A legacy runner must get a sharing violation, not access denied
        // (which it interprets as a filesystem that cannot lock, and may then mount the card without a lock).
        remove_on_release_ = true;
    }
    handle_ = reinterpret_cast<std::intptr_t>(h);
    return true;
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | (no_links ? O_NOFOLLOW : 0), 0644);
    if (fd < 0) {
        why = std::strerror(errno);
        return false;
    }
    if (no_links) {
        struct stat info{};
        if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1) {
            why = "cannot use the lock as a regular, unlinked file";
            ::close(fd);
            return false;
        }
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        busy = errno == EWOULDBLOCK;
        why = std::strerror(errno);
        ::close(fd);
        return false;
    }
    if (!no_links) {
        const std::string text = std::to_string(getpid()) + "\n";
        if (ftruncate(fd, 0) == 0 && ::write(fd, text.data(), text.size()) < 0) {}
    }
    handle_ = fd;
    return true;
#endif
}

void FileLock::release() {
    if (handle_ == -1) return;
#ifdef _WIN32
    const auto h = reinterpret_cast<HANDLE>(handle_);
    if (remove_on_release_) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof disposition);
        remove_on_release_ = false;
    }
    CloseHandle(h);
#else
    ::close(static_cast<int>(handle_));
#endif
    handle_ = -1;
}

}
