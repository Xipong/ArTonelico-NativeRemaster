// Portable Win32 x64 entrypoint. No runtime SDK, WSL, registry or Steam dependency.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include "at1_player_settings.hpp"
#include "../upstream/runtime/host/presentation.hpp"
#include "at1_battle_text.hpp"
#include "at1_font_profiles.hpp"
#include "at1_dds_file.hpp"
#include "at1_resource_selection.hpp"

namespace port {
using W = std::wstring;
using Settings = std::map<W, W>;
struct DesktopDisplay {
    int width = 1920, height = 1080;
    bool fullscreen = false, steam_deck = false;
};
using Bytes = std::vector<unsigned char>;
namespace fs = std::filesystem;
constexpr size_t path_limit = 240; // shared runtime/GS are not long-path certified
#ifdef ARTONELICO_TEST_SOURCE_SHA256
// Compile-time synthetic fixture only. No production CLI/environment hash bypass.
constexpr const char *source_hash = ARTONELICO_TEST_SOURCE_SHA256;
#else
constexpr const char *source_hash = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
#endif
[[noreturn]] void fail(const std::string &s) { throw std::runtime_error(s); }
void require(bool ok, const std::string &s) { if (!ok) fail(s); }
std::string utf8(const W &s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    require(n > 0, "invalid UTF-16");
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
W wide(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    require(n > 0, "INI must be valid UTF-8 (optional UTF-8 BOM)");
    W out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n);
    return out;
}
std::string json(const std::string &s) {
    std::string out = "\"";
    const char *hex = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c < 32) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
        else out += char(c);
    }
    return out + '"';
}
std::string json(const W &s) { return json(utf8(s)); }
void output(const std::string &s, HANDLE target = GetStdHandle(STD_OUTPUT_HANDLE)) {
    if (!target || target == INVALID_HANDLE_VALUE) return;
    DWORD done = 0;
    WriteFile(target, s.data(), DWORD(s.size()), &done, nullptr);
}
W lower(W s) { for (auto &c : s) if (c >= L'A' && c <= L'Z') c += 32; return s; }
W absolute(const W &s, const W &base) {
    require(!s.empty() && s.find_first_of(L"\r\n\"<>|*?") == W::npos, "invalid/empty Windows path");
    require(s.rfind(L"\\\\.\\", 0) != 0 && s.rfind(L"\\\\?\\", 0) != 0, "device/extended paths unsupported");
    fs::path p(s);
    require(!p.has_root_name() || p.is_absolute(), "drive-relative paths are ambiguous");
    if (!p.is_absolute()) {
        require(!p.has_root_directory(), "root-relative path requires a drive");
        p = fs::path(base) / p;
    }
    W value = p.lexically_normal().wstring();
    DWORD n = GetFullPathNameW(value.c_str(), 0, nullptr, nullptr);
    require(n && n <= 32767, "Windows path overflow");
    W result(n, L'\0');
    DWORD got = GetFullPathNameW(value.c_str(), n, result.data(), nullptr);
    require(got && got < n, "cannot resolve path");
    result.resize(got);
    require(result.size() <= path_limit, "path overflow: portable runtime limit is 240 UTF-16 code units: " + utf8(result));
    // Forbid alternate data streams; only the drive separator may contain a colon.
    require(result.find(L':', result.size() > 1 && result[1] == L':' ? 2 : 0) == W::npos, "alternate data streams unsupported");
    return result;
}
W join(const W &base, const W &leaf) { return absolute(leaf, base); }
W executable_dir() {
    W p(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, p.data(), DWORD(p.size()));
    require(n && n < p.size(), "launcher executable path overflow");
    p.resize(n);
    return fs::path(p).parent_path().wstring();
}
bool file(const W &p) { auto a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
bool directory(const W &p) { auto a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
void no_reparse(const W &p) {
    fs::path at(p), root = at.root_path();
    require(at.is_absolute() && !root.empty(), "reparse guard requires an absolute path");
    if (at.root_name().wstring().rfind(L"\\\\", 0) == 0) {
        // std::filesystem treats only \\server as root_name; the share is part
        // of the canonical UNC volume root, not a writable path component.
        auto relative = at.relative_path();
        require(!relative.empty(), "UNC path requires a share");
        root /= *relative.begin();
    }
    if (!at.has_filename()) at = at.parent_path();
    // Wine/Proton implement drive roots (C:\\, Z:\\) as mappings/symlinks.
    // Trust only the canonical drive/share root; inspect EVERY component below
    // it, including existing parents of not-yet-created user-data paths.
    while (!at.empty() && at != root) {
        auto a = GetFileAttributesW(at.c_str());
        require(a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT), "user-data may not traverse symlinks/junctions: " + utf8(at.wstring()));
        fs::path parent = at.parent_path();
        if (parent == at) break;
        at = parent;
    }
}
bool within(const W &child, const W &parent) {
    W c = lower(fs::path(child).lexically_normal().wstring());
    W p = lower(fs::path(parent).lexically_normal().wstring());
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    return c == p || (c.size() > p.size() && c.compare(0, p.size(), p) == 0 && (c[p.size()] == L'\\' || c[p.size()] == L'/'));
}
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value) : h(value) {}
    ~Handle() { if (h != INVALID_HANDLE_VALUE && h) CloseHandle(h); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
};
struct Reader {
    Handle handle;
    uint64_t size = 0, bytes_read = 0;
    explicit Reader(const W &path) : handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {
        if (handle.h == INVALID_HANDLE_VALUE)
            fail("cannot open input read-only, Win32 " + std::to_string(GetLastError()) + ": " + utf8(path));
        BY_HANDLE_FILE_INFORMATION info{};
        require(GetFileType(handle.h) == FILE_TYPE_DISK && GetFileInformationByHandle(handle.h, &info) &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)),
                "cannot size input: expected a regular file without symlinks/junctions");
        size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    }
    void read_next(void *out, uint32_t count) {
        require(count <= size - bytes_read, "read extends past input bounds");
        DWORD done = 0;
        require(ReadFile(handle.h, out, count, &done, nullptr) && done == count, "short input read");
        bytes_read += done;
    }
};
std::string hash_boot_elf(Reader &reader) {
    require(reader.size >= 52 && reader.size <= 64u * 1024 * 1024, "boot.elf size outside supported bounds (52 bytes..64 MiB)");
    // The first chunk proves the ELF format and also feeds the digest. All
    // reads use this one locked handle in order, with no rewind or size-only
    // shortcut. A larger reusable buffer bounds round trips on UNC sources.
    constexpr uint32_t chunk_bytes = 1u << 20;
    uint32_t count = uint32_t(std::min<uint64_t>(chunk_bytes, reader.size));
    Bytes data(count);
    reader.read_next(data.data(), count);
    require(std::memcmp(data.data(), "\x7f" "ELF\x01\x01\x01", 7) == 0 && data[18] == 8 && data[19] == 0,
            "boot.elf is not a little-endian MIPS ELF32");
    struct CngHash {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        ~CngHash() {
            if (hash) BCryptDestroyHash(hash);
            if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        }
    } digest;
    require(BCryptOpenAlgorithmProvider(&digest.alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0, "CNG SHA256 unavailable");
    NTSTATUS status = BCryptCreateHash(digest.alg, &digest.hash, nullptr, 0, nullptr, 0, 0);
    require(status == 0, "CNG hash creation failed");
    for (;;) {
        status = BCryptHashData(digest.hash, data.data(), count, 0);
        if (status != 0 || reader.bytes_read == reader.size) break;
        count = uint32_t(std::min<uint64_t>(chunk_bytes, reader.size - reader.bytes_read));
        reader.read_next(data.data(), count);
    }
    unsigned char value[32]{};
    if (status == 0) status = BCryptFinishHash(digest.hash, value, 32, 0);
    require(status == 0, "CNG hashing failed");
    std::string out; const char *hex = "0123456789abcdef";
    for (auto c : value) { out += hex[c >> 4]; out += hex[c & 15]; }
    return out;
}
// Microsoft C/C++ argv quoting, including embedded quotes and terminal backslashes.
W quote(const W &s) {
    W out = L"\""; size_t slashes = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'\"') out.append(slashes * 2 + 1, L'\\');
        else out.append(slashes, L'\\');
        slashes = 0; out += c;
    }
    out.append(slashes * 2, L'\\'); return out + L'\"';
}
at1_player_settings::Settings narrow_settings(const Settings &values) {
    at1_player_settings::Settings result;
    for (const auto &[key,value] : values) result[utf8(key)] = utf8(value);
    return result;
}
Settings launcher_settings(const at1_player_settings::Settings &values, bool migrate_video = true) {
    Settings result;
    if (migrate_video) for (const auto &[key,value] : values) {
        if (at1_player_settings::retired_video_key(key))
            output("[player] Ignoring retired INI " + key + "=" + value +
                   "; native video uses render_percent (default 100%). Save PC settings to update player-settings.ini.\n",
                   GetStdHandle(STD_ERROR_HANDLE));
    }
    // Old defaults and player overlays could contain empty placeholders.
    // Ignore only those; never let a CLI override hide a retired source choice.
    for (const auto &[key,value] : migrate_video ? at1_player_settings::native_video_settings(values) : values) {
        if (key == "game_data") require(value.empty(), "game_data= in INI is retired; use --game-data DIR");
        else result[wide(key)] = wide(value);
    }
    return result;
}
void read_ini(Settings &settings, const W &path, bool required, bool migrate_video = true) {
    for (const auto &[key,value] : launcher_settings(at1_player_settings::read(fs::path(path),required),migrate_video)) settings[key]=value;
}
uint64_t decimal(const W &s, uint64_t lo, uint64_t hi, const char *name) {
    require(!s.empty(), std::string("invalid ") + name);
    uint64_t n = 0;
    for (wchar_t c : s) {
        require(c >= L'0' && c <= L'9', std::string("invalid ") + name);
        uint64_t digit = uint64_t(c - L'0');
        require(digit <= hi && n <= (hi - digit) / 10, std::string(name) + " outside supported range");
        n = n * 10 + digit;
    }
    require(n >= lo, std::string(name) + " outside supported range"); return n;
}
int number(const W &s, int lo, int hi, const char *name) { return int(decimal(s, uint64_t(lo), uint64_t(hi), name)); }
using MusicPackCheck = bool (*)(const fs::path &);
struct Diagnostics {
    W frames, snapshot, scene_capture, scene_audit, present_dir, frame_timing;
    W qa_original_music_cue, qa_midpoint_output, qa_motion_witness;
    uint64_t scene_audit_last = 0, qa_scene_replay = 0;
    int hitch_ms = 0;
    bool qa_clut_observe = false;
    std::vector<W> presses;
    std::set<uint64_t> present_frames;
    bool silent = false;
    bool qa_midpoint_present = false, qa_fmv_original = false;
    bool qa_title_original = false, qa_title_unclamped = false;
    bool qa_require_native_adx = false;
    bool no_limit = false;
    bool textures_override = false;
    bool music_pack_override = false;
    MusicPackCheck check_music_pack = nullptr;
};
uint64_t validate_source_range(const W &s, const char *option, unsigned minimum) {
    const auto comma = s.find(L',');
    require(comma != W::npos && comma > 0 && comma <= 20 && s.size() - comma - 1 <= 20,
            std::string("invalid ") + option + ": expected FIRST,LAST");
    const auto first = decimal(s.substr(0, comma), 1, UINT64_MAX, option);
    const auto last = decimal(s.substr(comma + 1), 1, UINT64_MAX, option);
    require(last >= first && last - first >= minimum - 1 && last - first < 4096,
            std::string(option) + " requires " + std::to_string(minimum) + "..4096 consecutive source frames");
    return last;
}
void validate_press(const W &s) {
    const char *format = "invalid --press: expected frame:button[+button][:frames]";
    auto colon = s.find(L':'); require(colon != W::npos, format);
    uint64_t frame = decimal(s.substr(0, colon), 0, UINT64_MAX, "--press frame");
    auto second = s.find(L':', colon + 1);
    uint64_t duration = second == W::npos ? 6 : decimal(s.substr(second + 1), 1, UINT32_MAX, "--press frames");
    require(frame <= UINT64_MAX - duration, "--press frame + duration overflow");
    W buttons = s.substr(colon + 1, second == W::npos ? W::npos : second - colon - 1);
    const std::set<W> names{L"select", L"l3", L"r3", L"start", L"up", L"right", L"down", L"left", L"l2", L"r2", L"l1", L"r1",
        L"triangle", L"circle", L"cross", L"square", L"lup", L"ldown", L"lleft", L"lright"};
    for (size_t at = 0;;) {
        auto plus = buttons.find(L'+', at);
        require(names.count(buttons.substr(at, plus == W::npos ? W::npos : plus - at)), format);
        if (plus == W::npos) break;
        at = plus + 1;
    }
}
struct Plan {
    W disc_layout, boot_elf, data, textures, runner, temp, card, logs, profile, command, snapshot, scene_capture;
    W present_dir, frame_timing, qa_midpoint_output;
    std::set<uint64_t> present_frames;
    std::vector<W> args;
    Settings environment;
    W language = L"japanese";
    bool widescreen = true, skip_opening = false;
    bool show_failure = false;
    int width = 1920, height = 1080, render_percent = 100, fullscreen = 0;
    int fps_limit = 60, interpolation_hz = 0; W cursor_scale = L"auto"; bool no_limit = false;
};
void motion_witness_targets(const Plan &p) {
    if (!p.environment.count(L"PS2_QA_MOTION_WITNESS")) return;
    no_reparse(p.data);
    require(directory(p.data), "--qa-motion-witness requires an existing --user-data directory");
    for (const auto *name:{L"motion-left.ppm",L"motion-middle.ppm",L"motion-right.ppm",L"motion-witness.json"}) {
        const auto target=join(p.data,name);
        const auto attr=GetFileAttributesW(target.c_str());
        require(attr==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND,
                "refusing to overwrite existing/inaccessible motion witness target");
    }
}
void snapshot_target(const Plan &p) {
    if (p.snapshot.empty()) return;
    require(p.snapshot != p.data && within(p.snapshot, p.data), "--snapshot must be inside user-data");
    no_reparse(p.snapshot);
    const W extension = L".ppm";
    require(fs::path(p.snapshot).extension() == extension && directory(fs::path(p.snapshot).parent_path().wstring()), "--snapshot requires " + utf8(extension) + " extension and an existing parent directory");
    auto attr = GetFileAttributesW(p.snapshot.c_str());
    require(attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND, "refusing to overwrite existing/inaccessible --snapshot target");
}
void frame_timing_target(const Plan &p) {
    if (p.frame_timing.empty()) return;
    require(p.frame_timing != p.data && within(p.frame_timing, p.data),
            "--frame-timing must be inside user-data");
    no_reparse(p.frame_timing);
    require(lower(fs::path(p.frame_timing).extension().wstring()) == L".txt" &&
            directory(fs::path(p.frame_timing).parent_path().wstring()),
            "--frame-timing requires .txt and an existing parent directory");
    const auto attr = GetFileAttributesW(p.frame_timing.c_str());
    require(attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
            "refusing to overwrite existing/inaccessible --frame-timing target");
}
void midpoint_target(const Plan &p) {
    if (p.qa_midpoint_output.empty()) return;
    require(p.qa_midpoint_output != p.data && within(p.qa_midpoint_output, p.data),
            "--qa-midpoint-output must be inside user-data");
    no_reparse(p.qa_midpoint_output);
    require(lower(fs::path(p.qa_midpoint_output).extension().wstring()) == L".ppm" &&
            directory(fs::path(p.qa_midpoint_output).parent_path().wstring()),
            "--qa-midpoint-output requires .ppm and an existing parent directory");
    const auto attr = GetFileAttributesW(p.qa_midpoint_output.c_str());
    require(attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
            "refusing to overwrite existing/inaccessible --qa-midpoint-output target");
}
void scene_capture_target(const Plan &p) {
    if(p.scene_capture.empty())return;
    require(p.scene_capture!=p.data && within(p.scene_capture,p.data), "--scene-capture must be inside user-data");
    no_reparse(p.scene_capture);
    require(fs::path(p.scene_capture).extension()==L".json" && directory(fs::path(p.scene_capture).parent_path().wstring()), "--scene-capture requires .json and an existing parent directory");
    const auto attr=GetFileAttributesW(p.scene_capture.c_str());
    require(attr==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND, "refusing to overwrite existing/inaccessible --scene-capture target");
}
void present_capture_targets(const Plan &p) {
    if (p.present_frames.empty()) return;
    require(within(p.present_dir, p.data), "--present-dir must be inside user-data");
    no_reparse(p.present_dir);
    require(directory(p.present_dir), "--present-dir must be an existing directory");
    for (uint64_t frame : p.present_frames) {
        W serial = std::to_wstring(frame);
        if (serial.size() < 5) serial.insert(0, 5 - serial.size(), L'0');
        const auto target = join(p.present_dir, L"present_" + serial + L".ppm");
        require(p.snapshot.empty() || lower(p.snapshot) != lower(target),
                "--snapshot and presented capture must use distinct targets");
        const auto attr = GetFileAttributesW(target.c_str());
        require(attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND,
                "refusing to overwrite existing/inaccessible presented frame: " + utf8(target));
    }
}
DesktopDisplay desktop_display() {
    wchar_t deck[2]{};
    if (GetEnvironmentVariableW(L"SteamDeck", deck, 2) == 1 && deck[0] == L'1')
        return {1280, 800, true, true};
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) ||
        !mode.dmPelsWidth || mode.dmPelsWidth > INT32_MAX ||
        !mode.dmPelsHeight || mode.dmPelsHeight > INT32_MAX)
        return {};
    return {static_cast<int>(mode.dmPelsWidth), static_cast<int>(mode.dmPelsHeight), true, false};
}

