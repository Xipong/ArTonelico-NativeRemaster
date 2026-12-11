#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>

#include <atomic>
#include <cstdint>
#include <limits>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ps2::at1::data {

// The fixed local NTFS counterpart of openat2(RESOLVE_BENEATH|RESOLVE_NO_SYMLINKS).
// The root is an already admitted, pinned directory, and the caller only
// supplies a relative name from its authenticated catalog. Unlike a Win32
// absolute open this asks the I/O manager to reject reparsing in *every*
// component of that name. FILE_OPEN_REPARSE_POINT alone protects only a leaf.
//
// Microsoft contracts: OBJECT_ATTRIBUTES (OBJ_DONT_REPARSE), NtOpenFile
// (RootDirectory), NtCreateFile (relative names and sharing semantics).
// https://learn.microsoft.com/windows/win32/api/ntdef/ns-ntdef-_object_attributes
// https://learn.microsoft.com/windows/win32/api/winternl/nf-winternl-ntopenfile
class RelativeFileOpen {
public:
    using Backend = NTSTATUS (NTAPI *)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
    explicit RelativeFileOpen(Backend backend = function()) : backend_(backend) {}

    struct Stats {
        std::uint64_t attempts{}, opened{}, unsupported{}, rejected{};
    };

    static bool local_volume(bool unc, UINT drive_type, std::wstring_view filesystem) noexcept {
        return !unc && drive_type == DRIVE_FIXED && filesystem == L"NTFS";
    }

    // Admission runs once for the pinned mount, never on a member lookup.
    // Remote providers can accept relative opens while permitting a rename
    // outside Windows sharing rules. Keep their original absolute namespace.
    static bool admit_root(HANDLE root, std::wstring_view absolute) noexcept {
        if (!root || root == INVALID_HANDLE_VALUE || absolute.size() < 3 ||
            absolute[1] != L':' || absolute[2] != L'\\' ||
            !((absolute[0] >= L'A' && absolute[0] <= L'Z') ||
              (absolute[0] >= L'a' && absolute[0] <= L'z'))) return false;
        const wchar_t drive[]{absolute[0], L':', L'\\', L'\0'};
        const auto type = GetDriveTypeW(drive);
        if (type != DRIVE_FIXED) return false;
        wchar_t filesystem[MAX_PATH + 1]{};
        if (!GetVolumeInformationByHandleW(root, nullptr, 0, nullptr, nullptr, nullptr,
                                         filesystem, static_cast<DWORD>(std::size(filesystem)))) return false;
        return local_volume(false, type, filesystem);
    }

    // nullopt means the mount policy excludes relative lookup, or the native
    // contract is unavailable. Use the existing absolute confined traversal.
    // Missing, changed or unsafe paths are errors, never a fallback request.
    std::optional<HANDLE> open(HANDLE root, std::wstring_view relative, bool local_fixed_ntfs) const {
        if (!local_fixed_ntfs) return {};
        if (!supported_.load(std::memory_order_relaxed)) return {};
        const auto call = backend_;
        if (!call) {
            disable();
            return {};
        }
        if (!root || root == INVALID_HANDLE_VALUE || relative.empty() ||
            relative.front() == L'\\' || relative.front() == L'/' ||
            relative.find(L':') != relative.npos || relative.find(L'\0') != relative.npos ||
            relative.size() > std::numeric_limits<USHORT>::max() / sizeof(wchar_t))
            throw std::runtime_error("installed file: invalid relative open capability");
        // Catalog names are already canonical; reject dot/empty segments as
        // well so this low-level helper cannot become an escape hatch if used
        // by another caller later. This does no host I/O or allocation.
        for (auto rest = relative;;) {
            const auto slash = rest.find_first_of(L"\\/");
            const auto part = rest.substr(0, slash);
            if (part.empty() || part == L"." || part == L"..")
                throw std::runtime_error("installed file: noncanonical relative name");
            if (slash == rest.npos) break;
            rest.remove_prefix(slash + 1);
        }
        UNICODE_STRING name{};
        name.Length = name.MaximumLength = static_cast<USHORT>(relative.size() * sizeof(wchar_t));
        name.Buffer = const_cast<wchar_t *>(relative.data());
        OBJECT_ATTRIBUTES attributes{};
        attributes.Length = sizeof(attributes);
        attributes.RootDirectory = root;
        attributes.ObjectName = &name;
        // winternl.h SDKs expose the structures but do not all export these
        // documented ntdef.h/ntifs.h constants to user-mode C++ consumers.
        constexpr ULONG case_insensitive = 0x40, dont_reparse = 0x1000;
        constexpr ULONG non_directory = 0x40, open_reparse_point = 0x00200000;
        constexpr ULONG backup_intent = 0x00004000;
        attributes.Attributes = case_insensitive | dont_reparse;
        IO_STATUS_BLOCK io{};
        HANDLE file = INVALID_HANDLE_VALUE;
        attempts_.fetch_add(1, std::memory_order_relaxed);
        const auto status = call(&file, FILE_GENERIC_READ, &attributes, &io,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 non_directory | open_reparse_point | backup_intent);
        if (status == 0 && file && file != INVALID_HANDLE_VALUE) {
            opened_.fetch_add(1, std::memory_order_relaxed);
            return file;
        }
        if (file && file != INVALID_HANDLE_VALUE) CloseHandle(file);
        const auto code = static_cast<std::uint32_t>(status);
        if (code == 0xc0000002u || code == 0xc000000du ||
            code == 0xc0000010u || code == 0xc00000bbu) {
            // NOT_IMPLEMENTED / INVALID_PARAMETER / INVALID_DEVICE_REQUEST /
            // NOT_SUPPORTED. Remember provider support per mounted root.
            disable();
            return {};
        }
        rejected_.fetch_add(1, std::memory_order_relaxed);
        throw std::runtime_error("installed file: confined relative open failed (NTSTATUS " +
                                 std::to_string(code) + ")");
    }

    Stats stats() const {
        return {attempts_.load(std::memory_order_relaxed), opened_.load(std::memory_order_relaxed),
                unsupported_.load(std::memory_order_relaxed), rejected_.load(std::memory_order_relaxed)};
    }

private:
    static Backend function() {
        static const auto result = [] {
            const auto module = GetModuleHandleW(L"ntdll.dll");
            return module ? reinterpret_cast<Backend>(GetProcAddress(module, "NtOpenFile")) : nullptr;
        }();
        return result;
    }
    void disable() const {
        if (supported_.exchange(false, std::memory_order_relaxed))
            unsupported_.fetch_add(1, std::memory_order_relaxed);
    }

    const Backend backend_;
    mutable std::atomic<bool> supported_{true};
    mutable std::atomic<std::uint64_t> attempts_{}, opened_{}, unsupported_{}, rejected_{};
};

} // namespace ps2::at1::data
#endif
