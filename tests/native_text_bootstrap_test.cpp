// Bootstrap contract only: real bootstrap, fake open-disc boundary and core API.
// No game, guest state, font installation, source extraction or runtime writes.
#include "at1_text_bootstrap.hpp"
#include "at1_text_source.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace ps2::at1_text;
constexpr std::array<std::uint8_t, 7> supported_elf{0x7f, 'E', 'L', 'F', 1, 2, 3};
ps2::disc::Entry entry{37, 1'360'000'123, false};
std::uint64_t disc_sectors = 2'000'000;
bool opened = true, native_data = false, missing = false, fail_read = false, fail_core = false;
bool fail_ui = false, fail_name = false, ui_ready = false;
int searches = 0, reads = 0, scans = 0, supports_calls = 0, source_calls = 0, file_calls = 0;
int ui_calls = 0, ui_file_calls = 0;
int name_calls = 0, name_file_calls = 0;
std::vector<std::string> stages;
const std::uint8_t *actual_elf = nullptr;
std::filesystem::path expected_font;
Mode expected_mode = Mode::present;
bool expected_proportional = true, serif = false;

void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
}
void setting(const char *key, const std::string &value) {
    check(ps2::os::set_env(key, value), std::string("cannot set ") + key);
}
std::uint8_t source_byte(std::uint64_t offset) {
    return static_cast<std::uint8_t>((offset * 29 + offset / 251 + 17) & 255);
}
void check_common(const std::filesystem::path &package, Mode mode, const NativeFontConfig &font) {
    check(package == ps2::os::path("/fixture/перевод/opening.at1ru"), "package path changed");
    check(mode == expected_mode, "mode changed");
    check(font.proportional == expected_proportional, "proportional flag changed");
    check(font.registration == FontRegistration::memory_private, "font registration changed");
    check(font.face == (serif ? "PT Serif Caption" : "Rounded Mplus 1c Medium"), "font face changed");
    check(font.weight == (serif ? 400 : 500) && font.em == (serif ? 22 : 20) &&
          font.baseline == (serif ? 20 : 19), "font metrics changed");
    if (!expected_font.empty()) check(font.file == expected_font, "font override changed");
    else {
        // Compare against the harness executable, not cwd or the game/ISO directory.
        const auto executable = std::filesystem::read_symlink("/proc/self/exe").parent_path();
        check(font.file == executable / (serif ? "assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf"
                                               : "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf"),
              "bundled font not resolved beside executable");
    }
}
void check_ui_profile(const std::filesystem::path &package, Mode mode, const NativeFontConfig &font) {
    check(package == ps2::os::path("/fixture/перевод/basic-ui.at1ui"), "UI/name package path changed");
    // Validate every font/profile field against the same expectations as Core.
    check_common(ps2::os::path("/fixture/перевод/opening.at1ru"), mode, font);
}
}

namespace ps2::disc {
bool is_open() { return opened; }
bool is_native_data() { return native_data; }
std::uint64_t sector_count() { return disc_sectors; }
std::optional<Entry> find(const std::string &path) {
    ++searches;
    check(path == "RPK.BIN", "wrong ISO source path");
    return missing ? std::nullopt : std::optional<Entry>{entry};
}
void read_native_file(const Entry &file, std::uint64_t at, void *out, std::size_t n) {
    check(native_data && file.component == 1 && n && n <= (1u << 20), "bad named file request");
    check(at <= file.size && n <= file.size - at, "named read exceeds RPK");
    ++reads;
    if (fail_read) throw std::runtime_error("fixture core: RPK source read failed");
    for (std::size_t i = 0; i < n; ++i) static_cast<std::uint8_t *>(out)[i] = source_byte(at + i);
}
void scan_native_file(const Entry &file, std::span<std::uint8_t> buffer, const ScanSink &sink) {
    check(native_data && file.component == 1 && !buffer.empty() && bool(sink), "bad named file scan");
    ++scans;
    for (std::uint64_t at = 0; at < file.size;) {
        const auto n = std::size_t(std::min<std::uint64_t>(buffer.size(), file.size - at));
        read_native_file(file, at, buffer.data(), n);
        sink(std::span<const std::uint8_t>(buffer).first(n)); at += n;
    }
}
bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    check(!native_data, "installed RPK fell back to a sector read");
    ++reads;
    check(opened && !missing && !entry.directory, "read without valid open RPK");
    check(count && count <= 64, "unbounded or empty disc read");
    const auto end = std::uint64_t{sector} + count;
    const auto entry_end = std::uint64_t{entry.sector} + (std::uint64_t{entry.size} + kSector - 1) / kSector;
    check(sector >= entry.sector && end <= entry_end && end <= disc_sectors, "read beyond RPK/disc extent");
    if (fail_read) return false;
    auto *bytes = static_cast<std::uint8_t *>(out);
    const auto offset = (std::uint64_t{sector} - entry.sector) * kSector;
    for (std::uint64_t i = 0; i < std::uint64_t{count} * kSector; ++i)
        bytes[i] = offset + i < entry.size ? source_byte(offset + i) : 0xe7; // physical sector padding
    return true;
}
}