W installed_wall_textures(const W &root, const W &player_data) {
    // Auto-discovery is limited to three Q38 texture keys, not specific artwork.
    // Use the renderer's bounded DDS intake; validating the header and extent
    // does not load or hash the image payload.
    constexpr std::array walls{
        L"94267fbc865d69a-2d95cb0f088b0fa7-0000221b.dds",
        L"30436e07a974b473-2d95cb0f088b0fa7-0000221b.dds",
        L"25bded2d9a186ef0-2d95cb0f088b0fa7-00002213.dds",
    };
    try {
        const W pack = join(root, L"Q38-Wall-Textures");
        const W replacements = join(pack, L"replacements");
        const W manifest = join(pack, L"manifest.json");
        if (within(pack, player_data) || within(player_data, pack) ||
            replacements.find_first_of(L";\r\n") != W::npos) return {};
        no_reparse(replacements);
        no_reparse(manifest);
        if (!directory(replacements) || !file(manifest)) return {};
        std::size_t files = 0;
        for (const auto &entry : fs::directory_iterator(fs::path(replacements))) {
            const auto name = entry.path().filename().wstring();
            if (++files > walls.size() || std::find(walls.begin(), walls.end(), name) == walls.end())
                return {};
        }
        if (files != walls.size()) return {};
        for (auto wall : walls) {
            const W path = join(replacements, wall);
            no_reparse(path);
            std::uint64_t header_bytes = 0;
            const at1::dds::File input(fs::path(path), header_bytes);
        }
        return replacements;
    } catch (const std::exception &) {
        return {}; // optional content never prevents ordinary stock boot
    }
}

