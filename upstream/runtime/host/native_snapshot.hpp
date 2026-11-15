#pragma once

// Optional diagnostic closing snapshot, not a presentation/input substitute.
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace native_snapshot {
inline bool path_for(const std::string &utf8, std::filesystem::path &path, std::string &error) {
    if (utf8.empty() || utf8.find('\0') != std::string::npos) { error = "empty/NUL snapshot path"; return false; }
#ifdef _WIN32
    if (utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0)) {
        error = "snapshot path is not valid UTF-8"; return false;
    }
#endif
    try { path = std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
    catch (const std::exception &e) { error = e.what(); return false; }
    std::error_code ec;
    if (!path.is_absolute() || path.filename().empty()) { error = "snapshot requires an absolute file path"; return false; }
    if (!std::filesystem::is_directory(path.parent_path(), ec) || ec) { error = "snapshot parent directory does not exist/is inaccessible"; return false; }
    return true;
}
inline bool write_ppm(const std::filesystem::path &path, const std::vector<std::uint32_t> &pixels,
                      std::uint32_t width, std::uint32_t height, std::string &error) {
    const std::uint64_t count = static_cast<std::uint64_t>(width) * height;
    if (!width || !height || count != pixels.size() || static_cast<std::uint64_t>(width) * 3 > std::numeric_limits<std::size_t>::max()) {
        error = "native display returned invalid dimensions/pixel count"; return false;
    }
    const auto header = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
    std::vector<unsigned char> row(static_cast<std::size_t>(width) * 3);
#ifdef _WIN32
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) { error = "cannot exclusively create snapshot (Win32 " + std::to_string(GetLastError()) + ")"; return false; }
    const auto write = [&](const void *data, std::size_t size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        while (size) {
            DWORD n = 0;
            const DWORD part = static_cast<DWORD>((size > 0x40000000u) ? 0x40000000u : size);
            if (!WriteFile(file, bytes, part, &n, nullptr) || n != part) return false;
            bytes += n; size -= n;
        }
        return true;
    };
#else
    const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (file < 0) { error = "cannot exclusively create snapshot"; return false; }
    const auto write = [&](const void *data, std::size_t size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        while (size) { const auto n = ::write(file, bytes, size); if (n <= 0) return false; bytes += n; size -= static_cast<std::size_t>(n); }
        return true;
    };
#endif
    bool ok = write(header.data(), header.size());
    for (std::uint32_t y = 0; y < height && ok; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto rgba = pixels[static_cast<std::size_t>(y) * width + x];
            row[x * 3] = static_cast<unsigned char>(rgba);
            row[x * 3 + 1] = static_cast<unsigned char>(rgba >> 8);
            row[x * 3 + 2] = static_cast<unsigned char>(rgba >> 16);
        }
        ok = write(row.data(), row.size());
    }
#ifdef _WIN32
    ok = (FlushFileBuffers(file) != 0) && ok;
    ok = (CloseHandle(file) != 0) && ok;
    if (!ok) DeleteFileW(path.c_str()); // ONLY the file exclusively created above
#else
    ok = (::fsync(file) == 0) && ok;
    ok = (::close(file) == 0) && ok;
    if (!ok) ::unlink(path.c_str());
#endif
    if (!ok) error = "native snapshot write/flush/close failed";
    return ok;
}
// Call on the SDL/render owner only, after EE join and queue drain and BEFORE
// graphics teardown. display_frame is synchronous native CPU/GPU readback;
// copy_frame is async/previous-frame and is deliberately not used here.
template<class ReadFrame>
bool capture(const std::string &utf8, bool external, ReadFrame read_frame, std::string &error,
             std::uint32_t &width, std::uint32_t &height) {
    if (external) { error = "PS2_NATIVE_SNAPSHOT is unsupported for PCSX2 external GS; no fallback image"; return false; }
    std::filesystem::path path;
    if (!path_for(utf8, path, error)) return false;
    std::vector<std::uint32_t> pixels;
    width = height = 0;
    if (!read_frame(pixels, width, height)) { error = "native display_frame CPU/GPU readback failed (no image written)"; return false; }
    return write_ppm(path, pixels, width, height, error);
}
} // namespace native_snapshot