namespace ps2::at1_text {
bool supports_elf(std::span<const std::uint8_t> elf) {
    ++supports_calls;
    return std::equal(elf.begin(), elf.end(), supported_elf.begin(), supported_elf.end());
}
bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               const SourceReader &rpk, Mode mode, const NativeFontConfig &font, std::string &error,
               const std::filesystem::path &edits) {
    check(edits.empty(), "unexpected editable input");
    ++source_calls;
    stages.push_back("core");
    check_common(package, mode, font);
    check(elf.data() == actual_elf && std::equal(elf.begin(), elf.end(), supported_elf.begin(), supported_elf.end()),
          "not the actual supplied boot ELF span");
    check(rpk.size == entry.size && bool(rpk.read), "wrong RPK source length/reader");
    if (fail_core) { error = "fixture core: binding mismatch"; return false; }
    if (fail_read) {
        std::array<std::uint8_t, 1> byte{};
        if (native_data) { rpk.scan(byte, [](auto) {}); check(false, "named scan failure ignored"); }
        check(!rpk.read(0, byte), "disc read failure ignored");
        error = "fixture core: RPK source read failed";
        return false;
    }
    check(bool(rpk.scan) == native_data, "full scan attached to wrong source kind");
    if (native_data) {
        std::array<std::uint8_t, 65536> scratch{};
        std::uint64_t seen = 0;
        rpk.scan(scratch, [&](std::span<const std::uint8_t> chunk) {
            check(!chunk.empty() && chunk.size() <= scratch.size() && chunk.size() <= rpk.size - seen,
                  "incorrect native scan chunk");
            for (std::size_t i = 0; i < chunk.size(); ++i)
                check(chunk[i] == source_byte(seen + i), "native scan byte order changed");
            seen += chunk.size();
        });
        check(seen == rpk.size && scans == 1, "native scan incomplete or repeated");
    }
    auto range = [&](std::uint64_t offset, std::size_t count) {
        std::vector<std::uint8_t> guarded(count + 2, 0xa5);
        check(rpk.read(offset, std::span(guarded).subspan(1, count)), "valid RPK range refused");
        check(guarded.front() == 0xa5 && guarded.back() == 0xa5, "RPK range buffer overrun");
        for (std::size_t i = 0; i < count; ++i)
            check(guarded[i + 1] == source_byte(offset + i), "RPK byte mismatch or sector-padding leak");
    };
    range(0, 0);
    range(rpk.size, 0);
    range(0, std::min<std::uint64_t>(rpk.size, 65536));
    range(1, 1);
    if (rpk.size > 500000) {
        range(2047, 4099); // unaligned head, complete sectors and unaligned tail
        range(123, 400001); // more than one bounded multi-sector call
        range(4096, 262144);
    }
    range(rpk.size - 1, 1);
    range(rpk.size - std::min<std::uint64_t>(rpk.size, 123), std::min<std::uint64_t>(rpk.size, 123));
    const auto before = reads;
    std::array<std::uint8_t, 2> sentinel{0xa5, 0xa5};
    check(!rpk.read(rpk.size, sentinel), "past-EOF range accepted");
    check(!rpk.read(rpk.size - 1, sentinel), "straddling EOF accepted");
    check(!rpk.read(rpk.size + 1, {}), "past-EOF empty range accepted");
    check(!rpk.read(std::numeric_limits<std::uint64_t>::max(), sentinel), "overflow offset accepted");
    check(reads == before && sentinel[0] == 0xa5 && sentinel[1] == 0xa5, "invalid range caused I/O or buffer write");
    return true;
}
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               const std::filesystem::path &rpk, Mode mode, const NativeFontConfig &font, std::string &,
               const std::filesystem::path &edits) {
    check(edits.empty(), "unexpected editable input");
    ++file_calls;
    stages.push_back("core");
    check_common(package, mode, font);
    check(elf == "/fixture/SLPS_256.04" && rpk == "/fixture/source/RPK.BIN", "legacy source paths changed");
    return true;
}
}