W installed_music_pack(const W &root, const W &player_data, MusicPackCheck check) {
    try {
        const W pack = join(root, L"music-pack");
        const W manifest = join(pack, L"manifest.txt");
        if (within(pack, player_data) || within(player_data, pack)) return {};
        no_reparse(manifest);
        if (file(manifest) && check(fs::path(manifest))) return manifest;
    } catch (const std::exception &) {
        // A missing or unreadable optional pack leaves the original soundtrack.
    }
    return {};
}

Plan plan(const W &root, Settings settings, const Diagnostics &diagnostics) {
    Plan p;
    p.profile = settings.count(L"profile") ? settings.at(L"profile") : L"auto";
    p.language = settings.count(L"language") ? settings[L"language"] : L"japanese";
    require(p.language == L"japanese" || p.language == L"ru-opening", "language must be japanese or ru-opening");
    std::optional<at1::resource_selection::Pack> sources;
    if (settings.count(L"resource_pack") && !settings[L"resource_pack"].empty()) {
        const auto manifest=join(root,settings[L"resource_pack"]);
        no_reparse(manifest);
        sources=at1::resource_selection::Pack::load(fs::path(manifest));
        sources->apply_settings(settings);
    }
    if (p.language == L"ru-opening" && !sources) {
        // Opt-in uses only the bundled packages, relative to this executable.
        // Never replace an advanced user's custom paths or presentation mode.
        for (const auto &[key, bundled] : Settings{{L"text_package", L"localization/ru-opening/opening.at1ru"},
                                                  {L"ui_text_package", L"localization/ru-opening/basic-ui.at1ui"}}) {
            require(!settings.count(key) || settings[key].empty() || lower(join(root, settings[key])) == lower(join(root, bundled)),
                    "language=ru-opening conflicts with custom " + utf8(key) + "; use language=japanese for explicit packages");
            settings[key] = bundled;
        }
        for (const auto &[key, value] : Settings{{L"text_mode", L"present"}, {L"text_proportional", L"1"}}) {
            require(!settings.count(key) || settings[key].empty() || settings[key] == value,
                    "language=ru-opening requires " + utf8(key) + "=" + utf8(value) + "; use language=japanese for advanced text settings");
            settings[key] = value;
        }
    }
    require(!settings.count(L"renderer") && !settings.count(L"scale"),
            "renderer and scale were removed; use native render_percent");
    if (settings.count(L"widescreen")) p.widescreen = number(settings[L"widescreen"], 0, 1, "widescreen") != 0;
    if (settings.count(L"skip_opening")) p.skip_opening = number(settings[L"skip_opening"], 0, 1, "skip_opening") != 0;
    bool steam_deck = p.profile == L"steam-deck";
    if (p.profile == L"auto") {
        const auto mode = desktop_display();
        p.width = mode.width;
        p.height = mode.height;
        p.fullscreen = mode.fullscreen;
        steam_deck = mode.steam_deck;
    } else if (steam_deck) { p.width = 1280; p.height = 800; p.fullscreen = 1; }
    else if (p.profile == L"desktop-qhd") { p.width = 2560; p.height = 1440; }
    else if (p.profile == L"desktop-4k") { p.width = 3840; p.height = 2160; }
    else require(p.profile == L"desktop-fhd" || p.profile == L"custom", "unknown profile (auto, steam-deck, desktop-fhd, desktop-qhd, desktop-4k, custom)");
    if (p.profile == L"custom") {
        require(settings.count(L"width") && settings.count(L"height"), "custom requires width and height");
        p.width = number(settings[L"width"], 1, INT32_MAX, "width");
        p.height = number(settings[L"height"], 1, INT32_MAX, "height");
    } else require(!settings.count(L"width") && !settings.count(L"height"), "width/height require profile=custom");
    p.render_percent = settings.count(L"render_percent")
        ? at1_player_settings::parse_render_percent(std::wstring_view(settings[L"render_percent"])) : at1_player_settings::default_render_percent;
    require(p.render_percent!=0,"render_percent must be 50, 75, 100, 125, 150 or 200");
    if (settings.count(L"fullscreen")) p.fullscreen = number(settings[L"fullscreen"], 0, 1, "fullscreen");
    const W game_data = join(root, settings.count(L"game_data") ? settings.at(L"game_data") : L"game-data");
    no_reparse(game_data);
    require(directory(game_data), "game-data must be an existing directory (boot.elf + disc.at1layout)");
    p.boot_elf = join(game_data, L"boot.elf");
    p.disc_layout = join(game_data, L"disc.at1layout");
    no_reparse(p.boot_elf); no_reparse(p.disc_layout);
    require(file(p.boot_elf) && file(p.disc_layout), "incomplete game-data: boot.elf and disc.at1layout required");
    if (settings.count(L"fps_limit")) p.fps_limit = number(settings[L"fps_limit"], 0, INT32_MAX, "fps_limit");
    if (const auto setting = settings.find(L"interpolation_hz"); setting != settings.end())
        p.interpolation_hz = at1_player_settings::parse_interpolation_hz(utf8(setting->second));
    if (settings.count(L"cursor_scale")) p.cursor_scale = settings[L"cursor_scale"];
    require(p.cursor_scale == L"auto" || p.cursor_scale == L"100" || p.cursor_scale == L"150" || p.cursor_scale == L"200", "cursor_scale must be auto, 100, 150 or 200");
    p.no_limit = settings.count(L"no_limit") && number(settings[L"no_limit"], 0, 1, "no_limit") != 0;
    p.no_limit = p.no_limit || diagnostics.no_limit;
    p.data = join(root, settings.count(L"user_data") ? settings[L"user_data"] : L"user-data");
    p.runner = join(root, L"ArTonelico.exe");
    p.card = join(p.data, L"card.ps2"); p.logs = join(p.data, L"logs"); p.temp = join(p.data, L"tmp");
    no_reparse(p.data); no_reparse(p.card); no_reparse(p.temp); no_reparse(p.logs);
    require(!within(game_data, p.data) && !within(p.data, game_data), "game-data and user-data must not overlap");
    if (settings.count(L"textures") && !settings[L"textures"].empty()) {
        p.textures = join(root, settings[L"textures"]);
        require(directory(p.textures) && p.textures.find_first_of(L";\r\n") == W::npos, "textures must be an existing directory without option delimiters; do not rename its region");
        require(!within(p.textures, p.data) && !within(p.data, p.textures), "textures and user-data must not overlap");
    }
    p.environment = {{L"PS2_NO_LIMIT", p.no_limit ? L"1" : L"0"},
        {L"PS2_WINDOW_TITLE", L"Ar tonelico"}, {L"PS2_PRESENT_FPS", std::to_wstring(p.fps_limit)}, {L"PS2_CURSOR_SCALE", p.cursor_scale},
        {L"PS2_WINDOW_WIDTH", std::to_wstring(p.width)}, {L"PS2_WINDOW_HEIGHT", std::to_wstring(p.height)},
        {L"PS2_FULLSCREEN", std::to_wstring(p.fullscreen)},
        {L"TEMP", p.temp}, {L"TMP", p.temp},
        {L"PS2_PLAYER_SETTINGS", join(p.data,L"player-settings.ini")}};
    p.environment[L"PS2_PLAYER_LANGUAGE"] = p.language;

    const W walls = settings.count(L"wall_textures") ? settings[L"wall_textures"] : L"original";
    require(walls == L"original" || walls == L"installed", "wall_textures must be original or installed");
    if (p.textures.empty() && !diagnostics.textures_override && !sources) {
        const W installed = installed_wall_textures(root, p.data);
        if (!installed.empty()) {
            p.environment[L"PS2_PLAYER_WALL_TEXTURES"] = walls;
            if (walls == L"installed") p.textures = installed;
        }
    }
    const auto bundled_ru_file = [&](const W &relative) {
        try {
            const auto path = join(root, relative);
            no_reparse(path);
            return file(path) && !within(path, p.data);
        } catch (const std::exception &) {
            return false;
        }
    };
    std::optional<at1::font_profiles::Catalog> font_catalog;
    const auto selected_font = [&]() -> const at1::font_profiles::Profile & {
        if (!font_catalog) {
            no_reparse(join(root, wide(at1::font_profiles::relative_path)));
            font_catalog = at1::font_profiles::load(fs::path(root));
        }
        const auto it = settings.find(L"text_font_profile");
        const auto *font = it == settings.end() ? font_catalog->find({}) :
            it->second.empty() ? nullptr : font_catalog->find(utf8(it->second));
        require(font != nullptr, "unknown text_font_profile (see assets/fonts/profiles.json)");
        return *font;
    };
    if (bundled_ru_file(L"localization/ru-opening/opening.at1ru") &&
        bundled_ru_file(L"localization/ru-opening/basic-ui.at1ui")) {
        // Availability is advisory; only an explicit native text request fails
        // on a bad/missing font catalog. Japanese uses the original glyphs.
        try {
            if (bundled_ru_file(wide(selected_font().file)))
                p.environment[L"PS2_PLAYER_RU_AVAILABLE"] = L"1";
        } catch (const std::exception &) {}
    }
    p.environment[L"PS2_RENDER_PERCENT"] = std::to_wstring(p.render_percent);
    // Audio output policy: fixed PCM16/stereo48k pipeline, no codec/engine swap.
    // Direct preserves accepted host sample pairs and disables only host notices.
    const W audio_mode=settings.count(L"audio_mode")?settings[L"audio_mode"]:L"adaptive";
    require(audio_mode==L"adaptive"||audio_mode==L"direct", "audio_mode must be adaptive or direct");
    p.environment[L"PS2_AUDIO_STRETCH"]=audio_mode==L"direct"?L"0":L"1";
    p.environment[L"PS2_NO_BEEP"]=audio_mode==L"direct"?L"1":L"0";
    for(const auto &[key,value]:at1_player_settings::audio_environment(settings))p.environment[key]=value;
    const auto presentation=at1_player_settings::presentation_environment(settings);
    p.environment.insert(presentation.begin(),presentation.end());
    // A configured pack overrides defaults. The environment never selects it.
    // The runtime owns manifest/WAV validation; this plan only protects paths.
    if (settings.count(L"music_pack")) {
        p.environment[L"AT1_LOSSLESS_MUSIC"] = L"";
        if (!settings[L"music_pack"].empty()) {
            const W manifest = join(root, settings[L"music_pack"]);
            no_reparse(manifest);
            require(file(manifest), "music_pack must be an existing accessible manifest file");
            const W pack_dir = fs::path(manifest).parent_path().wstring();
            require(!within(pack_dir, p.data) && !within(p.data, pack_dir),
                    "music_pack directory and user-data must not overlap");
            p.environment[L"AT1_LOSSLESS_MUSIC"] = manifest;
        }
    }
    const W soundtrack = settings.count(L"soundtrack") ? settings[L"soundtrack"] : L"original";
    require(soundtrack == L"original" || soundtrack == L"installed", "soundtrack must be original or installed");
    if (diagnostics.check_music_pack && !diagnostics.music_pack_override &&
        (!settings.count(L"resource_pack") || settings[L"resource_pack"].empty()) &&
        (!settings.count(L"music_pack") || settings[L"music_pack"].empty())) {
        const W manifest = installed_music_pack(root, p.data, diagnostics.check_music_pack);
        if (!manifest.empty()) {
            p.environment[L"PS2_PLAYER_SOUNDTRACK"] = soundtrack;
            p.environment[L"AT1_LOSSLESS_MUSIC"] = soundtrack == L"installed" ? manifest : L"";
        }
    }
    if (!p.textures.empty()) p.environment[L"PS2_NATIVE_TEXTURES"] = p.textures;
    // Bitmap localization is independent of optional external HD and is never
    // inferred from custom text packages. The actual source ELF is still checked
    // by CheckedSource before any child is created; inherited PS2_* are removed.
    if (p.language == L"ru-opening" && !sources) {
        const W locale = join(root, L"localization/ru-opening/textures");
        no_reparse(locale);
        if (GetFileAttributesW(locale.c_str()) != INVALID_FILE_ATTRIBUTES) {
            require(directory(locale), "bundled texture locale root must be a directory");
            require(!within(locale, p.data) && !within(p.data, locale), "texture locale and user-data must not overlap");
            p.environment[L"PS2_AT1_TEXTURE_LOCALE_ROOT"] = locale;
        }
    }
    // Native headings are opt-in with the Russian locale, independently of the
    // dialogue font. An older PLAYER without this optional catalog keeps sprites.
    const bool labels_explicit = settings.count(L"native_labels_package") && !settings[L"native_labels_package"].empty();
    require(!labels_explicit || sources || (p.language == L"ru-opening"),
            "native_labels_package requires language=ru-opening");
    if (labels_explicit || (p.language == L"ru-opening" && !sources)) {
        const W labels = join(root, labels_explicit ? settings[L"native_labels_package"] : L"localization/ru-opening/menu.at1labels");
        no_reparse(labels);
        const DWORD attributes = GetFileAttributesW(labels.c_str());
        const DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        if (labels_explicit || attributes != INVALID_FILE_ATTRIBUTES ||
            (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)) {
            require(file(labels), "native_labels_package must be an existing accessible file");
            require(!within(labels, p.data), "native_labels_package must be outside user-data");
            p.environment[L"PS2_AT1_NATIVE_LABELS"] = labels;
        }
    }
    const auto &battle_text=settings[L"battle_text"];
    const bool explicit_battle_text=!battle_text.empty() && battle_text!=L"off";
    const bool localized_native=p.language==L"ru-opening" || bool(sources);
    require(!explicit_battle_text || localized_native,"battle_text requires language=ru-opening");
    bool battle_text_active=false;
    if(localized_native && battle_text!=L"off") {
        const W captions=join(root,explicit_battle_text?battle_text:L"localization/ru-opening/battle.at1text");
        no_reparse(captions);
        const DWORD attributes=GetFileAttributesW(captions.c_str());
        const DWORD error=attributes==INVALID_FILE_ATTRIBUTES?GetLastError():ERROR_SUCCESS;
        if(explicit_battle_text || (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)) {
            require(file(captions),"battle_text must be an existing accessible UTF-8 file");
            require(!within(captions,p.data),"battle_text must be outside user-data");
            require(p.environment.count(L"PS2_AT1_NATIVE_LABELS")!=0,"battle_text requires the native caption catalog (menu.at1labels)");
            const auto words=at1::battle_text::load(fs::path(captions));
            p.environment[L"PS2_AT1_BATTLE_TEXT"]=captions;
            battle_text_active=true;
            if(std::any_of(words.headings.begin(),words.headings.end(),[](const auto &text){return !text.empty();}))
                p.environment[L"PS2_AT1_NATIVE_BATTLE_HEADINGS"]=L"1";
            if(std::any_of(words.stats.begin(),words.stats.end(),[](const auto &text){return !text.empty();}))
                p.environment[L"PS2_AT1_NATIVE_BATTLE_STATS"]=L"1";
        }
    }
    // Explicit group values override the installed text table's defaults.
    for (const auto &[key, env] : Settings{{L"native_battle_names", L"PS2_AT1_NATIVE_BATTLE_NAMES"},
                                         {L"native_battle_commands", L"PS2_AT1_NATIVE_BATTLE_COMMANDS"}}) {
        const bool enabled = settings.count(key) ? number(settings[key], 0, 1, utf8(key).c_str()) != 0 : battle_text_active;
        if (!enabled) continue;
        require(sources || p.language == L"ru-opening",
                utf8(key) + " requires language=ru-opening or resource_pack");
        require(p.environment.count(L"PS2_AT1_NATIVE_LABELS") != 0,
                utf8(key) + " requires an existing native caption catalog (menu.at1labels or --native-labels-package)");
        p.environment[env] = L"1";
    }
    bool text_enabled = settings.count(L"text_package") && !settings[L"text_package"].empty();
    const auto &edits_setting=settings[L"text_edits"];
    const bool explicit_edits=!edits_setting.empty() && edits_setting!=L"off";
    if (!text_enabled) {
        for (auto key : {L"ui_text_package", L"text_mode", L"text_font_profile", L"text_proportional"})
            require(!settings.count(key) || settings[key].empty(), "text option requires text_package: " + utf8(key));
        require(!explicit_edits,"text_edits requires text_package");
    } else {
        require(settings.count(L"text_mode") && (settings[L"text_mode"] == L"present" || settings[L"text_mode"] == L"observe"), "text_mode must explicitly be present or observe");
        W package = join(root, settings[L"text_package"]);
        no_reparse(package);
        require(file(package), "text_package must be an existing file");
        require(!within(package, p.data), "text_package must be outside user-data");
        if(explicit_edits || (!sources && p.language==L"ru-opening" && edits_setting!=L"off")) {
            const W edits=join(root,explicit_edits?edits_setting:L"localization/ru-opening/opening.at1text");
            no_reparse(edits);
            const DWORD attributes=GetFileAttributesW(edits.c_str());
            const DWORD error=attributes==INVALID_FILE_ATTRIBUTES?GetLastError():ERROR_SUCCESS;
            if(explicit_edits || (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)) {
                require(file(edits),"text_edits must be an existing accessible UTF-8 file");
                require(!within(edits,p.data),"text_edits must be outside user-data");
                p.environment[L"PS2_AT1_TEXT_EDITS"]=edits;
            }
        }
        if (settings.count(L"ui_text_package") && !settings[L"ui_text_package"].empty()) {
            W ui = join(root, settings[L"ui_text_package"]);
            no_reparse(ui);
            require(file(ui), "ui_text_package must be an existing file");
            require(!within(ui, p.data), "ui_text_package must be outside user-data");
            p.environment[L"PS2_AT1_UI_PACKAGE"] = ui;
        }
        const auto &profile = selected_font();
        W font = join(root, wide(profile.file));
        no_reparse(font);
        require(file(font), "bundled text font missing: " + utf8(font));
        require(!within(font, p.data), "bundled text font must be outside user-data");
        W proportional = settings.count(L"text_proportional") ? settings[L"text_proportional"] : L"1";
        require(proportional == L"0" || proportional == L"1", "text_proportional must be exactly 0 or 1");
        p.environment.insert({{L"PS2_AT1_TEXT_PACKAGE", package},
            {L"PS2_AT1_TEXT_MODE", settings[L"text_mode"]}, {L"PS2_AT1_TEXT_FONT_PROFILE", wide(profile.id)},
            {L"PS2_AT1_TEXT_FONT", font}, {L"PS2_AT1_TEXT_PROPORTIONAL", proportional}});
    }
    if (sources) {
        // One complete source snapshot: omitted/original entries explicitly
        // clear inherited and bundled choices. Decoders validate their own data.
        for (const auto &[key,value] : sources->environment()) {
            if (!value.empty()) {
                const auto path=join(root,wide(value));
                no_reparse(path);
                require(!within(path,p.data) && !within(p.data,path), "resource source and user-data must not overlap");
            }
            p.environment[wide(key)]=wide(value);
        }
    }
    // An explicit manifest owns both original and replacement choices. A
    // standalone pack picker cannot change either one on the next launch.
    p.environment[L"PS2_PLAYER_MANIFEST_OWNS_PACKS"] = sources ? L"1" : L"0";
    p.args = {p.runner, p.boot_elf, L"--disc", p.disc_layout, L"--window", L"--memcard", p.card, L"--game-dir", p.data, L"--no-record"};
    p.environment[L"PS2_PC_DEFAULT_CARD"] = L"1";
    if (p.widescreen) p.args.push_back(L"--widescreen");
    if (p.skip_opening) p.args.push_back(L"--skip-title-opening");
    if (!diagnostics.frames.empty()) { p.args.push_back(L"--frames"); p.args.push_back(diagnostics.frames); }
    if (!diagnostics.qa_motion_witness.empty()) {
        require(p.interpolation_hz != 0, "--qa-motion-witness requires enabled --interpolation-hz");
        p.environment[L"PS2_QA_MOTION_WITNESS"]=diagnostics.qa_motion_witness;
        motion_witness_targets(p);
    }
    for (auto &press : diagnostics.presses) { p.args.push_back(L"--press"); p.args.push_back(press); }
    if (!diagnostics.snapshot.empty()) {
        p.snapshot = join(root, diagnostics.snapshot); snapshot_target(p);
        p.environment[L"PS2_NATIVE_SNAPSHOT"] = p.snapshot;
    }
    if(!diagnostics.scene_capture.empty()) {
        p.scene_capture=join(root,diagnostics.scene_capture);scene_capture_target(p);
        p.environment[L"PS2_SCENE_CAPTURE"]=p.scene_capture;
    }
    if (!diagnostics.frame_timing.empty()) {
        p.frame_timing = join(root, diagnostics.frame_timing);
        frame_timing_target(p);
        p.environment[L"PS2_FRAME_LOG"] = p.frame_timing;
        if (diagnostics.hitch_ms)
            p.environment[L"PS2_HITCH_LOG"] = std::to_wstring(diagnostics.hitch_ms);
        if (diagnostics.qa_clut_observe)
            p.environment[L"PS2_CLUT_OBSERVE_REUSE"] = L"1";
    }
    if (diagnostics.qa_scene_replay)
        p.environment[L"PS2_GPU_REPLAY_VERIFY"] = std::to_wstring(diagnostics.qa_scene_replay);
    if (diagnostics.qa_midpoint_present) p.environment[L"PS2_GPU_MIDPOINT_PRESENT"] = L"1";
    if (diagnostics.qa_fmv_original) p.environment[L"PS2_AT1_FMV_MODE"] = L"original";
    const auto gpu_backend = settings.find(L"gpu_backend");
    if (gpu_backend != settings.end()) {
        const auto &value = gpu_backend->second;
        require(value == L"auto" || value == L"dx12" || value == L"vulkan", "--gpu-backend must be auto, dx12 or vulkan");
        if (value != L"auto") p.environment[L"PS2_GPU_BACKEND"] = value;
    }
    if (diagnostics.qa_title_original || diagnostics.qa_title_unclamped)
        p.environment[L"PS2_AT1_TITLE_ORIGINAL"] = diagnostics.qa_title_unclamped ? L"unclamped" : L"1";
    if (!diagnostics.qa_midpoint_output.empty()) {
        p.qa_midpoint_output = join(root, diagnostics.qa_midpoint_output);
        midpoint_target(p);
        p.environment[L"PS2_GPU_MIDPOINT_OUTPUT"] = p.qa_midpoint_output;
    }
    if (!diagnostics.qa_original_music_cue.empty()) {
        auto pack = p.environment.find(L"AT1_LOSSLESS_MUSIC");
        require(pack == p.environment.end() || pack->second.empty(),
                "--qa-original-music-cue requires the original soundtrack");
        p.environment[L"PS2_AT1_QA_ORIGINAL_MUSIC_CUE"] = diagnostics.qa_original_music_cue;
        if (diagnostics.qa_require_native_adx)
            p.environment[L"PS2_AT1_QA_REQUIRE_NATIVE_ADX"] = L"1";
    }
    if (!diagnostics.scene_audit.empty()) p.environment[L"PS2_GPU_SCENE_AUDIT"] = diagnostics.scene_audit;
    if (!diagnostics.present_frames.empty()) {
        p.present_dir = join(root, diagnostics.present_dir);
        p.present_frames = diagnostics.present_frames;
        present_capture_targets(p);
        W frames;
        for (uint64_t frame : p.present_frames) {
            if (!frames.empty()) frames += L',';
            frames += std::to_wstring(frame);
        }
        p.environment[L"PS2_PRESENT_CAPTURE_DIR"] = p.present_dir;
        p.environment[L"PS2_PRESENT_CAPTURE_FRAMES"] = std::move(frames);
    }
    if (diagnostics.silent) p.environment[L"SDL_AUDIODRIVER"] = L"dummy";
    for (const auto &arg : p.args) { if (!p.command.empty()) p.command += L' '; p.command += quote(arg); }
    require(p.command.size() < 32767, "command-line overflow");
    return p;
}
void payload(const Plan &p) {
    require(file(p.runner), "payload missing: ArTonelico.exe alongside launcher");
}
struct CheckedSource {
    Reader boot, layout;
    std::string hash;
    explicit CheckedSource(const Plan &p) : boot(p.boot_elf), layout(p.disc_layout), hash(hash_boot_elf(boot)) {
        require(hash == source_hash, "source-mismatch: boot.elf ELF_SHA256=" + hash + "; required " + source_hash);
        constexpr char expected[] = "AT1LAY01\n";
        char prefix[sizeof(expected) - 1];
        constexpr char invalid_magic[] = "disc.at1layout must begin with an AT1LAY01 line";
        require(layout.size >= sizeof(prefix), invalid_magic);
        layout.read_next(prefix, sizeof(prefix));
        require(std::memcmp(prefix, expected, sizeof(prefix)) == 0, invalid_magic);
        // The runtime owns full layout and component admission.
    }
};
std::string source_json(const Plan &p, const CheckedSource &s) {
    return "\"source_kind\":\"game-data\",\"boot2\":\"SLPS_256.04\",\"boot_elf\":" + json(p.boot_elf) + ",\"disc_layout\":" + json(p.disc_layout) +
        ",\"elf_sha256\":" + json(s.hash) + ",\"elf_bytes\":" + std::to_string(s.boot.size) + ",\"bytes_read\":" + std::to_string(s.boot.bytes_read);
}
std::string plan_json(const Plan &p, const CheckedSource &s) {
    std::string out = "{\"ok\":true,\"launched\":false," + source_json(p, s) + ",\"profile\":" + json(p.profile) +
        ",\"renderer\":" + json(std::string("native")) + ",\"language\":" + json(p.language) + ",\"aspect\":" + json(std::string(p.widescreen ? "auto (follows drawable)" : "4:3 (bars; original geometry)")) + ",\"cwd\":" + json(p.data) + ",\"user_data\":" + json(p.data) + ",\"command_line\":" + json(p.command) + ",\"argv\":[";
    bool first = true;
    for (auto &a : p.args) { if (!first) out += ','; first = false; out += json(a); }
    out += "],\"interpolation_hz\":" + std::to_string(p.interpolation_hz) + ",\"environment\":{"; first = true;
    for (auto &[key, value] : p.environment) { if (!first) out += ','; first = false; out += json(key) + ':' + json(value); }
    return out + "},\"sanitized_environment\":\"inherited PS2_*, DOD_*, SDL_AUDIODRIVER, SDL_VIDEODRIVER, AT1_LOSSLESS_MUSIC, WSLENV, WSL_INTEROP removed; other environment (including Steam Input) preserved\",\"writes\":\"launch only: user-data/card.ps2, logs, tmp and runtime game-dir files; validation/dry-run create nothing\"}\n";
}
bool replaced_environment(const W &key) {
    const auto name = lower(key);
    return name.starts_with(L"ps2_") || name.starts_with(L"dod_") || name == L"sdl_audiodriver" ||
           name == L"sdl_videodriver" || name == L"at1_lossless_music" || name == L"wslenv" || name == L"wsl_interop";
}
Settings current_environment() {
    // Windows names are case-insensitive. Preserve Steam/controller entries.
    wchar_t *block = GetEnvironmentStringsW();
    require(block, "cannot read environment");
    struct Block { wchar_t *value; ~Block() { FreeEnvironmentStringsW(value); } } guard{block};
    Settings values;
    for (const wchar_t *at = block; *at; at += wcslen(at) + 1) {
        const W item(at);
        const auto eq = item.find(L'=', item.front() == L'=' ? 1 : 0);
        if (eq != W::npos) values[lower(item.substr(0, eq))] = item.substr(eq + 1);
    }
    return values;
}
void mkdir_owned(const W &path) {
    no_reparse(path); std::error_code ec; fs::create_directories(fs::path(path), ec);
    require(!ec && directory(path), "cannot create user-data directory: " + utf8(path));
}
using GameMain = int (*)(int, char **);
struct EmbeddedCompletion {
    HANDLE caller_output;
    const W &logpath;
    bool show_failure = false;
    bool sent = false;

