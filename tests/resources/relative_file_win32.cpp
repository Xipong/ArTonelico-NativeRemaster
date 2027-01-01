// Executed on the Windows runner with the same compiler as PLAYER. This is
// a real filesystem oracle for RootDirectory + OBJ_DONT_REPARSE; portable
// request/cache tests cannot establish the NT contract or provider support.
#include "ps2/relative_file_win32.hpp"
#include <winioctl.h>

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using ps2::installed_file::RelativeFileOpen;
void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
template<class Fn> void refuses(Fn fn) {
    try { fn(); } catch (const std::runtime_error &) { return; }
    throw std::runtime_error("unsafe relative open was accepted");
}
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle) : value(handle) {
        check(handle && handle != INVALID_HANDLE_VALUE, "invalid test handle");
    }
    ~Handle() { CloseHandle(value); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};

void junction(const fs::path &path, const fs::path &target) {
    fs::create_directory(path);
    const Handle directory(CreateFileW(path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    const auto absolute = fs::absolute(target).make_preferred().native();
    const auto substitute = absolute.starts_with(L"\\\\") ?
        L"\\??\\UNC\\" + absolute.substr(2) : L"\\??\\" + absolute;
    // REPARSE_DATA_BUFFER's mount-point representation has an 8-byte common
    // header and four USHORT fields before its UTF-16 path buffer.
    struct Header {
        ULONG tag;
        USHORT length, reserved;
        USHORT substitute_offset, substitute_length, print_offset, print_length;
    };
    static_assert(sizeof(Header) == 16);
    const auto substitute_bytes = substitute.size() * sizeof(wchar_t);
    const auto print_bytes = absolute.size() * sizeof(wchar_t);
    const auto total = sizeof(Header) + substitute_bytes + sizeof(wchar_t) + print_bytes + sizeof(wchar_t);
    check(total <= MAXIMUM_REPARSE_DATA_BUFFER_SIZE, "fixture junction target too long");
    std::vector<std::uint8_t> bytes(total);
    Header header{IO_REPARSE_TAG_MOUNT_POINT, static_cast<USHORT>(total - 8), 0,
                  0, static_cast<USHORT>(substitute_bytes),
                  static_cast<USHORT>(substitute_bytes + sizeof(wchar_t)), static_cast<USHORT>(print_bytes)};
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), substitute.data(), substitute_bytes);
    std::memcpy(bytes.data() + sizeof(header) + substitute_bytes + sizeof(wchar_t), absolute.data(), print_bytes);
    DWORD done{};
    check(DeviceIoControl(directory.value, FSCTL_SET_REPARSE_POINT, bytes.data(),
                          static_cast<DWORD>(bytes.size()), nullptr, 0, &done, nullptr),
          "cannot create intermediate junction control");
}

unsigned backend_calls{};
NTSTATUS NTAPI unsupported(PHANDLE, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                          PIO_STATUS_BLOCK, ULONG sharing, ULONG options) {
    ++backend_calls;
    check(access == FILE_GENERIC_READ && sharing == (FILE_SHARE_READ | FILE_SHARE_WRITE),
          "relative reader changed leaf access/sharing contract");
    check(attributes->RootDirectory && (attributes->Attributes & 0x1000) &&
          (options & 0x00200000) && (options & 0x40), "relative reader omitted confinement flags");
    return static_cast<NTSTATUS>(0xc00000bbu);
}
NTSTATUS NTAPI denied(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG) {
    ++backend_calls;
    return static_cast<NTSTATUS>(0xc0000022u);
}

void provider_contract(HANDLE root) {
    backend_calls = 0;
    RelativeFileOpen unavailable(unsupported);
    check(!unavailable.open(root, L"safe.bin", true) && !unavailable.open(root, L"safe.bin", true),
          "unsupported provider returned a file");
    const auto unsupported_stats = unavailable.stats();
    check(backend_calls == 1 && unsupported_stats.attempts == 1 && unsupported_stats.unsupported == 1,
          "unsupported provider was reprobed per resource");
    RelativeFileOpen rejected(denied);
    refuses([&] { rejected.open(root, L"safe.bin", true); });
    refuses([&] { rejected.open(root, L"safe.bin", true); });
    check(rejected.stats().unsupported == 0 && rejected.stats().rejected == 2,
          "real access error silently selected fallback");
    RelativeFileOpen missing(nullptr);
    check(!missing.open(root, L"safe.bin", true) && missing.stats().unsupported == 1,
          "missing native API did not preserve the checked fallback");
}

