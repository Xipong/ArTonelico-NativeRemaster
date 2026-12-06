#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <mutex>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace at1::asset_input {
// The cursor and both extent observations belong to one opened regular file.
// Use the caller's final buffer directly, including on Windows network shares.
class File {
public:
    explicit File(const std::filesystem::path &path) {
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            throw std::system_error(GetLastError(), std::system_category(), "open resource");
#else
        handle_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (handle_ < 0) throw std::system_error(errno, std::generic_category(), "open resource");
#endif
    }
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    ~File() {
#ifdef _WIN32
        CloseHandle(handle_);
#else
        ::close(handle_);
#endif
    }
    std::uint64_t extent() const {
#ifdef _WIN32
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileType(handle_) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw std::runtime_error("resource is not a regular file");
        return (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
#else
        struct stat info{};
        if (::fstat(handle_, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0)
            throw std::runtime_error("resource is not a regular file");
        return static_cast<std::uint64_t>(info.st_size);
#endif
    }
    // Subtitles and DDS have format limits below 128 MiB. One OS request can
    // cover a whole base level. A successful partial read advances only by its
    // delivered bytes, including when a later read observes premature EOF.
    void read_exact(void *out, std::size_t size, std::uint64_t &delivered) {
        const std::lock_guard lock(mutex_);
        read(out, size, delivered);
    }
    // A packed member is an extent of this same handle. Independent slices
    // cannot redirect each other's cursor, including after a partial read.
    void read_at(std::uint64_t offset, void *out, std::size_t size, std::uint64_t &delivered) {
        const std::lock_guard lock(mutex_);
        if (offset != position_) {
            if (offset > INT64_MAX) throw std::runtime_error("resource seek outside host range");
#ifdef _WIN32
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>(offset);
            if (!SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN))
                throw std::system_error(GetLastError(), std::system_category(), "seek resource");
#else
            if (::lseek(handle_, static_cast<off_t>(offset), SEEK_SET) == -1)
                throw std::system_error(errno, std::generic_category(), "seek resource");
#endif
            position_ = offset;
        }
        read(out, size, delivered);
    }
private:
    void read(void *out, std::size_t size, std::uint64_t &delivered) {
        if (size > UINT32_MAX) throw std::runtime_error("resource read too large");
        auto *bytes = static_cast<std::uint8_t *>(out);
        while (size) {
#ifdef _WIN32
            DWORD count{};
            if (!ReadFile(handle_, bytes, static_cast<DWORD>(size), &count, nullptr))
                throw std::system_error(GetLastError(), std::system_category(), "read resource");
#else
            const auto count = ::read(handle_, bytes, size);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) throw std::system_error(errno, std::generic_category(), "read resource");
#endif
            if (!count) throw std::runtime_error("short resource read");
            position_ += count;
            delivered += count;
            bytes += count;
            size -= count;
        }
    }
    std::mutex mutex_;
    std::uint64_t position_{};
#ifdef _WIN32
    HANDLE handle_;
#else
    int handle_;
#endif
};
}
