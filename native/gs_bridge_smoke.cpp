// Standalone Windows x64 C-ABI consumer. No GS internals, import library, game or input injection.
// Build against the pinned Fixer include/pcsx2gs_api.h; see docs/gs-bridge-smoke.md.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include "pcsx2gs_api.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace
{
static_assert(sizeof(void*) == 8, "Build this client for Windows x64");
static_assert(PCSX2GS_API_VERSION == 4u, "Review ABI before changing the pinned header");
using GifPathFn = void (*)(uint32_t, const uint8_t*, uint32_t); // Bridge.cpp, not in the table/header
constexpr uint32_t kWidth = 640, kHeight = 448;
constexpr uint32_t kClientWidth = 1280, kClientHeight = 896;
constexpr uint64_t kReadBlit = 10ull << 16; // SBP=0, SBW=10 (640 pixels), SPSM=PSMCT32
constexpr uint64_t kReadSize = 8ull | (4ull << 32); // 8x4 pixels = 128 bytes = 8 qwords
constexpr const char* kOptions =
    "fxaa=0;cas=0;shadeboost=0;tv_shader=0;present_filter=0;dithering=0;"
    "texture_filtering=0;trilinear=0;anisotropy=0;blending=1;"
    "texture_dir=;texture_precache=0;texture_prefetch=0;particle_edges_profile=off;"
    "widescreen=0;exclusive_fullscreen=0;native_scaling=0;half_pixel_offset=0;"
    "bilinear_upscale=2;round_sprite=0;align_sprite=0;merge_sprite=0";

[[noreturn]] void Fail(const std::string& text) { throw std::runtime_error(text); }
void Require(bool condition, const std::string& text) { if (!condition) Fail(text); }
std::string WinError(const char* operation)
{
    return std::string(operation) + " Win32 error=" + std::to_string(GetLastError());
}
void CheckWin(bool condition, const char* operation) { if (!condition) Fail(WinError(operation)); }
std::string Utf8(const std::wstring& text)
{
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    Require(n > 0, WinError("WideCharToMultiByte"));
    std::string out(static_cast<size_t>(n), '\0');
    CheckWin(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
            static_cast<int>(text.size()), out.data(), n, nullptr, nullptr) == n,
            "WideCharToMultiByte");
    return out;
}
std::string PathText(const fs::path& path) { return Utf8(path.wstring()); }

