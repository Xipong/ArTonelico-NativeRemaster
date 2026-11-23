// Create a private Windows Vulkan-cache envelope. This does not validate
// driver-private data; use a cache captured and bound by the owned loader.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::fputs("usage: pack-cache.exe RAW_VULKAN_CACHE PACKED_CACHE\n", stderr);
        return 2;
    }
    const auto fail = [](const char* message) {
        std::fprintf(stderr, "pack-cache: %s\n", message);
        return 1;
    };
    constexpr DWORD kMax = 32 * 1024 * 1024;
    const HANDLE input = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (input == INVALID_HANDLE_VALUE) return fail("cannot open the original cache");
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(input, &length) || length.QuadPart < 32 || length.QuadPart > kMax) {
        CloseHandle(input);
        return fail("invalid original cache size");
    }
    const auto size = static_cast<DWORD>(length.QuadPart);
    std::unique_ptr<unsigned char[]> raw(new (std::nothrow) unsigned char[size]);
    DWORD read = 0;
    const bool ok = raw && ReadFile(input, raw.get(), size, &read, nullptr) && read == size;
    CloseHandle(input);
    const unsigned char version_one[] = {32, 0, 0, 0, 1, 0, 0, 0};
    if (!ok || std::memcmp(raw.get(), version_one, sizeof version_one))
        return fail("expected a complete Vulkan version-one cache");

    constexpr DWORD header = 12;
    std::unique_ptr<unsigned char[]> packed(new (std::nothrow) unsigned char[size]);
    COMPRESSOR_HANDLE encoder = nullptr;
    if (!packed || !CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &encoder))
        return fail("cannot create the Windows LZMS encoder");
    SIZE_T written = 0;
    const bool compressed = Compress(encoder, raw.get(), size, packed.get()+header,
        size-header, &written);
    CloseCompressor(encoder);
    if (!compressed || written >= size-header) return fail("compressed data would not save space");
    std::memcpy(packed.get(), "AT1VKCZ1", 8);
    for (unsigned i = 0; i < 4; ++i) packed[8+i] = static_cast<unsigned char>(size >> (8*i));

    const HANDLE output = CreateFileW(argv[2], GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return fail("destination must be a new file");
    DWORD saved = 0;
    const auto total = static_cast<DWORD>(header + written);
    const bool wrote = WriteFile(output, packed.get(), total, &saved, nullptr) && saved == total;
    const bool closed = CloseHandle(output);
    if (!wrote || !closed) return fail("output is incomplete; discard it");
    std::printf("raw=%lu packed=%lu\n", static_cast<unsigned long>(size), static_cast<unsigned long>(total));
    return 0;
}
