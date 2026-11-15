#include "external.hpp"
#include "external_contract.hpp"
#include "ps2/external_gs.hpp"
#include "ps2/os.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace ps2::gs::external {
namespace {
[[noreturn]] void fail(const std::string &why) {
    std::fprintf(stderr, "[external-gs] %s; no backend fallback\n", why.c_str());
    std::fflush(stderr);
    std::exit(EXIT_FAILURE);
}
std::thread::id owner;
bool opened = false;
const Pcsx2GsApi *api = nullptr;
using GifPath = void (*)(std::uint32_t, const std::uint8_t *, std::uint32_t);
using GifSoftReset = void (*)(std::uint32_t);
GifPath gif_path = nullptr;
GifSoftReset soft_reset = nullptr;
Progress progress;
std::atomic<std::uint64_t> primitive_count{0}, gif_qwords{0}, fields{0}, fifo_qwords{0};
struct alignas(16) Qword { std::uint8_t bytes[16]; };
std::vector<Qword> aligned;
std::string closing_snapshot;
void check_owner() {
    if (!opened) fail("PCSX2 GS requires an attached Win32 HWND: use --window (headless is unsupported)");
    if (owner != std::this_thread::get_id()) fail("PCSX2 GS operation outside its window/render owner");
}
#ifdef _WIN32
HMODULE module = nullptr;
std::wstring wide(const std::string &s) {
    if (s.empty()) fail("empty Windows path");
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
    if (!n) fail("invalid UTF-8 Windows path");
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, w.data(), n);
    w.pop_back();
    return w;
}
std::string configured_path(const char *name, bool required) {
    const std::string s = os::env(name);
    if (s.empty() && !required) return s;
    if (!absolute_windows_path(s)) fail(std::string(name) + " must be an explicit absolute Windows path");
    (void)wide(s); // Reject invalid UTF-8 rather than using the ANSI fallback in os::path().
    return s;
}
std::filesystem::path path(const std::string &s) { return std::filesystem::path(wide(s)); }
bool directory(const std::filesystem::path &p) {
    std::error_code ec;
    return std::filesystem::is_directory(p, ec) && !ec;
}
#endif
}

