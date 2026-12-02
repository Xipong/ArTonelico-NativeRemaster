// Bootstrap contract only: real bootstrap, controlled installed mount boundary and core API.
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
ps2::disc::Entry entry{37, 1'360'000'123, false, 1};
bool opened = true, missing = false, fail_read = false, fail_core = false;
bool fail_ui = false, fail_name = false, ui_ready = false;
int searches = 0, reads = 0, supports_calls = 0, source_calls = 0;
int ui_calls = 0;
int name_calls = 0, dialogue_font_calls = 0;
std::vector<std::string> stages;
const std::uint8_t *actual_elf = nullptr;
std::filesystem::path expected_font;
Mode expected_mode = Mode::present;
bool expected_proportional = true, serif = false;
bool changed_profile = false;
bool expected_campaign_names = false;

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
          font.baseline == (serif ? 20 : changed_profile ? 18 : 19), "font metrics changed");
    if (!expected_font.empty()) check(font.file == expected_font, "font override changed");
    else {
        // Compare against the harness executable, not cwd or the game data directory.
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
std::uint32_t named_resource(std::string_view, std::size_t, std::vector<std::uint8_t> *) { return 0; }
bool is_open() { return opened; }
std::optional<Entry> find(const std::string &path) {
    ++searches;
    check(path == "RPK.BIN", "wrong installed source path");
    return missing ? std::nullopt : std::optional<Entry>{entry};
}
void read_native_file(const Entry &file, std::uint64_t at, void *out, std::size_t n) {
    check(opened && file.component == 1 && n && n <= (1u << 20), "bad named file request");
    check(at <= file.size && n <= file.size - at, "named read exceeds RPK");
    ++reads;
    if (fail_read) throw std::runtime_error("fixture core: RPK source read failed");
    for (std::size_t i = 0; i < n; ++i) static_cast<std::uint8_t *>(out)[i] = source_byte(at + i);
}
}