void volume_policy(HANDLE root) {
    check(RelativeFileOpen::local_volume(false, DRIVE_FIXED, L"NTFS"),
          "fixed local NTFS did not admit its relative route");
    struct Case { bool unc; UINT type; std::wstring_view filesystem; };
    const Case refused[]{
        {true, DRIVE_FIXED, L"NTFS"}, {true, DRIVE_REMOTE, L"NTFS"},
        {false, DRIVE_REMOTE, L"NTFS"}, {false, DRIVE_UNKNOWN, L"NTFS"},
        {false, DRIVE_NO_ROOT_DIR, L"NTFS"}, {false, DRIVE_REMOVABLE, L"NTFS"},
        {false, DRIVE_FIXED, L"ReFS"}, {false, DRIVE_FIXED, L"FAT32"},
        {false, DRIVE_FIXED, L""}
    };
    backend_calls = 0;
    RelativeFileOpen route(denied);
    for (const auto &volume : refused) {
        const bool allowed = RelativeFileOpen::local_volume(volume.unc, volume.type, volume.filesystem);
        check(!allowed && !route.open(root, L"safe.bin", allowed),
              "untrusted namespace reached native opening instead of the absolute fallback");
    }
    check(backend_calls == 0 && route.stats().attempts == 0 && route.stats().unsupported == 0,
          "excluded provider was probed or treated as a supported local volume");
    check(!RelativeFileOpen::admit_root(root, LR"(\\wsl.localhost\Ubuntu\game)") &&
          !RelativeFileOpen::admit_root(root, LR"(\\server\share\game)") &&
          !RelativeFileOpen::admit_root(INVALID_HANDLE_VALUE, LR"(C:\game)"),
          "UNC or missing root bypassed positive volume admission");
}

void real_files(const fs::path &root) {
    fs::create_directories(root / "ordinary");
    fs::create_directories(root / "elsewhere");
    {
        std::ofstream file(root / "ordinary/payload.bin", std::ios::binary);
        file << "original\0payload";
        std::ofstream other(root / "elsewhere/payload.bin", std::ios::binary);
        other << "replacement";
    }
    const Handle directory(CreateFileW(root.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    const bool local = RelativeFileOpen::admit_root(directory.value, root.native());
    check(local, "Windows native-route fixture requires positively identified fixed local NTFS");
    RelativeFileOpen opener;
    const auto opened = opener.open(directory.value, L"ordinary\\payload.bin", local);
    check(opened.has_value(), "local Windows filesystem lacks the tested native contract");
    {
        const Handle file(*opened);
        LARGE_INTEGER size{};
        check(GetFileSizeEx(file.value, &size) && size.QuadPart == 8,
              "native relative open resolved the wrong source");
        // Same sharing as the original reader: a live mount permits in-place
        // updates. The caller must continue inspecting identity at each request.
        const Handle writer(CreateFileW((root / "ordinary/payload.bin").c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        const auto renamed = CreateFileW((root / "ordinary/payload.bin").c_str(), DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        check(renamed == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION,
              "native reader lost the no-delete handle lifetime");
    }
    for (const auto *name : {L"..\\ordinary\\payload.bin", L"ordinary\\..\\ordinary\\payload.bin",
                             L"\\ordinary\\payload.bin", L"C:\\ordinary\\payload.bin", L"ordinary\\\\payload.bin"})
        refuses([&] { opener.open(directory.value, name, local); });
    refuses([&] { opener.open(directory.value, L"missing.bin", local); });
    refuses([&] { opener.open(directory.value, L"ordinary", local); });
    junction(root / "jump", root / "elsewhere");
    refuses([&] { opener.open(directory.value, L"jump\\payload.bin", local); });
    // Replacing an *intermediate* ordinary directory between two requests is
    // also rejected, even though its target leads to an existing regular leaf.
    fs::rename(root / "ordinary", root / "saved");
    junction(root / "ordinary", root / "saved");
    refuses([&] { opener.open(directory.value, L"ordinary\\payload.bin", local); });
    fs::remove(root / "ordinary");
    fs::rename(root / "saved", root / "ordinary");
    const auto restored = opener.open(directory.value, L"ordinary\\payload.bin", local);
    check(restored.has_value(), "restoring a regular path left a stale rejection");
    CloseHandle(*restored);
    check(opener.stats().opened == 2 && opener.stats().unsupported == 0 && opener.stats().rejected == 4,
          "relative-open witnesses do not describe the executed route");
    provider_contract(directory.value);
    volume_policy(directory.value);
    fs::remove(root / "jump");
}
}

int main(int argc, char **argv) try {
    check(argc == 2, "expected disposable directory");
    real_files(fs::absolute(argv[1]));
    std::cout << "Windows relative sources: native route, positioned handle, namespace confinement, changes and unsupported fallback PASS\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
