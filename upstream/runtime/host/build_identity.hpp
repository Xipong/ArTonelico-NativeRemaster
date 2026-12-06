#pragma once

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <link.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#endif

namespace ps2::host {
// Read the linker's identifier from the already mapped executable. This also
// identifies builds produced from staged or locally modified sources.
inline void log_build_identity(std::FILE* log) {
    const unsigned char* bytes = nullptr;
    std::size_t size = 0;
#if defined(_WIN32)
    const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    const auto& debug = pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto* entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(image + debug.VirtualAddress);
    for (std::size_t i = 0; i < debug.Size / sizeof(*entries); ++i) {
        const auto& entry = entries[i];
        if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry.SizeOfData < 24 || !entry.AddressOfRawData) continue;
        const auto* record = image + entry.AddressOfRawData;
        if (std::memcmp(record, "RSDS", 4) != 0) continue;
        GUID guid;
        DWORD age;
        std::memcpy(&guid, record + 4, sizeof guid);
        std::memcpy(&age, record + 20, sizeof age);
        std::fprintf(log, "[build] codeview=%08lx%04x%04x", static_cast<unsigned long>(guid.Data1),
                     unsigned(guid.Data2), unsigned(guid.Data3));
        for (auto byte : guid.Data4) std::fprintf(log, "%02x", unsigned(byte));
        std::fprintf(log, " age=%lu\n", static_cast<unsigned long>(age));
        return;
    }
#elif defined(__linux__)
    struct Note { const unsigned char* bytes; std::size_t size; } note{};
    dl_iterate_phdr([](dl_phdr_info* image, std::size_t, void* out) {
        if (image->dlpi_name && *image->dlpi_name) return 0;
        for (unsigned i = 0; i < image->dlpi_phnum; ++i) {
            const auto& ph = image->dlpi_phdr[i];
            if (ph.p_type != PT_NOTE) continue;
            const auto* p = reinterpret_cast<const unsigned char*>(image->dlpi_addr + ph.p_vaddr);
            const auto* end = p + ph.p_filesz;
            while (std::size_t(end - p) >= sizeof(ElfW(Nhdr))) {
                ElfW(Nhdr) header;
                std::memcpy(&header, p, sizeof header);
                p += sizeof header;
                const auto aligned = [](std::size_t n) { return (n + 3) & ~std::size_t(3); };
                const auto names = aligned(header.n_namesz), data = aligned(header.n_descsz);
                if (names > std::size_t(end - p) || data > std::size_t(end - p) - names) break;
                if (header.n_type == NT_GNU_BUILD_ID && header.n_namesz == 4 && std::memcmp(p, "GNU", 4) == 0) {
                    *static_cast<Note*>(out) = {p + names, header.n_descsz};
                    return 1;
                }
                p += names + data;
            }
        }
        return 1;
    }, &note);
    bytes = note.bytes;
    size = note.size;
#elif defined(__APPLE__)
    const auto* image = _dyld_get_image_header(0);
    const auto* p = reinterpret_cast<const unsigned char*>(image) +
                    (image->magic == MH_MAGIC_64 ? sizeof(mach_header_64) : sizeof(mach_header));
    for (unsigned i = 0; i < image->ncmds; ++i) {
        const auto* command = reinterpret_cast<const load_command*>(p);
        if (command->cmd == LC_UUID) {
            const auto* id = reinterpret_cast<const uuid_command*>(command);
            bytes = id->uuid;
            size = sizeof id->uuid;
            break;
        }
        p += command->cmdsize;
    }
#endif
    std::fputs("[build] id=", log);
    if (!size) std::fputs("unavailable", log);
    for (std::size_t i = 0; i < size; ++i) std::fprintf(log, "%02x", unsigned(bytes[i]));
    std::fputc('\n', log);
}
}