bool selected() {
    static const bool value = [] {
        const std::string backend = os::env("PS2_GS_BACKEND");
        if (backend.empty()) return false;
        if (backend != "pcsx2") fail("PS2_GS_BACKEND must be empty or pcsx2");
#ifndef _WIN64
        fail("PS2_GS_BACKEND=pcsx2 requires a native Windows x64 build");
#endif
        return true;
    }();
    return value;
}
void validate() {
    if (!selected()) return;
    if (!os::env("PS2_SDL_RENDERER").empty()) fail("PS2_SDL_RENDERER conflicts with PS2_GS_BACKEND=pcsx2");
    if (!os::env("PS2_DUMP_VRAM").empty() || !os::env("PS2_DUMP_VRAM_RAW").empty())
        fail("native VRAM dump flags are not supported with the external GS");
}
void open(void *hwnd, std::uint32_t width, std::uint32_t height, int scale, bool widescreen) {
    validate();
    if (opened) fail("PCSX2 GS is already attached");
    if (!hwnd || !width || !height) fail("PCSX2 GS requires a nonempty Win32 client window");
#ifdef _WIN32
    const auto dll = configured_path("PS2_PCSX2_GS_DLL", true);
    const auto resources = configured_path("PS2_PCSX2_GS_RESOURCES", true);
    const auto cache = configured_path("PS2_PCSX2_GS_CACHE", true);
    const auto textures = configured_path("PS2_PCSX2_GS_TEXTURES", false);
    closing_snapshot = configured_path("PS2_PCSX2_GS_SNAPSHOT", false);
    std::error_code ec;
    if (!closing_snapshot.empty()) {
        const auto target = path(closing_snapshot);
        if (target.extension() != L".bmp" || !directory(target.parent_path()))
            fail("PS2_PCSX2_GS_SNAPSHOT requires an existing parent directory and .bmp extension");
        if (std::filesystem::exists(target, ec) || ec)
            fail("refusing to overwrite PS2_PCSX2_GS_SNAPSHOT");
    }
    if (!std::filesystem::is_regular_file(path(dll), ec) || ec) fail("PS2_PCSX2_GS_DLL is not a regular file");
    if (!directory(path(resources) / L"shaders")) fail("PS2_PCSX2_GS_RESOURCES must contain shaders/");
    if (!textures.empty() && (!directory(path(textures)) || textures.find_first_of(";\r\n") != std::string::npos))
        fail("PS2_PCSX2_GS_TEXTURES must be an existing directory without option delimiters");
    std::filesystem::create_directories(path(cache), ec);
    if (ec || !directory(path(cache))) fail("cannot create explicit PS2_PCSX2_GS_CACHE");
    const auto probe = path(cache) / (L".artonelico-gs-write-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) fail("PS2_PCSX2_GS_CACHE is not writable");
    CloseHandle(file);
    owner = std::this_thread::get_id();
    module = LoadLibraryW(wide(dll).c_str());
    if (!module) fail("LoadLibraryW(PS2_PCSX2_GS_DLL) failed, Win32 error " + std::to_string(GetLastError()));
    const auto get_api = reinterpret_cast<Pcsx2GsGetApiFn>(GetProcAddress(module, "pcsx2gs_get_api"));
    gif_path = reinterpret_cast<GifPath>(GetProcAddress(module, "pcsx2gs_gif_path"));
    soft_reset = reinterpret_cast<GifSoftReset>(GetProcAddress(module, "pcsx2gs_gif_soft_reset"));
    api = get_api ? get_api(PCSX2GS_API_VERSION) : nullptr;
    if (!api || api->version != PCSX2GS_API_VERSION || !gif_path || !soft_reset)
        fail("DLL requires C ABI v4, pcsx2gs_gif_path and project extension pcsx2gs_gif_soft_reset (apply external-gs-fixer-extension.patch)");
    if (!api->open || !api->close || !api->vsync || !api->reset || !api->read_fifo || !api->resize || !api->set_scale || !api->load_vram)
        fail("incomplete PCSX2 GS v4 function table");
    if (!closing_snapshot.empty() && !api->snapshot) fail("selected DLL has no actual GS snapshot function");
    // No game-specific DoD profiles, eager 4.4 GB upload, dump, or namespace inference.
    std::string options = "particle_edges_profile=off;texture_precache=0;texture_prefetch=0;texture_dump=0;texture_threads=2;texture_cache_mb=256;texture_upload_mb=16;texture_keep_mb=256;widescreen=";
    options += aspect(widescreen) ? "1" : "0";
    if (!textures.empty()) options += ";texture_dir=" + textures;
    const Pcsx2GsOpenParams params{hwnd, width, height, static_cast<float>(scale), resources.c_str(), cache.c_str(), 0u, 0u, options.c_str()};
    // stretch=0, widescreen=0/1 => physical 4:3 / 16:9 with bars, never raw 640/448.
    if (!api->open(&params)) fail("PCSX2 GS DX11 open failed");
    opened = true;
    std::fprintf(stderr, "[external-gs] PCSX2 v4 DX11, window %ux%u, internal scale %dx, physical aspect %s, replacements %s (matches unverified)\n",
                 width, height, scale, widescreen ? "16:9" : "4:3", textures.empty() ? "off" : textures.c_str());
#else
    (void)scale; (void)widescreen;
    fail("PCSX2 GS requires native Windows x64");
#endif
}
void close() {
    if (!opened) return;
    check_owner();
    if (!closing_snapshot.empty()) {
#ifdef _WIN32
        std::error_code ec;
        if (std::filesystem::exists(path(closing_snapshot), ec) || ec)
            fail("snapshot target appeared during execution; refusing overwrite");
#endif
        if (!fields.load() || !api->snapshot(closing_snapshot.c_str()))
            fail("actual external GS closing snapshot failed");
        std::fprintf(stderr, "[external-gs] actual closing snapshot after %llu submitted fields: %s\n",
                     static_cast<unsigned long long>(fields.load()), closing_snapshot.c_str());
    }
    api->close();
    opened = false;
    api = nullptr; gif_path = nullptr; soft_reset = nullptr;
    aligned.clear();
#ifdef _WIN32
    // Fixer's Open registers DLL-owned atexit handlers in the process CRT. Keep the
    // module resident until process termination, even after GSclose (no dangling callbacks).
    module = nullptr;
#endif
}
void resize(std::uint32_t width, std::uint32_t height) {
    check_owner();
    if (width && height) api->resize(width, height); // minimized window is not a scale change
}
void reset(bool clear_vram) {
    check_owner();
    if (clear_vram) {
        // Full native machine reset ONLY, never GIF parser reset or CSR.RESET.
        std::vector<Qword> zero((4u << 20) / 16);
        api->load_vram(reinterpret_cast<const std::uint8_t *>(zero.data()), 4u << 20);
    }
    api->reset();
    progress.reset(clear_vram);
    primitive_count.store(progress.total, std::memory_order_relaxed);
}
void gif_soft_reset(std::uint32_t mask) {
    check_owner();
    soft_reset(mask & 7u); // independent PATH1/2/3 parser reset; never replaces VRAM
}
void gif(int path, const std::uint8_t *data, std::uint32_t qwc) {
    check_owner();
    if (path < 1 || path > 3 || (!data && qwc)) fail("invalid per-path GIF message");
    if (!qwc) return;
    if (reinterpret_cast<std::uintptr_t>(data) & 15u) {
        aligned.resize(qwc);
        std::memcpy(aligned.data(), data, static_cast<std::size_t>(qwc) * 16);
        data = reinterpret_cast<const std::uint8_t *>(aligned.data());
    }
    gif_path(static_cast<std::uint32_t>(path), data, qwc);
    gif_qwords.fetch_add(qwc, std::memory_order_relaxed);
}
void read_fifo(std::uint8_t *data, std::uint32_t qwc) {
    check_owner();
    if (!qwc) return;
    if (!data) fail("null FIFO target");
    aligned.resize(qwc);
    std::memset(aligned.data(), 0, static_cast<std::size_t>(qwc) * 16);
    api->read_fifo(reinterpret_cast<std::uint8_t *>(aligned.data()), qwc);
    std::memcpy(data, aligned.data(), static_cast<std::size_t>(qwc) * 16);
    fifo_qwords.fetch_add(qwc, std::memory_order_relaxed);
}
void present(const Pcsx2GsPrivRegs &regs) {
    check_owner();
    api->vsync(&regs);
    fields.fetch_add(1, std::memory_order_relaxed); // actual queue-delivered fields, not timer-generated images
}
void note_write(std::uint32_t reg, std::uint64_t value) {
    progress.write(reg, value);
    primitive_count.store(progress.total, std::memory_order_relaxed);
}
std::uint64_t primitives() { return primitive_count.load(std::memory_order_relaxed); }
void stats() {
    std::fprintf(stderr, "[external-gs] GIF qwords %llu, assembled primitive kicks %llu, submitted vsyncs %llu, FIFO qwords %llu (not image/hash-match evidence)\n",
                 static_cast<unsigned long long>(gif_qwords.load()), static_cast<unsigned long long>(primitives()),
                 static_cast<unsigned long long>(fields.load()), static_cast<unsigned long long>(fifo_qwords.load()));
}
}
namespace ps2 {
bool external_gs_selected() { return gs::external::selected(); }
void shutdown_graphics() { if (gs::external::selected()) gs::external::close(); }
}