namespace ps2::at1_ui_text {
bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    ++ui_calls; stages.push_back("ui"); check_ui_profile(package, mode, font);
    check(elf.data() == actual_elf && elf.size() == supported_elf.size(), "UI not using actual ISO ELF span");
    check(source_calls == 1 && !file_calls && !fail_core && !fail_read, "UI before accepted core");
    if (fail_ui) { error = "fixture UI: package missing"; return false; }
    ui_ready = true; error.clear(); return true;
}
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    ++ui_file_calls; stages.push_back("ui"); check_ui_profile(package, mode, font);
    check(elf == "/fixture/SLPS_256.04" && file_calls == 1 && !source_calls, "UI legacy source/order");
    if (fail_ui) { error = "fixture UI: package missing"; return false; }
    ui_ready = true; error.clear(); return true;
}
}
namespace ps2::at1_name_text {
bool configure(const std::filesystem::path &package, std::span<const std::uint8_t> elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    ++name_calls; stages.push_back("names"); check_ui_profile(package, mode, font);
    check(ui_ready && ui_calls == 1 && !ui_file_calls, "names before accepted ISO UI");
    check(elf.data() == actual_elf && elf.size() == supported_elf.size(), "names not using actual ISO ELF span");
    if (fail_name) { error = "fixture names: required name missing"; return false; }
    error.clear(); return true;
}
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    ++name_file_calls; stages.push_back("names"); check_ui_profile(package, mode, font);
    check(ui_ready && ui_file_calls == 1 && !ui_calls, "names before accepted file UI");
    check(elf == "/fixture/SLPS_256.04", "names legacy ELF path changed");
    if (fail_name) { error = "fixture names: required name missing"; return false; }
    error.clear(); return true;
}
}
int main(int argc, char **argv) {
    try {
        check(argc == 2, "one case name required");
        const std::string name = argv[1];
        for (const auto *key : {"PS2_AT1_UI_PACKAGE", "PS2_AT1_TEXT_PACKAGE", "PS2_AT1_TEXT_SOURCE", "PS2_AT1_TEXT_MODE",
                                "PS2_AT1_TEXT_FONT", "PS2_AT1_TEXT_FONT_PROFILE", "PS2_AT1_TEXT_PROPORTIONAL", "PS2_AT1_TEXT_EDITS"})
            setting(key, "");
        setting("PS2_AT1_TEXT_PACKAGE", "/fixture/перевод/opening.at1ru");
        setting("PS2_AT1_TEXT_MODE", "present");
        setting("PS2_AT1_TEXT_PROPORTIONAL", "1");
        auto boot = std::vector<std::uint8_t>(supported_elf.begin(), supported_elf.end());
        actual_elf = boot.data();
        bool from_disc = true, expected = true, use_ui = false;
        std::string reason;
        if (name == "inert") {
            setting("PS2_AT1_TEXT_PACKAGE", "");
            setting("PS2_AT1_TEXT_MODE", "invalid");
            setting("PS2_AT1_TEXT_SOURCE", "relative/ignored");
            setting("PS2_AT1_UI_PACKAGE", "/fixture/перевод/basic-ui.at1ui");
            boot.clear(); opened = false;
        } else if (name.starts_with("native-data")) {
            from_disc = false; native_data = true; entry.component = 1; entry.size = 1'360'123;
            if (name == "native-data" || name == "native-data-source-ignored") {
                use_ui = true; setting("PS2_AT1_UI_PACKAGE", "/fixture/перевод/basic-ui.at1ui");
                if (name.ends_with("source-ignored")) setting("PS2_AT1_TEXT_SOURCE", "relative/unused-for-native-data");
            } else if (name == "native-data-wrong-elf") {
                boot.back() ^= 1; expected = false; reason = "actual ISO boot ELF";
            } else if (name == "native-data-missing-rpk") {
                missing = true; expected = false; reason = "RPK.BIN";
            } else if (name == "native-data-read-failure") {
                fail_read = true; expected = false; reason = "fixture core: RPK source read failed";
            } else throw std::runtime_error("unknown native-data case");
        } else if (name == "ui-iso" || name == "ui-legacy" || name == "ui-observe-iso" || name == "ui-observe-legacy" ||
                   name == "ui-refusal-iso" || name == "ui-refusal-legacy" || name == "name-refusal-iso" ||
                   name == "name-refusal-legacy" || name == "ui-core-refusal" || name == "ui-font-override") {
            use_ui = true;
            setting("PS2_AT1_UI_PACKAGE", "/fixture/перевод/basic-ui.at1ui");
            if (name.ends_with("legacy")) { from_disc = false; opened = false; boot.clear(); setting("PS2_AT1_TEXT_SOURCE", "/fixture/source"); }
            if (name.starts_with("ui-observe")) {
                expected_mode = Mode::observe_only; serif = true; expected_proportional = false;
                setting("PS2_AT1_TEXT_MODE", "observe"); setting("PS2_AT1_TEXT_PROPORTIONAL", "0");
                setting("PS2_AT1_TEXT_FONT_PROFILE", "pt-serif-caption");
            }
            if (name == "ui-font-override") {
                expected_font = ps2::os::path("/fixture/шрифт.ttf"); setting("PS2_AT1_TEXT_FONT", ps2::os::utf8(expected_font));
            }
            fail_ui = name.starts_with("ui-refusal"); fail_name = name.starts_with("name-refusal");
            fail_core = name == "ui-core-refusal";
            if (fail_ui || fail_name || fail_core) {
                expected = false;
                reason = fail_ui ? "fixture UI: package missing" : fail_name ? "fixture names: required name missing" : "fixture core: binding mismatch";
            }
        } else if (name == "iso" || name == "read-failure" || name == "core-refusal") {
            fail_read = name == "read-failure"; fail_core = name == "core-refusal";
            expected = !fail_read && !fail_core;
            reason = fail_read ? "fixture core: RPK source read failed" : "fixture core: binding mismatch";
        } else if (name == "source-ignored") setting("PS2_AT1_TEXT_SOURCE", "relative/unused-for-ISO");
        else if (name == "observe-serif") {
            expected_mode = Mode::observe_only; serif = true; expected_proportional = false;
            setting("PS2_AT1_TEXT_MODE", "observe"); setting("PS2_AT1_TEXT_PROPORTIONAL", "0");
            setting("PS2_AT1_TEXT_FONT_PROFILE", "pt-serif-caption");
        } else if (name == "font-override") {
            expected_font = ps2::os::path("/fixture/шрифт.ttf"); setting("PS2_AT1_TEXT_FONT", ps2::os::utf8(expected_font));
        } else if (name == "font-profile") setting("PS2_AT1_TEXT_FONT_PROFILE", "mplus-rounded-medium");
        else if (name == "wrong-elf" || name == "empty-elf") {
            if (name == "empty-elf") boot.clear(); else boot.back() ^= 1;
            expected = false; reason = "actual ISO boot ELF";
        } else if (name == "closed-disc") { opened = false; expected = false; reason = "open ISO"; }
        else if (name == "missing-rpk") { missing = true; expected = false; reason = "RPK.BIN"; }
        else if (name == "directory-rpk") { entry.directory = true; expected = false; reason = "RPK.BIN"; }
        else if (name == "empty-rpk") { entry.size = 0; expected = false; reason = "RPK.BIN"; }
        else if (name == "outside-disc") { disc_sectors = entry.sector + 1; expected = false; reason = "extent"; }
        else if (name == "overflow-extent" || name == "last-sector") {
            entry.sector = std::numeric_limits<std::uint32_t>::max();
            entry.size = name == "last-sector" ? 123 : 2049;
            disc_sectors = std::uint64_t{1} << 32;
            expected = name == "last-sector"; reason = "extent";
        } else if (name == "legacy" || name == "legacy-no-source") {
            from_disc = false; opened = false; boot.clear();
            if (name == "legacy") setting("PS2_AT1_TEXT_SOURCE", "/fixture/source");
            else { expected = false; reason = "PS2_AT1_TEXT_SOURCE"; }
        } else if (name == "relative-package") {
            setting("PS2_AT1_TEXT_PACKAGE", "opening.at1ru"); expected = false; reason = "PS2_AT1_TEXT_PACKAGE";
        } else if (name == "bad-mode" || name == "bad-proportional" || name == "bad-profile" || name == "relative-font") {
            const auto *key = name == "bad-mode" ? "PS2_AT1_TEXT_MODE" : name == "bad-proportional" ?
                "PS2_AT1_TEXT_PROPORTIONAL" : name == "bad-profile" ? "PS2_AT1_TEXT_FONT_PROFILE" : "PS2_AT1_TEXT_FONT";
            setting(key, "invalid"); expected = false;
            reason = name == "bad-profile" ? "unknown bundled AT1 font profile" : key;
        } else throw std::runtime_error("unknown case: " + name);
        const auto boot_before = boot;
        std::string error = "stale error";
        const auto result = actual_host_text_bootstrap("/fixture/SLPS_256.04", from_disc, boot, error);
        check(result == expected, "unexpected bootstrap result: " + error);
        check(boot == boot_before, "boot ELF bytes modified");
        if (expected) check(error.empty(), "successful bootstrap retained stale error");
        else check(error.find(reason) != std::string::npos, "wrong refusal: " + error);
        if (name == "inert") check(!requested() && !supports_calls && !searches && !reads && !source_calls && !file_calls, "disabled bootstrap not inert");
        else if (!from_disc && !native_data && (expected || fail_ui || fail_name)) check(file_calls == 1 && !source_calls && !searches && !reads && !supports_calls, "legacy path used ISO");
        else if (expected || fail_read || fail_core || fail_ui || fail_name) check(source_calls == 1 && !file_calls && searches == 1 && supports_calls == 1, "ISO did not use actual source API exclusively");
        else check(!source_calls && !file_calls && !reads, "refusal reached source configure or disc I/O");
        if (name == "wrong-elf" || name == "empty-elf" || name == "native-data-wrong-elf") check(!searches, "unsupported ELF searched disc");
        if (fail_core) check(error == reason && !reads, "core binding refusal lost or retried");
        if (fail_read) check(error == reason && reads == 1, "source read refusal lost or retried");
        if (fail_ui || fail_name) check(error == reason, "UI/name refusal changed or masked");
        const bool reached_ui = use_ui && !fail_core;
        const bool reached_names = reached_ui && !fail_ui;
        const bool disc_source = from_disc || native_data;
        check(ui_calls == (reached_ui && disc_source) && ui_file_calls == (reached_ui && !disc_source), "UI opt-in dispatch not isolated");
        check(name_calls == (reached_names && disc_source) && name_file_calls == (reached_names && !disc_source), "name opt-in dispatch not isolated");
        std::vector<std::string> expected_stages;
        if (source_calls || file_calls) expected_stages.push_back("core");
        if (reached_ui) expected_stages.push_back("ui");
        if (reached_names) expected_stages.push_back("names");
        check(stages == expected_stages, "core/UI/name order changed or retried");
        std::cout << name << " PASS\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
