#include "at1_text_bootstrap.hpp"
#include "at1_font_profiles.hpp"
#include "at1_text_source.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#ifdef _WIN32
#include "at1_font_raster.hpp"
#endif
#include "at1_resource_selection.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ps2::at1_text {
namespace {
std::filesystem::path absolute_setting(const char *name) {
    const auto value = os::env(name);
    try {
        const auto source = at1::resource_selection::select_utf8(value);
        if (source.replaced()) return source.path;
    } catch (const std::exception &) {
        // Retain the setting name in actionable startup diagnostics.
    }
    throw std::runtime_error(std::string(name) + " requires an explicit absolute path");
}
std::filesystem::path distribution() {
#ifdef _WIN32
    std::wstring name(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!n || n >= name.size()) throw std::runtime_error("cannot resolve native executable folder");
    name.resize(n);
    return std::filesystem::path(name).parent_path();
#else
    return std::filesystem::read_symlink("/proc/self/exe").parent_path();
#endif
}
SourceReader installed_rpk_source() {
    if (!disc::is_open()) throw std::runtime_error("AT1 text requires mounted installed game data");
    const auto entry = disc::find("RPK.BIN");
    if (!entry || entry->directory || !entry->component || !entry->size)
        throw std::runtime_error("installed data has no nonempty RPK.BIN component");
    return {entry->size, [entry = *entry](std::uint64_t offset, std::span<std::uint8_t> out) {
        if (offset > entry.size || out.size() > entry.size - offset) return false;
        if (!out.empty()) disc::read_native_file(entry, offset, out.data(), out.size());
        return true;
    }, disc::named_resource};
}
}
bool requested() { return !os::env("PS2_AT1_TEXT_PACKAGE").empty(); }
bool configure_from_environment(std::span<const std::uint8_t> boot_elf, std::string &error) {
    error.clear();
    if (!requested()) return true;
    try {
        const auto package = absolute_setting("PS2_AT1_TEXT_PACKAGE");
        const auto edits = os::env("PS2_AT1_TEXT_EDITS").empty() ? std::filesystem::path{}
                                                               : absolute_setting("PS2_AT1_TEXT_EDITS");
        const auto ui_name = os::env("PS2_AT1_UI_PACKAGE");
        const auto ui_package = ui_name.empty() ? std::filesystem::path{} : absolute_setting("PS2_AT1_UI_PACKAGE");
        const auto mode_name = os::env("PS2_AT1_TEXT_MODE");
        if (mode_name != "present" && mode_name != "observe")
            throw std::runtime_error("PS2_AT1_TEXT_MODE must explicitly be present or observe");
        const ColdTextElf source_elf(boot_elf);
        if (!source_elf.supported())
            throw std::runtime_error("loaded retail ELF does not match the supported retail text hooks");
        const auto root = distribution();
        const auto catalog = at1::font_profiles::load(root);
        const auto *profile = catalog.find(os::env("PS2_AT1_TEXT_FONT_PROFILE"));
        if (!profile) throw std::runtime_error("unknown bundled AT1 font profile");
        auto font = profile->config<NativeFontConfig>(root);
        if (!os::env("PS2_AT1_TEXT_FONT").empty()) font.file = absolute_setting("PS2_AT1_TEXT_FONT");
        const auto proportional = os::env("PS2_AT1_TEXT_PROPORTIONAL");
        if (proportional != "0" && proportional != "1")
            throw std::runtime_error("PS2_AT1_TEXT_PROPORTIONAL must explicitly be 0 or 1");
        font.proportional = proportional == "1";
        const auto mode = mode_name == "present" ? Mode::present : Mode::observe_only;
        const auto rpk = installed_rpk_source();
#ifdef _WIN32
        font_backend::ColdRasterScope cold_font;
#endif
        if (!configure(package, source_elf, rpk, mode, font, error, edits)) return false;
        if (!ui_package.empty()) {
            if (!at1_ui_text::configure(ui_package, source_elf, mode, font, error)) return false;
            // Names extend the same immutable UI pool before any guest allocation.
            const bool campaign_names = !os::env("PS2_AT1_NATIVE_LABELS").empty();
            if (!at1_name_text::configure(ui_package, source_elf, mode, font, error, campaign_names)) return false;
        }
#ifdef _WIN32
        if (!cold_font.finish(error)) return false;
#endif
        if (mode == Mode::present) at1_ui_text::set_dialogue_font(font);
        std::fprintf(stderr, "[at1-text] configured source-bound mode=%s proportional=%d font=%s; original EVD/VM remain unchanged\n",
                     mode_name.c_str(), font.proportional, font.face.c_str());
        return true;
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
}
}