struct Options
{
    fs::path dll, resources, cache, output;
    uint32_t frames = 60;
};
void Usage()
{
    std::puts("gs_bridge_smoke.exe --dll <absolute.dll> --resources <absolute resources dir>\n"
              "  --cache <absolute writable dir> --output <absolute fresh output dir> [--frames 60]\n"
              "Runs scales 1 and 2; 12..600 vsyncs PER scale. No user-input automation.\n"
              "--help does not load a DLL or create a window. Quote paths containing spaces.");
}
Options Parse(int argc, wchar_t** argv)
{
    Options o;
    unsigned seen = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring key = argv[i];
        Require(i + 1 < argc, "Missing value after " + Utf8(key));
        const std::wstring value = argv[++i];
        unsigned bit = 0;
        fs::path* path = nullptr;
        if (key == L"--dll") { bit = 1; path = &o.dll; }
        else if (key == L"--resources") { bit = 2; path = &o.resources; }
        else if (key == L"--cache") { bit = 4; path = &o.cache; }
        else if (key == L"--output") { bit = 8; path = &o.output; }
        else if (key == L"--frames")
        {
            bit = 16;
            Require(!value.empty() && value.find_first_not_of(L"0123456789") == std::wstring::npos,
                    "--frames must be a decimal integer in 12..600");
            Require(value.size() <= 3, "--frames must be in 12..600");
            o.frames = static_cast<uint32_t>(std::stoul(value));
            Require(o.frames >= 12 && o.frames <= 600, "--frames must be in 12..600");
        }
        else Fail("Unknown option: " + Utf8(key));
        Require((seen & bit) == 0, "Duplicate option: " + Utf8(key));
        seen |= bit;
        if (path)
        {
            *path = fs::path(value).lexically_normal();
            Require(path->is_absolute(), Utf8(key) + " requires an absolute Windows/UNC path");
        }
    }
    Require((seen & 15) == 15, "--dll, --resources, --cache and --output are all required");
    return o;
}
void Prepare(const Options& o)
{
    Require(fs::is_regular_file(o.dll), "DLL file not found: " + PathText(o.dll));
    Require(fs::is_directory(o.resources / L"shaders"),
            "resources must contain shaders/: " + PathText(o.resources));
    fs::create_directories(o.cache);
    fs::create_directories(o.output);
    Require(!fs::equivalent(o.output, o.cache) && !fs::equivalent(o.output, o.resources),
            "Output must be separate from cache/resources");
    for (const wchar_t* name : {L"smoke-report.txt", L"scale1.bmp", L"scale2.bmp",
                               L"scale1-fifo.bin", L"scale2-fifo.bin",
                               L"scale1-local.bin", L"scale2-local.bin"})
        Require(!fs::exists(o.output / name), "Refusing to overwrite: " + PathText(o.output / name));
    const fs::path probe = o.cache / (L"gs-smoke-write-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    Require(h != INVALID_HANDLE_VALUE, WinError("Cache write probe"));
    CloseHandle(h);
}
class Report
{
    std::ofstream file;
public:
    explicit Report(const fs::path& path) : file(path, std::ios::binary)
    {
        Require(file.is_open(), "Cannot open report: " + PathText(path));
        file.exceptions(std::ios::badbit | std::ios::failbit);
    }
    void Line(const std::string& line)
    {
        file << line << std::endl;
        std::cout << line << std::endl;
    }
};
struct Com
{
    Com() { Require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "CoInitializeEx failed"); }
    ~Com() { CoUninitialize(); }
};
class Module
{
    HMODULE handle = nullptr;
    DLL_DIRECTORY_COOKIE directory = nullptr;
public:
    explicit Module(const fs::path& path)
    {
        CheckWin(SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != 0,
                 "SetDefaultDllDirectories");
        directory = AddDllDirectory(path.parent_path().c_str());
        Require(directory != nullptr, WinError("AddDllDirectory"));
        handle = LoadLibraryW(path.c_str()); // explicit caller-supplied absolute path, never a basename search
        if (!handle)
        {
            const std::string error = WinError("LoadLibraryW");
            RemoveDllDirectory(directory);
            Fail(error);
        }
    }
    ~Module() { if (handle) FreeLibrary(handle); if (directory) RemoveDllDirectory(directory); }
    template<class T> T Symbol(const char* name)
    {
        const auto proc = GetProcAddress(handle, name);
        Require(proc != nullptr, "Missing DLL export: " + std::string(name));
        return reinterpret_cast<T>(proc);
    }
    fs::path LoadedPath() const
    {
        std::vector<wchar_t> buffer(32768);
        const DWORD n = GetModuleFileNameW(handle, buffer.data(), static_cast<DWORD>(buffer.size()));
        Require(n > 0 && n < buffer.size(), WinError("GetModuleFileNameW"));
        return fs::path(std::wstring(buffer.data(), n));
    }
};
LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CLOSE) { PostQuitMessage(0); return 0; }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}
class Window
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    const wchar_t* className = L"ArTonelicoGsBridgeSmoke";
    ATOM atom = 0;