    void publish(int code, const char *detail = nullptr) {
        if (sent) return;
        sent = true;
        if (caller_output && caller_output != INVALID_HANDLE_VALUE)
            output("{\"ok\":" + std::string(code == 0 ? "true" : "false") +
                   ",\"launched\":true,\"source_kind\":\"game-data\",\"child_exit_code\":" +
                   std::to_string(static_cast<DWORD>(code)) + ",\"log\":" + json(logpath) + "}\n", caller_output);
        // Explorer normally supplies no stdout. Report failed startup and game
        // exits on the window thread, including the path that ends with _Exit.
        if (show_failure && code != 0) {
            W message = L"Ar tonelico stopped with an error.";
            if (detail && *detail) message += L"\n\n" + wide(detail);
            message += L"\n\nExit code: " + std::to_wstring(static_cast<DWORD>(code)) +
                       L"\nDetails were saved to:\n" + logpath;
            MessageBoxW(nullptr, message.c_str(), L"Ar tonelico", MB_OK | MB_ICONERROR);
        }
    }
};
static thread_local EmbeddedCompletion *active_completion = nullptr;

void complete_embedded_window(int code) noexcept {
    // The threaded window path ends the process with _Exit after draining its log.
    // It must report to the caller before the CRT and handle scope are left behind.
    try {
        if (active_completion) active_completion->publish(code);
    } catch (...) {
        // A diagnostic allocation failure must preserve the game's exit status.
    }
}

