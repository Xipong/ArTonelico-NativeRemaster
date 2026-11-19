#include "at1_text_bootstrap.hpp"
#include "at1_text_source.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <limits>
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
    const auto path = os::path(value);
    if (value.empty() || !path.is_absolute())
        throw std::runtime_error(std::string(name) + " requires an explicit absolute path");
    return path;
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
SourceReader disc_rpk_source() {
    if (!disc::is_open()) throw std::runtime_error("AT1 text requires the open ISO disc");
    const auto entry = disc::find("RPK.BIN");
    if (!entry || entry->directory || !entry->size)
        throw std::runtime_error("open ISO has no nonempty regular RPK.BIN");
    if (entry->component) {
        // The installed RPK is already admitted and held by the mount. Use
        // file-relative reads for source hashing and slices, not ISO sectors.
        return {entry->size, [entry = *entry](std::uint64_t offset, std::span<std::uint8_t> out) {
            if (offset > entry.size || out.size() > entry.size - offset) return false;
            if (!out.empty()) disc::read_native_file(entry, offset, out.data(), out.size());
            return true;
        }, [entry = *entry](std::span<std::uint8_t> buffer, const SourceChunkSink &sink) {
            disc::scan_native_file(entry, buffer, sink);
        }};
    }
    // The Web/developer callback still exposes sectors, not named files.
    const auto sectors = (std::uint64_t{entry->size} + disc::kSector - 1) / disc::kSector;
    const auto end = std::uint64_t{entry->sector} + sectors;
    if (end > disc::sector_count() || end > std::uint64_t{std::numeric_limits<std::uint32_t>::max()} + 1)
        throw std::runtime_error("open ISO RPK.BIN extent exceeds the readable disc");
    // Keep only the extent; the runtime already owns the open disc. configure()
    // consumes this synchronously on the EE owner before cold boot/disc swaps.
    return {entry->size, [entry = *entry](std::uint64_t offset, std::span<std::uint8_t> out) {
        if (offset > entry.size || out.size() > std::uint64_t{entry.size} - offset) return false;
        std::array<std::uint8_t, disc::kSector> edge;
        while (!out.empty()) {
            const auto sector = static_cast<std::uint32_t>(std::uint64_t{entry.sector} + offset / disc::kSector);
            const auto skip = static_cast<std::size_t>(offset % disc::kSector);
            std::size_t bytes;
            if (skip || out.size() < disc::kSector) {
                if (!disc::read(sector, 1, edge.data())) return false;
                bytes = std::min(out.size(), edge.size() - skip);
                std::copy_n(edge.data() + skip, bytes, out.data());
            } else {
                // At most 128 KiB per disc call, even when the core requests a
                // large hash chunk. No allocation proportional to the RPK size.
                const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(out.size() / disc::kSector, 64));
                if (!disc::read(sector, count, out.data())) return false;
                bytes = std::size_t{count} * disc::kSector;
            }
            offset += bytes;
            out = out.subspan(bytes);
        }
        return true;
    }};
}
}
bool requested() { return !os::env("PS2_AT1_TEXT_PACKAGE").empty(); }
bool configure_from_environment(const std::string &program, bool from_disc,
                                std::span<const std::uint8_t> boot_elf, std::string &error) {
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
        if (from_disc && !supports_elf(boot_elf))
            throw std::runtime_error("actual ISO boot ELF does not match the supported retail text hooks");
        NativeFontConfig font;
        auto profile = os::env("PS2_AT1_TEXT_FONT_PROFILE");
        if (profile.empty() || profile == "mplus-rounded-medium") {
            font.face = "Rounded Mplus 1c Medium"; font.weight = 500; font.em = 20; font.baseline = 19;
            font.file = distribution() / "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf";
        } else if (profile == "pt-serif-caption") {
            font.face = "PT Serif Caption"; font.weight = 400; font.em = 22; font.baseline = 20;
            font.file = distribution() / "assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf";
        } else throw std::runtime_error("unknown bundled AT1 font profile");
        if (!os::env("PS2_AT1_TEXT_FONT").empty()) font.file = absolute_setting("PS2_AT1_TEXT_FONT");
        const auto proportional = os::env("PS2_AT1_TEXT_PROPORTIONAL");
        if (proportional != "0" && proportional != "1")
            throw std::runtime_error("PS2_AT1_TEXT_PROPORTIONAL must explicitly be 0 or 1");
        font.proportional = proportional == "1";
        const auto mode = mode_name == "present" ? Mode::present : Mode::observe_only;
        if (from_disc) {
            // Never trust a pre-extracted copy in place of the actual boot ELF
            // or the loaded ISO's RPK; the core validates all hashes/bytes.
            const auto rpk = disc_rpk_source();
            if (!configure(package, boot_elf, rpk, mode, font, error, edits)) return false;
        } else {
            const auto source = absolute_setting("PS2_AT1_TEXT_SOURCE");
            if (!configure(package, os::path(program), source / "RPK.BIN", mode, font, error, edits)) return false;
        }
        if (!ui_package.empty()) {
            const bool ready = from_disc ? at1_ui_text::configure(ui_package, boot_elf, mode, font, error)
                                         : at1_ui_text::configure(ui_package, os::path(program), mode, font, error);
            if (!ready) return false;
            // Names extend the same immutable UI pool before any guest allocation.
            const bool names_ready = from_disc ? at1_name_text::configure(ui_package, boot_elf, mode, font, error)
                                               : at1_name_text::configure(ui_package, os::path(program), mode, font, error);
            if (!names_ready) return false;
        }
        std::fprintf(stderr, "[at1-text] configured source-bound mode=%s proportional=%d font=%s; original EVD/VM remain unchanged\n",
                     mode_name.c_str(), font.proportional, font.face.c_str());
        return true;
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
}
}