public:
    HWND hwnd = nullptr;
    Window()
    {
        // Windows 10+: physical client coordinates, independent of display DPI virtualization.
        CheckWin(SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != 0,
                 "SetProcessDpiAwarenessContext");
        WNDCLASSW wc{};
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        atom = RegisterClassW(&wc);
        Require(atom != 0, WinError("RegisterClassW"));
        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        constexpr DWORD exStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        RECT rect{0, 0, static_cast<LONG>(kClientWidth), static_cast<LONG>(kClientHeight)};
        if (!AdjustWindowRectEx(&rect, style, FALSE, exStyle))
        {
            UnregisterClassW(className, instance);
            Fail(WinError("AdjustWindowRectEx"));
        }
        hwnd = CreateWindowExW(exStyle, className, L"PCSX2 GS C-ABI smoke (synthetic, no game)",
            style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
            nullptr, nullptr, instance, nullptr);
        if (!hwnd)
        {
            const std::string error = WinError("CreateWindowExW");
            UnregisterClassW(className, instance);
            Fail(error);
        }
        ShowWindow(hwnd, SW_SHOWNOACTIVATE); // private desktop may be selected by the parent launcher
    }
    ~Window() { if (hwnd) DestroyWindow(hwnd); if (atom) UnregisterClassW(className, instance); }
    void Pump()
    {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            Require(msg.message != WM_QUIT, "Window closed before smoke completed");
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Require(IsWindow(hwnd) != 0 && !IsIconic(hwnd), "Render window destroyed/minimized");
    }
};
struct Session
{
    const Pcsx2GsApi* api;
    bool opened = false;
    ~Session() { if (opened) api->close(); }
    void Close() { if (opened) { api->close(); opened = false; } }
};