int invoke_game(const std::vector<W> &args, GameMain run_game) {
    std::vector<std::string> utf8_args;
    utf8_args.reserve(args.size());
    for (const auto &arg : args) utf8_args.push_back(utf8(arg));
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (auto &arg : utf8_args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    return run_game(static_cast<int>(args.size()), argv.data());
}
void bind_stdio(std::FILE *stream, HANDLE handle, const wchar_t *mode, const int access) {
    if (_fileno(stream) < 0)
        require(_wfreopen(L"NUL", mode, stream) != nullptr, "cannot initialize game stdio");
    HANDLE copy = INVALID_HANDLE_VALUE;
    require(DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy, 0, FALSE,
                           DUPLICATE_SAME_ACCESS) != 0, "cannot duplicate game stdio handle");
    Handle owner(copy);
    const int fd = _open_osfhandle(reinterpret_cast<std::intptr_t>(owner.h), access | _O_BINARY);
    require(fd >= 0, "cannot open game stdio descriptor");
    owner.h = INVALID_HANDLE_VALUE;  // The CRT now owns the duplicate.
    struct Descriptor { int value; ~Descriptor() { _close(value); } } source{fd};
    require(_dup2(fd, _fileno(stream)) == 0, "cannot bind game stdio descriptor");
}
DWORD launch_embedded(const Plan &p, GameMain run_game) {
    scene_capture_target(p);
    midpoint_target(p);
    frame_timing_target(p);
    snapshot_target(p);
    present_capture_targets(p);
    for (const auto &path : {p.data, p.logs, p.temp}) mkdir_owned(path);
    Handle lock(CreateFileW(join(p.data, L"launcher.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(lock.h != INVALID_HANDLE_VALUE, "user-data already in use or not writable");
    motion_witness_targets(p);
    const auto logpath = join(p.logs, L"launcher-" + std::to_wstring(GetCurrentProcessId()) +
                              L"-" + std::to_wstring(GetTickCount64()) + L".log");
    Handle log(CreateFileW(logpath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(log.h != INVALID_HANDLE_VALUE, "cannot create user-data log");
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    require(input.h != INVALID_HANDLE_VALUE, "cannot open game standard input");

    const auto inherited = current_environment();
    for (const auto &entry : inherited) {
        if (replaced_environment(entry.first))
            require(_wputenv_s(entry.first.c_str(), L"") == 0, "cannot clear inherited game environment");
    }
    for (const auto &[key, value] : p.environment)
        require(_wputenv_s(key.c_str(), value.c_str()) == 0, "cannot install game environment: " + utf8(key));
    require(SetCurrentDirectoryW(p.data.c_str()) != 0, "cannot enter the user-data directory");

    // _dup2 can close the native handle behind an inherited CRT stream.
    // Preserve duplicates for both direct returns and the window's final shutdown.
    struct StandardHandle {
        DWORD key;
        Handle saved;
        static HANDLE copy(DWORD std_key) {
            const HANDLE source = GetStdHandle(std_key);
            if (!source || source == INVALID_HANDLE_VALUE) return nullptr;
            HANDLE duplicate = INVALID_HANDLE_VALUE;
            require(DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &duplicate, 0,
                                    FALSE, DUPLICATE_SAME_ACCESS) != 0, "cannot preserve caller stdio");
            return duplicate;
        }
        explicit StandardHandle(DWORD std_key) : key(std_key), saved(copy(std_key)) {}
        ~StandardHandle() {
            if (SetStdHandle(key, saved.h)) saved.h = INVALID_HANDLE_VALUE;
        }
    } caller_input(STD_INPUT_HANDLE), caller_output(STD_OUTPUT_HANDLE), caller_error(STD_ERROR_HANDLE);
    bind_stdio(stdin, input.h, L"rb", _O_RDONLY);
    bind_stdio(stdout, log.h, L"wb", _O_WRONLY);
    bind_stdio(stderr, log.h, L"wb", _O_WRONLY);
    require(SetStdHandle(STD_INPUT_HANDLE, input.h) && SetStdHandle(STD_OUTPUT_HANDLE, log.h) &&
            SetStdHandle(STD_ERROR_HANDLE, log.h), "cannot attach game log handles");

    EmbeddedCompletion completion{caller_output.saved.h, logpath, p.show_failure};
    struct RegisterCompletion {
        explicit RegisterCompletion(EmbeddedCompletion &value) { active_completion = &value; }
        ~RegisterCompletion() { active_completion = nullptr; }
    } registration(completion);
    int result = 0;
    try {
        host_presentation::set_interpolation_hz(p.interpolation_hz);
        result = invoke_game(p.args, run_game);
    } catch (const std::exception &error) {
        // A synchronous SDL/GPU/data failure must keep the already-created log
        // and reach the same completion as a nonzero runtime return.
        std::fprintf(stderr, "[player] %s\n", error.what());
        std::fflush(nullptr);
        completion.publish(2, error.what());
        return 2;
    }
    std::fflush(nullptr);
    completion.publish(result);
    return static_cast<DWORD>(result);
}

// The player reads the same canonical overlay as the in-game System menu.
struct PlayerStore {
    W root, anchor, selected;
    bool location_enabled;
    Settings saved;
    PlayerStore(const W &base, const Settings &defaults, const Settings &cli) : root(base), location_enabled(!cli.count(L"user_data")) {
        W initial = cli.count(L"user_data") ? cli.at(L"user_data") : defaults.count(L"user_data") ? defaults.at(L"user_data") : L"user-data";
        anchor = selected = join(root, initial); no_reparse(anchor);
        if (location_enabled) {
            // Location records accept only user_data, never legacy video keys.
            Settings location; const W path = join(anchor, L"player-location.ini"); no_reparse(path); read_ini(location, path, false, false);
            require(location.empty() || (location.size() == 1 && location.count(L"user_data") && !location.at(L"user_data").empty()), "invalid player location record");
            if (!location.empty()) selected = join(root, location.at(L"user_data"));
        }
        no_reparse(selected);
        const W path = join(selected, L"player-settings.ini"); saved = launcher_settings(at1_player_settings::read_player(fs::path(path)));
    }
    Settings merge(Settings defaults, const Settings &cli) const {
        auto apply = [&](const Settings &layer) {
            if (layer.count(L"profile") && layer.at(L"profile") != L"custom") for (auto k : {L"width", L"height"}) defaults.erase(k);
            for (const auto &[key, value] : layer) defaults[key] = value;
        };
        defaults[L"user_data"] = selected; apply(saved); apply(cli);
        return defaults;
    }

};
const char *help = "ArTonelico (Windows x64 native player)\n"
    "No arguments: normal game; PC settings via original System menu. F1: runtime debug menu.\n"
    "--game-data DIR : boot.elf + disc.at1layout (default: game-data beside the launcher)\n"
    "--textures PATH --user-data PATH --config PATH\n"
    "--audio-device NAME : exact unique name from ArTonelico.exe --list-audio-devices; empty = system default\n"
    "--background-audio play|mute : default play; mute only final output while unfocused\n"
    "--audio-buffer 256|512|1024|2048 : requested output frames on next launch; default 1024\n"
    "--master-volume 0..100 : final output volume, preserves original BGM/SE balance\n"
    "--audio-mode adaptive|direct : default adaptive; direct disables host time-stretch and notice tones, not game effects\n"
    "--resource-pack FILE : one source manifest for text, DDS and music; omitted sources use original data\n"
    "--music-pack FILE : optional lossless manifest; separate read-only pack directory; unsupported tracks use original audio\n"
    "--cursor-scale auto|100|150|200 --fps-limit 0..2147483647 (maximum output FPS, default 60; 0 unlimited)\n"
    "--interpolation-hz 0 (off), 120, 144, 165, 200, 240 : one-run PC Settings override.\n"
    "--profile auto|desktop-fhd|desktop-qhd|desktop-4k|steam-deck|custom\n"
    "--no-hd : use original artwork for this run, overriding optional walls and INI textures; Russian bitmap UI stays enabled\n"
    "--no-limit : remove the overall speed limiter for this run; may accelerate gameplay/audio, NOT visual-only FPS interpolation\n"
    "--widescreen 0|1 (original 4:3 or follow drawable) --skip-opening 0|1 (title opening only)\n"
    "--width 1..2147483647 --height 1..2147483647 (custom only) --fullscreen 0|1\n"
    "--render-percent 50|75|100|125|150|200 (default 100; exact output raster)\n"
    "--present-mode auto|fifo|mailbox|immediate|relaxed --frame-latency 0..8 (0=auto); native only\n"
    "--gpu-backend auto|dx12|vulkan : select the native graphics API for this run\n"
    "--language japanese|ru-opening (default japanese; ru-opening uses bundled opening + basic UI)\n"
    "--text-edits FILE|off : ru-opening reads localization/ru-opening/opening.at1text by default\n"
    "Advanced native text: --text-package FILE --text-mode present|observe [--ui-text-package FILE]\n"
    "--text-font-profile ID (see assets/fonts/profiles.json) --text-proportional 0|1 (default 1)\n"
    "--native-labels-package FILE : optional editable heading catalog; ru-opening only; bundled menu.at1labels used when present\n"
    "--battle-text FILE|off : native ru-opening reads localization/ru-opening/battle.at1text by default\n"
    "--native-battle-names 0|1 --native-battle-commands 0|1 : override battle text table defaults\n"
    "Optional diagnostics: --frames 1..18446744073709551615 --press frame:button[+button][:frames] (repeatable)\n"
    "--scene-capture PATH : opt-in scene evidence .json inside user-data; NO interpolation; no overwrite\n"
    "--scene-audit FIRST,LAST : log sealed PC or GS route for up to 4096 source frames\n"
    "--qa-motion-witness FIRST,LAST : one shown native interior + endpoints (before window HUD); --frames, motion and an explicit existing --user-data directory required\n"
    "--qa-scene-replay VBLANK : isolated GPU replay; requires --scene-capture, --no-hd and a later --frames stop\n"
    "--qa-midpoint-present : experimental isolated midpoint on one eligible scheduled repeat\n"
    "--qa-midpoint-output PATH : optional isolated replay comparison .ppm inside user-data\n"
    "--qa-original-music-cue MEMBER : attribute original PCM and record controls for one STREAM.AFS cue\n"
    "--qa-require-native-adx MEMBER : reject the scalar ADX decoder for one fresh original music cue\n"
    "--frame-timing PATH : per-refresh timing to a new .txt inside user-data; requires --frames\n"
    "--hitch-ms 40..1000 : log the source of long stalls in a bounded --frame-timing run\n"
    "--qa-clut-observe : count palette reuse opportunities without skipping loads; requires --hitch-ms\n"
    "--qa-fmv-original : use original FMV strips for comparison; requires --frames 1..36000\n"
    "--snapshot PATH : new .ppm inside user-data, existing parent; no overwrite\n"
    "--present-frame FRAME --present-dir DIR : capture actual native presented frames; repeat up to 64 distinct frames within --frames\n"
    "                          Existing user-data directory; output present_00001.ppm etc. when the requested frame is presented\n"
    "--silent : dummy audio, requires --frames; pacing stays enabled\n"
    "--validate : check boot.elf SHA256 and disc.at1layout magic; no windows, writes or game\n"
    "--dry-run  : validate source + required runtime payload; print JSON plan; no windows, writes or game\n"
    "Relative paths are based on this EXE, never the caller cwd. INI: UTF-8 [launcher].\n"
    "Japanese retail by default; ru-opening is a partial translation, not a full Russian game. Deck/Proton not hardware-tested.\n";
#ifndef ARTONELICO_LAUNCHER_NO_MAIN
DWORD main(const std::vector<W> &args, GameMain run_game, MusicPackCheck check_music_pack) {
    Settings cli; Diagnostics diagnostics; bool validate = false, dry = false, show_help = false, no_hd = false;
    W root = executable_dir(), config;
    std::set<W> seen;
    const Settings keys{{L"--game-data", L"game_data"}, {L"--cursor-scale", L"cursor_scale"}, {L"--fps-limit", L"fps_limit"}, {L"--interpolation-hz", L"interpolation_hz"}, {L"--present-mode", L"present_mode"}, {L"--frame-latency", L"frame_latency"},
        {L"--gpu-backend", L"gpu_backend"},
        {L"--textures", L"textures"}, {L"--music-pack", L"music_pack"}, {L"--resource-pack", L"resource_pack"}, {L"--master-volume", L"master_volume"}, {L"--audio-mode", L"audio_mode"}, {L"--audio-device", L"audio_device"}, {L"--background-audio", L"background_audio"}, {L"--audio-buffer", L"audio_buffer"}, {L"--profile", L"profile"},
        {L"--user-data", L"user_data"}, {L"--width", L"width"}, {L"--height", L"height"}, {L"--render-percent", L"render_percent"}, {L"--fullscreen", L"fullscreen"},
        {L"--language", L"language"}, {L"--text-package", L"text_package"}, {L"--ui-text-package", L"ui_text_package"}, {L"--text-edits", L"text_edits"}, {L"--text-mode", L"text_mode"},
        {L"--text-font-profile", L"text_font_profile"}, {L"--text-proportional", L"text_proportional"}, {L"--native-labels-package", L"native_labels_package"},
        {L"--native-battle-names", L"native_battle_names"}, {L"--native-battle-commands", L"native_battle_commands"}, {L"--battle-text", L"battle_text"},
        {L"--widescreen", L"widescreen"}, {L"--skip-opening", L"skip_opening"}};
    for (size_t i = 1; i < args.size(); ++i) {
        W arg = args[i];
        require(arg == L"--press" || arg == L"--present-frame" || seen.insert(arg).second,
                "duplicate argument: " + utf8(arg));
        if (arg == L"--validate") validate = true;
        else if (arg == L"--iso") fail("--iso is retired; use game-data beside the launcher or --game-data DIR");
        else if (arg == L"--dry-run") dry = true;
        else if (arg == L"--help") show_help = true;
        else if (arg == L"--frontend") fail("--frontend was removed; open System > PC settings in the game");
        else if (arg == L"--no-hd") no_hd = true;
        else if (arg == L"--silent") diagnostics.silent = true;
        else if (arg == L"--qa-midpoint-present") diagnostics.qa_midpoint_present = true;
        else if (arg == L"--qa-fmv-original") diagnostics.qa_fmv_original = true;
        else if (arg == L"--qa-title-original") diagnostics.qa_title_original = true;
        else if (arg == L"--qa-title-unclamped") diagnostics.qa_title_unclamped = true;
        else if (arg == L"--qa-clut-observe") diagnostics.qa_clut_observe = true;
        else if (arg == L"--no-limit") diagnostics.no_limit = true;
        else if (arg == L"--frames" || arg == L"--press" || arg == L"--snapshot" || arg == L"--scene-capture" || arg == L"--scene-audit" ||
                 arg == L"--present-frame" || arg == L"--present-dir" || arg == L"--frame-timing" || arg == L"--hitch-ms" ||
                 arg == L"--qa-original-music-cue" || arg == L"--qa-require-native-adx" || arg == L"--qa-scene-replay" ||
                 arg == L"--qa-midpoint-output" || arg == L"--qa-motion-witness") {
            require(i + 1 < args.size(), "missing value: " + utf8(arg));
            W value = args[++i];
            if (arg == L"--frames") { decimal(value, 1, UINT64_MAX, "--frames"); diagnostics.frames = value; }
            else if (arg == L"--press") { validate_press(value); diagnostics.presses.push_back(value); }
            else if (arg == L"--hitch-ms") diagnostics.hitch_ms = number(value, 40, 1000, "--hitch-ms");
            else if (arg == L"--qa-scene-replay")
                diagnostics.qa_scene_replay = decimal(value, 2, 999999999999999999ull, "--qa-scene-replay");
            else if (arg == L"--qa-original-music-cue" || arg == L"--qa-require-native-adx") {
                require(diagnostics.qa_original_music_cue.empty(), "select only one music cue QA mode");
                diagnostics.qa_require_native_adx = arg == L"--qa-require-native-adx";
                diagnostics.qa_original_music_cue = std::to_wstring(decimal(value, 0, INT32_MAX,
                    diagnostics.qa_require_native_adx ? "--qa-require-native-adx" : "--qa-original-music-cue"));
            } else if (arg == L"--scene-audit") {
                diagnostics.scene_audit_last = validate_source_range(value,"--scene-audit",1);
                diagnostics.scene_audit = value;
            } else if (arg == L"--qa-motion-witness") {
                require(validate_source_range(value,"--qa-motion-witness",2)>0,"invalid --qa-motion-witness");
                diagnostics.qa_motion_witness=value;
            } else if (arg == L"--present-frame") {
                require(diagnostics.present_frames.size() < 64, "--present-frame supports up to 64 distinct frames");
                require(diagnostics.present_frames.insert(decimal(value, 1, UINT64_MAX, "--present-frame")).second,
                        "duplicate --present-frame");
            } else {
                require(!value.empty(), "invalid " + utf8(arg) + " path");
                if (arg == L"--scene-capture") diagnostics.scene_capture = value;
                else if (arg == L"--present-dir") diagnostics.present_dir = value;
                else if (arg == L"--frame-timing") diagnostics.frame_timing = value;
                else if (arg == L"--qa-midpoint-output") diagnostics.qa_midpoint_output = value;
                else diagnostics.snapshot = value;
            }
        }
        else {
            require((keys.count(arg) || arg == L"--config") && i + 1 < args.size(), "unknown argument or missing value: " + utf8(arg));
            W value = args[++i];
            if (arg == L"--config") config = join(root, value);
            else cli[keys.at(arg)] = value;
        }
    }
    require(!(dry && validate), "choose either --validate or --dry-run");
    require(!no_hd || !cli.count(L"textures"), "--no-hd conflicts with --textures");
    if (!diagnostics.qa_motion_witness.empty()) {
        require(cli.count(L"user_data") && !cli.at(L"user_data").empty() && !diagnostics.frames.empty(),
                "--qa-motion-witness requires --frames and explicit existing --user-data");
        require(validate_source_range(diagnostics.qa_motion_witness,"--qa-motion-witness",2) <=
                decimal(diagnostics.frames,1,UINT64_MAX,"--frames"),"--qa-motion-witness must be within --frames");
        require(diagnostics.present_frames.empty() && diagnostics.snapshot.empty() && diagnostics.frame_timing.empty() &&
                !diagnostics.qa_scene_replay && diagnostics.scene_capture.empty(),
                "--qa-motion-witness is separate from timing, replay and original-frame captures");
    }
    require(diagnostics.qa_midpoint_output.empty() || diagnostics.qa_scene_replay,
            "--qa-midpoint-output requires --qa-scene-replay");
    require(!diagnostics.qa_midpoint_present || diagnostics.qa_scene_replay,
            "--qa-midpoint-present requires --qa-scene-replay");
    if (diagnostics.qa_scene_replay) {
        require(!diagnostics.scene_capture.empty() && no_hd && !diagnostics.frames.empty(),
                "--qa-scene-replay requires --scene-capture, --no-hd and --frames");
        require(diagnostics.qa_scene_replay < decimal(diagnostics.frames, 1, UINT64_MAX, "--frames"),
                "--qa-scene-replay needs a later --frames stop");
        require(diagnostics.present_frames.empty() && diagnostics.snapshot.empty(),
                "--qa-scene-replay must run separately from live raster and present captures");
    }
    if (!diagnostics.frame_timing.empty()) {
        require(!diagnostics.frames.empty(), "--frame-timing requires --frames");
        require(diagnostics.present_frames.empty() && diagnostics.snapshot.empty() &&
                diagnostics.scene_capture.empty() && diagnostics.scene_audit.empty(),
                "--frame-timing must run separately from image and scene captures");
    }
    require(!diagnostics.qa_clut_observe || diagnostics.hitch_ms, "--qa-clut-observe requires --hitch-ms");
    if (diagnostics.hitch_ms) {
        require(!diagnostics.frame_timing.empty(), "--hitch-ms requires --frame-timing");
        decimal(diagnostics.frames, 2, 36000, "--frames for --hitch-ms");
    }
    require(!diagnostics.silent || !diagnostics.frames.empty(), "--silent requires --frames");
    if (diagnostics.qa_fmv_original) {
        require(!diagnostics.frames.empty(), "movie QA mode requires --frames");
        decimal(diagnostics.frames, 1, 36000, "--frames for movie QA mode");
    }
    if (diagnostics.qa_title_original || diagnostics.qa_title_unclamped) {
        require(!(diagnostics.qa_title_original && diagnostics.qa_title_unclamped), "select only one title QA mode");
        require(!diagnostics.frames.empty(), "title QA mode requires --frames");
        decimal(diagnostics.frames, 1, 36000, "--frames for title QA mode");
        require(!diagnostics.qa_title_unclamped || !diagnostics.present_frames.empty(),
                "--qa-title-unclamped requires --present-frame");
    }
    require(diagnostics.present_dir.empty() == diagnostics.present_frames.empty(),
            "--present-frame and --present-dir must be used together");
    if (!diagnostics.present_frames.empty()) {
        require(!diagnostics.frames.empty(), "--present-frame requires --frames");
        require(*diagnostics.present_frames.rbegin() <= decimal(diagnostics.frames, 1, UINT64_MAX, "--frames"),
                "--present-frame must be within --frames");
    }
    if (diagnostics.scene_audit_last && !diagnostics.frames.empty())
        require(diagnostics.scene_audit_last <= decimal(diagnostics.frames, 1, UINT64_MAX, "--frames"),
                "--scene-audit must be within --frames");
    if (show_help) { output(help); return 0; }
    Settings defaults; read_ini(defaults, config.empty() ? join(root, L"config/launcher-defaults.ini") : config, !config.empty());
    PlayerStore store(root, defaults, cli);
    Settings settings = store.merge(defaults, cli);
    if (settings.count(L"resource_pack") && !settings[L"resource_pack"].empty()) {
        require(!no_hd, "--no-hd conflicts with resource_pack; select textures original in the pack");
        for (const auto *key : {L"textures",L"music_pack",L"text_package",L"ui_text_package",L"text_edits",
                               L"battle_text",L"native_labels_package",L"native_battle_names",L"native_battle_commands"})
            require(!cli.count(key), "resource_pack owns resource choices; edit the manifest or clear --resource-pack: " + utf8(key));
    }
    if (no_hd) settings[L"textures"] = L"";
    diagnostics.textures_override = no_hd || cli.count(L"textures");
    diagnostics.check_music_pack = check_music_pack;
    diagnostics.music_pack_override = cli.count(L"music_pack");
    Plan p = plan(root, settings, diagnostics);
    p.show_failure = args.size() == 1;
    CheckedSource checked(p);
    if (validate) { output("{\"ok\":true,\"launched\":false,\"mode\":\"validate\"," + source_json(p, checked) + "}\n"); return 0; }
    payload(p);
    if (dry) { output(plan_json(p, checked)); return 0; }
    return launch_embedded(p, run_game);
}

int embedded_start(GameMain run_game, MusicPackCheck check_music_pack) {
    bool show_startup_error = false;
    try {
        int argc = 0;
        wchar_t **wide_argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        require(wide_argv != nullptr, "cannot decode command line");
        const std::vector<W> args(wide_argv, wide_argv + argc);
        LocalFree(wide_argv);
        show_startup_error = args.size() == 1;
        if (args.size() >= 2 && (args[1] == L"--list-audio-devices" || args[1] == L"--check-music-pack" ||
                                args[1] == L"--check-music-pack-deep"))
            return invoke_game(args, run_game);
        return static_cast<int>(main(args, run_game, check_music_pack));
    } catch (const std::exception &error) {
        output("{\"ok\":false,\"launched\":false,\"error\":" + json(std::string(error.what())) + "}\n");
        if (show_startup_error)
            MessageBoxW(nullptr, wide(error.what()).c_str(), L"Ar tonelico", MB_OK | MB_ICONERROR);
        return 2;
    }
}
#endif
} // namespace port