namespace ps2::at1_text {
bool supports_elf(std::span<const std::uint8_t> elf) {
    ++supports_calls;
    return std::equal(elf.begin(), elf.end(), supported_elf.begin(), supported_elf.end());
}
bool configure(const std::filesystem::path &package, const ps2::at1_text::ColdTextElf &source_elf,
               const SourceReader &rpk, Mode mode, const NativeFontConfig &font, std::string &error,
               const std::filesystem::path &edits) {
    check(source_elf.supported(), "stage was not given the supported boot input");
    const auto elf = source_elf.bytes();
    check(edits.empty(), "unexpected editable input");
    ++source_calls;
    stages.push_back("core");
    check_common(package, mode, font);
    check(elf.data() == actual_elf && std::equal(elf.begin(), elf.end(), supported_elf.begin(), supported_elf.end()),
          "not the actual supplied boot ELF span");
    check(rpk.size == entry.size && bool(rpk.read), "wrong RPK source length/reader");
    check(rpk.named == ps2::disc::named_resource, "wrong named member source");
    if (fail_core) { error = "fixture core: binding mismatch"; return false; }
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
        range(2047, 4099); // unaligned range across logical sectors
        range(123, 400001); // large unaligned request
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
}

namespace ps2::at1_ui_text {
void set_dialogue_font(const at1_text::NativeFontConfig &font) {
    ++dialogue_font_calls;
    stages.push_back("dialogue-font");
    check(expected_mode == Mode::present, "observe-only session changed the dialogue font");
    check_common(ps2::os::path("/fixture/перевод/opening.at1ru"), expected_mode, font);
}
bool configure(const std::filesystem::path &package, const ps2::at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error) {
    check(source_elf.supported(), "stage was not given the supported boot input");
    const auto elf = source_elf.bytes();
    ++ui_calls; stages.push_back("ui"); check_ui_profile(package, mode, font);
    check(elf.data() == actual_elf && elf.size() == supported_elf.size(), "UI not using actual loaded ELF span");
    check(source_calls == 1 && !fail_core && !fail_read, "UI before accepted core");
    if (fail_ui) { error = "fixture UI: package missing"; return false; }
    ui_ready = true; error.clear(); return true;
}
}
namespace ps2::at1_name_text {
bool configure(const std::filesystem::path &package, const ps2::at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error,
               bool campaign) {
    check(source_elf.supported(), "stage was not given the supported boot input");
    const auto elf = source_elf.bytes();
    ++name_calls; stages.push_back("names"); check_ui_profile(package, mode, font);
    check(ui_ready && ui_calls == 1, "names before accepted UI");
    check(elf.data() == actual_elf && elf.size() == supported_elf.size(), "names not using actual loaded ELF span");
    check(campaign == expected_campaign_names, "campaign name selection changed");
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
        bool expected = true, use_ui = false;
        std::string reason;
        if (name == "inert") {
            setting("PS2_AT1_TEXT_PACKAGE", "");
            setting("PS2_AT1_TEXT_MODE", "invalid");
            setting("PS2_AT1_TEXT_SOURCE", "relative/ignored");
            setting("PS2_AT1_UI_PACKAGE", "/fixture/перевод/basic-ui.at1ui");
            boot.clear(); opened = false;
        } else if (name == "ui" || name == "ui-campaign" || name == "ui-source-ignored" || name == "ui-observe" ||
                   name == "ui-refusal" || name == "name-refusal" ||
                   name == "ui-core-refusal" || name == "ui-font-override") {
            use_ui = true;
            setting("PS2_AT1_UI_PACKAGE", "/fixture/перевод/basic-ui.at1ui");
            expected_campaign_names = name == "ui-campaign";
            setting("PS2_AT1_NATIVE_LABELS", expected_campaign_names ? "/fixture/перевод/menu.at1labels" : "");
            if (name == "ui-source-ignored") setting("PS2_AT1_TEXT_SOURCE", "relative/obsolete");
            if (name == "ui-observe") {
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
        } else if (name == "read-failure" || name == "core-refusal") {
            fail_read = name == "read-failure"; fail_core = name == "core-refusal";
            expected = !fail_read && !fail_core;
            reason = fail_read ? "fixture core: RPK source read failed" : "fixture core: binding mismatch";
        } else if (name == "observe-serif") {
            expected_mode = Mode::observe_only; serif = true; expected_proportional = false;
            setting("PS2_AT1_TEXT_MODE", "observe"); setting("PS2_AT1_TEXT_PROPORTIONAL", "0");
            setting("PS2_AT1_TEXT_FONT_PROFILE", "pt-serif-caption");
        } else if (name == "font-override") {
            expected_font = ps2::os::path("/fixture/шрифт.ttf"); setting("PS2_AT1_TEXT_FONT", ps2::os::utf8(expected_font));
        } else if (name == "font-profile") setting("PS2_AT1_TEXT_FONT_PROFILE", "mplus-rounded-medium");
        else if (name == "changed-profile") changed_profile = true;
        else if (name == "bad-catalog") { expected = false; reason = "assets/fonts/profiles.json"; }
        else if (name == "wrong-elf" || name == "empty-elf") {
            if (name == "empty-elf") boot.clear(); else boot.back() ^= 1;
            expected = false; reason = "loaded retail ELF";
        } else if (name == "closed-disc") { opened = false; expected = false; reason = "mounted installed game data"; }
        else if (name == "missing-rpk") { missing = true; expected = false; reason = "RPK.BIN"; }
        else if (name == "directory-rpk") { entry.directory = true; expected = false; reason = "RPK.BIN"; }
        else if (name == "unnamed-rpk") { entry.component = 0; expected = false; reason = "RPK.BIN"; }
        else if (name == "empty-rpk") { entry.size = 0; expected = false; reason = "RPK.BIN"; }
        else if (name == "relative-package") {
            setting("PS2_AT1_TEXT_PACKAGE", "opening.at1ru"); expected = false; reason = "PS2_AT1_TEXT_PACKAGE";
        } else if (name == "bad-mode" || name == "bad-proportional" || name == "bad-profile" || name == "relative-font") {
            const auto *key = name == "bad-mode" ? "PS2_AT1_TEXT_MODE" : name == "bad-proportional" ?
                "PS2_AT1_TEXT_PROPORTIONAL" : name == "bad-profile" ? "PS2_AT1_TEXT_FONT_PROFILE" : "PS2_AT1_TEXT_FONT";
            setting(key, "invalid"); expected = false;
            reason = name == "bad-profile" ? "unknown bundled AT1 font profile" : key;
        } else throw std::runtime_error("unknown case: " + name);
        const auto boot_before = boot;
        std::string error = "stale error";
        const auto result = configure_from_environment(boot, error);
        check(result == expected, "unexpected bootstrap result: " + error);
        check(boot == boot_before, "boot ELF bytes modified");
        if (expected) check(error.empty(), "successful bootstrap retained stale error");
        else check(error.find(reason) != std::string::npos, "wrong refusal: " + error);
        if (name == "inert") check(!requested() && !supports_calls && !searches && !reads && !source_calls, "disabled bootstrap not inert");
        else if (expected || fail_read || fail_core || fail_ui || fail_name) check(source_calls == 1 && searches == 1 && supports_calls == 1, "bootstrap did not use installed source exclusively");
        else check(!source_calls && !reads, "refusal reached source configure or disc I/O");
        if (name == "wrong-elf" || name == "empty-elf") check(!searches, "unsupported ELF searched installed mount");
        if (fail_core) check(error == reason && !reads, "core binding refusal lost or retried");
        if (fail_read) check(error == reason && reads == 1, "source read refusal lost or retried");
        if (fail_ui || fail_name) check(error == reason, "UI/name refusal changed or masked");
        const bool reached_ui = use_ui && !fail_core;
        const bool reached_names = reached_ui && !fail_ui;
        check(ui_calls == reached_ui, "UI opt-in dispatch not isolated");
        check(name_calls == reached_names, "name opt-in dispatch not isolated");
        const bool reached_dialogue = name != "inert" && expected && expected_mode == Mode::present;
        check(dialogue_font_calls == reached_dialogue, "dialogue profile not installed exactly once after successful present bootstrap");
        std::vector<std::string> expected_stages;
        if (source_calls) expected_stages.push_back("core");
        if (reached_ui) expected_stages.push_back("ui");
        if (reached_names) expected_stages.push_back("names");
        if (reached_dialogue) expected_stages.push_back("dialogue-font");
        check(stages == expected_stages, "core/UI/name/dialogue font order changed or retried");
        if (name == "ui") {
            // New boot, same storage address. Never accept bytes using an old
            // digest; reject the changed input before opening an RPK or a stage.
            const auto checked = supports_calls, found = searches;
            boot.back() ^= 1;
            check(!configure_from_environment(boot, error) &&
                  error.find("does not match") != std::string::npos, "stale ELF proof accepted");
            check(supports_calls == checked + 1 && searches == found && name_calls == 1,
                  "changed boot reused or bypassed ELF authentication");
        }
        std::cout << name << " PASS\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