struct alignas(16) Qword { uint64_t lo, hi; };
static_assert(sizeof(Qword) == 16 && alignof(Qword) == 16);
struct Packet
{
    std::vector<Qword> data{{0, 0xE}}; // PACKED, NREG=1, A+D
    void Ad(uint8_t reg, uint64_t value) { data.push_back({value, reg}); }
    void Seal()
    {
        Require(data.size() > 1 && data.size() <= 0x8000, "Invalid GIF packet size");
        data[0].lo = (data.size() - 1) | (1ull << 15) | (1ull << 60); // NLOOP, EOP, NREG
    }
};
void Send(GifPathFn gif, uint32_t path, const Packet& p, size_t start, size_t count)
{
    Require(path >= 1 && path <= 3 && count && start < p.data.size() && count <= p.data.size() - start,
            "Invalid per-path packet range");
    const auto* bytes = reinterpret_cast<const uint8_t*>(p.data.data() + start);
    Require((reinterpret_cast<uintptr_t>(bytes) & 15u) == 0, "Unaligned GIF buffer");
    gif(path, bytes, static_cast<uint32_t>(count));
}
void Send(GifPathFn gif, uint32_t path, const Packet& p) { Send(gif, path, p, 0, p.data.size()); }
uint64_t Rgbaq(uint8_t r, uint8_t g, uint8_t b)
{
    return r | (uint64_t(g) << 8) | (uint64_t(b) << 16) | (0x80ull << 24) | (0x3F800000ull << 32);
}
uint64_t Xyz(uint32_t x, uint32_t y) { return uint64_t(x * 16) | (uint64_t(y * 16) << 16); }
Packet Sprite(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint64_t color)
{
    Packet p;
    p.Ad(0x00, 6); // PRIM: flat, untextured, opaque sprite, context 1
    p.Ad(0x01, color);
    p.Ad(0x05, Xyz(x0, y0));
    p.Ad(0x05, Xyz(x1, y1));
    p.Seal();
    return p;
}
void Draw(GifPathFn gif)
{
    Packet base;
    base.Ad(0x4C, 10ull << 16); // FRAME_1: FBP=0, FBW=10, PSMCT32, no mask
    base.Ad(0x4E, 1ull << 32); // ZBUF_1: ZMSK
    base.Ad(0x40, (639ull << 16) | (447ull << 48)); // inclusive SCISSOR_1
    base.Ad(0x18, 0); // XYOFFSET_1
    base.Ad(0x47, (1ull << 16) | (1ull << 17)); // TEST_1: ZTE, ZTST=always
    base.Ad(0x1A, 1); // PRMODECONT
    base.Ad(0x46, 1); // COLCLAMP
    base.Ad(0x49, 0); // PABE
    base.Ad(0x4A, 0); // FBA_1
    base.Ad(0x22, 0); // SCANMSK
    base.Ad(0x00, 6);
    base.Ad(0x01, Rgbaq(0x10, 0x30, 0x90));
    base.Ad(0x05, Xyz(0, 0));
    base.Ad(0x05, Xyz(kWidth, kHeight));
    base.Seal();
    const Packet red = Sprite(100, 100, 300, 250, Rgbaq(0xE0, 0x20, 0x20));
    const Packet green = Sprite(340, 180, 600, 400, Rgbaq(0x20, 0xC0, 0x40));
    Send(gif, 3, base);
    Send(gif, 2, red, 0, 2); // leave PATH2's tag in flight after PRIM
    Send(gif, 1, green); // independent tag state, shared GS drawing state
    Send(gif, 2, red, 2, red.data.size() - 2); // RGBAQ + two vertices; no new tag
}
Pcsx2GsPrivRegs DisplayRegs()
{
    Pcsx2GsPrivRegs regs{};
    regs.regset1[0] = 0xFF21; // PMODE: EN1, MMOD, ALP=FF
    regs.regset1[1] = 32ull << 3; // SMODE1: LC=32, CMOD=0 => 480p timing
    regs.regset1[2] = 0; // SMODE2: progressive, not interlaced
    regs.regset1[7] = 10ull << 9; // DISPFB1: FBP=0, FBW=10, PSMCT32
    // DISPLAY1: DX=312 DY=52 MAGH=1 MAGV=0 DW=1279 DH=447 => 640x448.
    regs.regset1[8] = 312ull | (52ull << 12) | (1ull << 23) | (1279ull << 32) | (447ull << 44);
    // Keep CSR.FIELD fixed for progressive output; artificial field toggling can trigger interlace heuristics.
    return regs;
}
struct Sample { const char* name; uint32_t x, y; std::array<uint8_t, 3> rgb; };
constexpr std::array<Sample, 3> kSamples{{
    {"blue", 32, 32, {0x10, 0x30, 0x90}},
    {"red", 160, 150, {0xE0, 0x20, 0x20}},
    {"green", 400, 220, {0x20, 0xC0, 0x40}}
}};
void SaveBytes(const fs::path& path, const std::vector<uint8_t>& bytes)
{
    std::ofstream f(path, std::ios::binary);
    f.exceptions(std::ios::failbit | std::ios::badbit);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    f.close();
}
void Readback(const Pcsx2GsApi& api, GifPathFn gif, const fs::path& output, int scale, Report& report)
{
    std::vector<uint8_t> fifoEvidence, localEvidence;
    for (const auto& sample : kSamples)
    {
        const uint64_t pos = sample.x | (uint64_t(sample.y) << 16); // SSAX/SSAY
        Packet transfer;
        transfer.Ad(0x50, kReadBlit);
        transfer.Ad(0x51, pos);
        transfer.Ad(0x52, kReadSize);
        transfer.Ad(0x53, 1); // TRXDIR: local -> host, not a CPU upload/shadow
        transfer.Seal();
        Send(gif, 3, transfer);
        alignas(16) std::array<uint8_t, 128> fifo, local;
        fifo.fill(0xCD);
        local.fill(0xA5);
        api.read_fifo(fifo.data(), 2); // deliberately continue the same transfer in a second call
        api.read_fifo(fifo.data() + 32, 6);
        Require(api.read_local(local.data(), static_cast<uint32_t>(local.size()),
                              kReadBlit, pos, kReadSize) == local.size(), "read_local byte count mismatch");
        Require(fifo == local, "FIFO/read_local differ: " + std::string(sample.name));
        for (size_t i = 0; i < fifo.size(); i += 4)
            for (size_t c = 0; c < 3; ++c)
                Require(fifo[i + c] == sample.rgb[c], "GPU readback RGB mismatch: " + std::string(sample.name) +
                        " byte=" + std::to_string(i + c) + " actual=" + std::to_string(fifo[i + c]));
        // RGB is asserted exactly; alpha is retained and compared between APIs, not a display-opacity contract.
        report.Line("READBACK scale=" + std::to_string(scale) + " sample=" + sample.name +
                    " rgb=PASS fifo_qwc=2+6 bytes=128 alpha=" + std::to_string(fifo[3]) + " local_equal=PASS");
        fifoEvidence.insert(fifoEvidence.end(), fifo.begin(), fifo.end());
        localEvidence.insert(localEvidence.end(), local.begin(), local.end());
    }
    const std::wstring prefix = L"scale" + std::to_wstring(scale);
    SaveBytes(output / (prefix + L"-fifo.bin"), fifoEvidence);
    SaveBytes(output / (prefix + L"-local.bin"), localEvidence);
}
uint16_t U16(const std::vector<uint8_t>& b, size_t p)
{
    return static_cast<uint16_t>(b.at(p) | (uint16_t(b.at(p + 1)) << 8));
}
uint32_t U32(const std::vector<uint8_t>& b, size_t p)
{
    return U16(b, p) | (uint32_t(U16(b, p + 2)) << 16);
}
void CheckSnapshot(const fs::path& path, int scale, Report& report)
{
    // Bridge's BMP writer does not check fwrite/fclose; inspect its actual on-disk result as well as return code.
    const uint32_t width = kWidth * static_cast<uint32_t>(scale);
    const uint32_t height = kHeight * static_cast<uint32_t>(scale);
    const uint32_t stride = (width * 3 + 3) & ~3u;
    Require(fs::file_size(path) == 54ull + uint64_t(stride) * height, "Unexpected/truncated BMP size: " + PathText(path));
    std::ifstream f(path, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    std::vector<uint8_t> b(static_cast<size_t>(fs::file_size(path)));
    f.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
    Require(b[0] == 'B' && b[1] == 'M' && U32(b, 2) == b.size() && U32(b, 10) == 54 &&
            U32(b, 14) == 40 && U32(b, 18) == width && U32(b, 22) == height &&
            U16(b, 26) == 1 && U16(b, 28) == 24 && U32(b, 30) == 0,
            "BMP header/physical dimensions mismatch: " + PathText(path));
    // Interior pixels, safely away from filtered sprite edges. Check a 5x5 grid per colored region.
    for (const auto& sample : kSamples)
        for (uint32_t dy = 0; dy < 5; ++dy)
            for (uint32_t dx = 0; dx < 5; ++dx)
            {
                const uint32_t x = (sample.x + dx) * static_cast<uint32_t>(scale);
                const uint32_t y = (sample.y + dy) * static_cast<uint32_t>(scale);
                const size_t p = 54 + size_t(height - 1 - y) * stride + size_t(x) * 3;
                for (size_t c = 0; c < 3; ++c)
                {
                    const int difference = int(b.at(p + 2 - c)) - int(sample.rgb[c]); // bottom-up BGR
                    Require(difference >= -2 && difference <= 2,
                            "Snapshot RGB mismatch: " + std::string(sample.name) + " x=" + std::to_string(x) +
                            " y=" + std::to_string(y));
                }
            }
    report.Line("SNAPSHOT scale=" + std::to_string(scale) + " physical=" + std::to_string(width) + "x" +
                std::to_string(height) + " bytes=" + std::to_string(b.size()) + " rgb_grid=PASS path=" + PathText(path));
}
void Run(const Options& o, Report& report)
{
    report.Line("GS_BRIDGE_SMOKE synthetic C-ABI v4; game/HD acceptance=NOT_TESTED");
    report.Line("dll=" + PathText(o.dll));
    report.Line("resources=" + PathText(o.resources));
    report.Line("cache=" + PathText(o.cache));
    report.Line("output=" + PathText(o.output));
    report.Line("options=" + std::string(kOptions));
    Com com;
    Module module(o.dll);
    const fs::path loaded = module.LoadedPath();
    Require(fs::equivalent(loaded, o.dll), "Loaded module differs from --dll");
    report.Line("loaded=" + PathText(loaded));
    const auto getApi = module.Symbol<Pcsx2GsGetApiFn>("pcsx2gs_get_api");
    const auto gif = module.Symbol<GifPathFn>("pcsx2gs_gif_path");
    const Pcsx2GsApi* api = getApi(4u);
    Require(api && api->version == 4u, "pcsx2gs_get_api(4) failed/version mismatch");
#define CHECK_API(member) Require(api->member != nullptr, "Null API v4 member: " #member)
    CHECK_API(open); CHECK_API(close); CHECK_API(gif); CHECK_API(vsync); CHECK_API(reset);
    CHECK_API(read_fifo); CHECK_API(resize); CHECK_API(set_scale); CHECK_API(load_vram); CHECK_API(save_vram);
    CHECK_API(read_local); CHECK_API(set_osd); CHECK_API(snapshot); CHECK_API(set_menu); CHECK_API(menu_input);
#undef CHECK_API
    report.Line("API version=4 per_path_export=PASS all_table_members=PASS");
    Window window;
    window.Pump();
    RECT client{};
    CheckWin(GetClientRect(window.hwnd, &client) != 0, "GetClientRect");
    Require(client.right > 0 && client.bottom > 0, "Empty HWND client area");
    report.Line("WINDOW pid=" + std::to_string(GetCurrentProcessId()) +
                " hwnd=" + std::to_string(reinterpret_cast<uintptr_t>(window.hwnd)) +
                " physical_client=" + std::to_string(client.right) + "x" + std::to_string(client.bottom));
    const std::string resources = PathText(o.resources), cache = PathText(o.cache);
    const Pcsx2GsOpenParams params{window.hwnd, static_cast<uint32_t>(client.right),
        static_cast<uint32_t>(client.bottom), 1.0f, resources.c_str(), cache.c_str(), 0u, 1u, kOptions};
    Session session{api};
    Require(api->open(&params) != 0, "API open failed (DX11/resources/HWND)");
    session.opened = true;
    api->reset();
    api->set_osd(nullptr, 0, 0.0f, nullptr);
    api->set_menu(nullptr, nullptr);
    api->resize(params.width, params.height);
    const Pcsx2GsPrivRegs regs = DisplayRegs();
    for (int scale : {1, 2})
    {
        if (scale != 1) api->set_scale(static_cast<float>(scale));
        for (uint32_t frame = 0; frame < o.frames; ++frame)
        {
            window.Pump();
            Draw(gif);
            api->vsync(&regs);
            Sleep(16); // bounded frame COUNT, not a wall-clock acceptance race; vsync wait is disabled
        }
        report.Line("VSYNCS scale=" + std::to_string(scale) + " count=" + std::to_string(o.frames) +
                    " paths=3,2-partial,1,2-continuation");
        // FIFO FIRST, before snapshot/read_local could synchronize VRAM on our behalf.
        Readback(*api, gif, o.output, scale, report);
        const fs::path snapshot = o.output / (L"scale" + std::to_wstring(scale) + L".bmp");
        const std::string path = PathText(snapshot);
        Require(api->snapshot(path.c_str()) != 0, "API snapshot failed: " + path);
        CheckSnapshot(snapshot, scale, report);
    }
    window.Pump();
    session.Close();
    report.Line("RESULT PASS synthetic_gpu_c_abi=PASS scales=1,2 fifo=PASS read_local=PASS snapshots=PASS game=NOT_TESTED hd=NOT_TESTED");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 2 && std::wstring(argv[1]) == L"--help") { Usage(); return 0; }
    if (argc == 1) { Usage(); return 2; }
    std::unique_ptr<Report> report;
    try
    {
        const Options options = Parse(argc, argv);
        Prepare(options);
        report = std::make_unique<Report>(options.output / L"smoke-report.txt");
        Run(options, *report);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "RESULT FAIL %s\n", e.what());
        if (report)
        {
            try { report->Line("RESULT FAIL " + std::string(e.what())); }
            catch (...) {} // Preserve the original failure even if report storage has failed.
        }
        return 1;
    }
}
