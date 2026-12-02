#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace ps2::screen_source {struct Draw;}
namespace ps2::at1_text {
using Tile = std::array<std::uint8_t, 24 * 12>; // low nibble = left pixel
// Configure once BEFORE cold boot on the EE thread; no hot toggle/savestates.
enum class Mode { observe_only, present };
enum class FontRegistration { memory_private, file_private };
struct NativeFontConfig {
    std::filesystem::path file; // bundled, private TTF; mandatory for V2 present
    std::string face;           // exact UTF-8 GDI face (no substitution)
    int weight = 400, em = 22, baseline = 20;
    FontRegistration registration = FontRegistration::memory_private;
    bool proportional = false; // opt-in, strict left/100%-scale/zero-gap slot domain
};
struct Counters {
    std::uint64_t parser_entries{}, source_matches{}, substitutions{}, dialogues{}, glyphs{}, refusals{};
};
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               const std::filesystem::path &rpk, Mode mode, const NativeFontConfig &font, std::string &error);
// Compatibility overload is observe-only/empty-safe; never silently uses Arial.
bool configure(const std::filesystem::path &package, const std::filesystem::path &elf,
               const std::filesystem::path &rpk, Mode mode, std::string &error);
// Gate startup state-load, quicksave/load AND warm reset before any EE/RAM change.
bool state_requires_cold_boot();
// Bind ISO-only boot bytes to the same retail ELF before enabling presentation.
bool supports_elf(std::span<const std::uint8_t> elf);
// Synchronous, thread-confined localization bootstrap. Borrow the exact loaded
// buffer: its owner must keep it alive and unchanged through the last consumer.
// Neither an accepted nor a refused identity survives this borrow.
class ColdTextElf {
public:
    explicit ColdTextElf(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    ColdTextElf(const ColdTextElf &) = delete;
    ColdTextElf &operator=(const ColdTextElf &) = delete;
    std::span<const std::uint8_t> bytes() const { return bytes_; }
    bool supported() const {
        if (!supported_.has_value()) supported_ = supports_elf(bytes_);
        return *supported_;
    }
private:
    const std::span<const std::uint8_t> bytes_;
    mutable std::optional<bool> supported_;
};
// Compact EE-owner diagnostics; never changes guest state.
void report();
// False ALWAYS falls through; true ONLY completes glyph leaf before prologue.
// Fatal checked-heap errors throw and MUST terminate the emulation session.
bool observe(Cpu &cpu, std::uint32_t guest_pc);
// The authenticated native sprite writer publishes the actor tip by value.
void observe_screen(const Cpu &,screen_source::Draw &);
Counters counters();
struct NativeGlyphMetrics { int advance{}, ink_right{}; };
// Shared exact private-font path; Russian, printable ASCII, ellipsis and №,
// never authored PUA/fullwidth. Retail Japanese 8163 remains entirely native.
// Proportional virtual-domain tiles share a one-texel pen inset (supports j=-1's
// bearing without clipping); advances stay GDI, ink_right includes the inset.
// ASCII space is a valid all-zero tile with its real GDI advance.
bool rasterize_translated_glyph(char32_t scalar, const NativeFontConfig &font, Tile &out, std::string &error, NativeGlyphMetrics *metrics = nullptr);
std::uint16_t translated_ascii_cp932(char32_t scalar); // F040..F09F, skips F07F
// Additive shared wire mapping; old ASCII/Russian APIs retain their exact domain.
std::uint16_t translated_glyph_cp932(char32_t scalar); // U+2026 -> F0A0, U+2116 -> F0A1
char32_t translated_glyph_scalar(std::uint16_t pair); // 0 for original/unowned
// Only after the caller has authenticated the complete source choice C-string.
// A nonempty edge is immutable in both the package and the loose text editor.
struct ChoiceLiteral {
    std::uint8_t prefix{}, suffix{}; // source byte counts (not including NUL)
    char digit{};
    explicit operator bool() const { return prefix || suffix; }
    std::size_t wire_prefix() const { return prefix*2u; }
    std::size_t wire_suffix() const { return suffix*2u; }
    bool matches(std::span<const std::uint8_t> target) const;
};
ChoiceLiteral choice_literal(std::span<const std::uint8_t> source);
bool rasterize_russian(char32_t scalar, const NativeFontConfig &font, Tile &out, std::string &error, NativeGlyphMetrics *metrics = nullptr);
std::uint16_t russian_cp932(char32_t scalar);
}
