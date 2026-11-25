#pragma once

#ifdef _WIN32
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string_view>

namespace at1::wsl_code_prewarm {

inline bool prefix(std::wstring_view value, std::wstring_view expected) noexcept {
    if (value.size() < expected.size()) return false;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        wchar_t c = value[i];
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (c != expected[i]) return false;
    }
    return true;
}

inline bool is_wsl_unc(std::wstring_view path) noexcept {
    if (prefix(path, L"\\\\?\\unc\\")) path.remove_prefix(8);
    else if (prefix(path, L"\\\\")) path.remove_prefix(2);
    else return false;
    constexpr std::wstring_view hosts[]{L"wsl.localhost\\", L"wsl$\\"};
    for (const auto host : hosts) {
        if (!prefix(path, host)) continue;
        path.remove_prefix(host.size());
        const auto slash = path.find(L'\\');
        return slash != path.npos && slash != 0 && slash + 1 < path.size();
    }
    return false;
}

struct Text { std::uint32_t rva{}, size{}; };

// Use the loaded PE, not guest ELF, a disk reread or a build-specific RVA.
inline Text code_text(const unsigned char *headers, std::size_t bytes) noexcept {
    IMAGE_DOS_HEADER dos{};
    if (bytes < sizeof dos) return {};
    std::memcpy(&dos, headers, sizeof dos);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof dos)) return {};
    const auto nt_offset = static_cast<std::size_t>(dos.e_lfanew);
    IMAGE_NT_HEADERS64 nt{};
    if (nt_offset > bytes || sizeof nt > bytes - nt_offset) return {};
    std::memcpy(&nt, headers + nt_offset, sizeof nt);
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.FileHeader.SizeOfOptionalHeader != sizeof nt.OptionalHeader) return {};
    const std::size_t table = nt_offset + sizeof nt, count = nt.FileHeader.NumberOfSections;
    if (!count || count > 96 || count > (bytes - table) / sizeof(IMAGE_SECTION_HEADER) ||
        table + count * sizeof(IMAGE_SECTION_HEADER) > nt.OptionalHeader.SizeOfHeaders) return {};
    Text result{};
    for (std::size_t i = 0; i < count; ++i) {
        IMAGE_SECTION_HEADER section{};
        std::memcpy(&section, headers + table + i * sizeof section, sizeof section);
        if (std::memcmp(section.Name, ".text\0\0", sizeof section.Name) != 0) continue;
        const DWORD code = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;
        const auto rva = section.VirtualAddress, size = section.Misc.VirtualSize;
        if (result.size || (section.Characteristics & code) != code ||
            (section.Characteristics & IMAGE_SCN_MEM_WRITE) || !size || size > (48u << 20) ||
            rva < nt.OptionalHeader.SizeOfHeaders || rva >= nt.OptionalHeader.SizeOfImage ||
            size > nt.OptionalHeader.SizeOfImage - rva) return {};
        result = {rva, size};
    }
    return result;
}

inline bool readable_code(const MEMORY_BASIC_INFORMATION &mem, HMODULE image) noexcept {
    if (mem.AllocationBase != image || mem.State != MEM_COMMIT || mem.Type != MEM_IMAGE ||
        (mem.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    const DWORD access = mem.Protect & 0xff;
    return access == PAGE_EXECUTE_READ || access == PAGE_EXECUTE_READWRITE || access == PAGE_EXECUTE_WRITECOPY;
}

// This worker owns only its heap state and a stable mapping of the main EXE.
// Stop at the existing GPU-ready edge without waiting for an in-flight fault.
class DuringShaderInit {
    struct Work {
        HMODULE image{};
        std::atomic<unsigned> refs{2}, total{}, touched{}, skipped{};
        std::atomic<bool> stop{}, done{};
        void release() noexcept { if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this; }
    };
    Work *work_{};

    static DWORD WINAPI run(void *opaque) noexcept {
        auto &w = *static_cast<Work *>(opaque);
        const auto self = GetCurrentProcess();
        SYSTEM_INFO sys{};
        GetSystemInfo(&sys);
        const std::uintptr_t page = sys.dwPageSize, base = reinterpret_cast<std::uintptr_t>(w.image);
        unsigned char headers[4096];
        SIZE_T size = 0;
        if (page == sizeof headers && !w.stop.load(std::memory_order_acquire) &&
            ReadProcessMemory(self, w.image, headers, sizeof headers, &size) && size == sizeof headers) {
            const auto text = code_text(headers, size);
            if (text.size && text.rva % page == 0 && base <= UINTPTR_MAX - text.rva - text.size) {
                const auto end = base + text.rva + text.size;
                w.total.store(static_cast<unsigned>((text.size + page - 1) / page), std::memory_order_relaxed);
                for (auto address = base + text.rva; address < end && !w.stop.load(std::memory_order_acquire);) {
                    MEMORY_BASIC_INFORMATION mem{};
                    if (!VirtualQuery(reinterpret_cast<const void *>(address), &mem, sizeof mem)) break;
                    const auto region = reinterpret_cast<std::uintptr_t>(mem.BaseAddress);
                    if (mem.RegionSize > UINTPTR_MAX - region || region + mem.RegionSize <= address) break;
                    const auto limit = std::min(end, region + mem.RegionSize);
                    if (!readable_code(mem, w.image)) {
                        w.skipped.fetch_add(static_cast<unsigned>((limit - address + page - 1) / page), std::memory_order_relaxed);
                        address = limit;
                        continue;
                    }
                    for (; address < limit && !w.stop.load(std::memory_order_acquire); address += page) {
                        // A one-byte demand read admits the page to this process's working set.
                        // The API reports a race/refusal instead of faulting through a raw pointer.
                        unsigned char byte;
                        if (ReadProcessMemory(self, reinterpret_cast<const void *>(address), &byte, 1, &size) && size == 1)
                            w.touched.fetch_add(1, std::memory_order_relaxed);
                        else
                            w.skipped.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
        w.done.store(true, std::memory_order_release);
        w.release();
        return 0;
    }

public:
    DuringShaderInit() noexcept {
        if (const auto *flag = std::getenv("AT1_WSL_CODE_PREWARM"); flag && std::strcmp(flag, "0") == 0) return;
        const auto image = GetModuleHandleW(nullptr);
        wchar_t path[1024];
        const DWORD n = image ? GetModuleFileNameW(image, path, static_cast<DWORD>(std::size(path))) : 0;
        if (!n || n >= std::size(path) || !is_wsl_unc({path, n})) return;
        auto *w = new (std::nothrow) Work;
        if (!w) return;
        w->image = image;
        const auto thread = CreateThread(nullptr, 0, run, w, 0, nullptr);
        if (!thread) { delete w; return; }
        CloseHandle(thread);
        work_ = w;
    }
    DuringShaderInit(const DuringShaderInit &) = delete;
    DuringShaderInit &operator=(const DuringShaderInit &) = delete;
    ~DuringShaderInit() { finish(false); }

    void finish(bool report = true) noexcept {
        auto *w = work_;
        if (!w) return;
        work_ = nullptr;
        w->stop.store(true, std::memory_order_release);
        if (report) {
            const bool exited = w->done.load(std::memory_order_acquire);
            std::fprintf(stderr, "[wsl-code-prewarm] pages=%u touched=%u skipped=%u worker_exited=%d\n",
                         w->total.load(std::memory_order_relaxed), w->touched.load(std::memory_order_relaxed),
                         w->skipped.load(std::memory_order_relaxed), int(exited));
        }
        w->release();
    }
};
} // namespace at1::wsl_code_prewarm
#endif
