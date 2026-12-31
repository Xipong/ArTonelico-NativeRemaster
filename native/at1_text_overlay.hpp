#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace ps2 { class RetailElf; }
namespace ps2::state { class Stream; }
namespace ps2::screen_source {struct Draw;}
namespace ps2::at1_text {
using Tile = std::array<std::uint8_t, 24 * 12>; // low nibble = left pixel
// Configure once BEFORE cold boot on the EE thread; no hot toggle or rebinding.
enum class Mode { observe_only, present };
struct NativeFontConfig {
    std::filesystem::path file; // bundled TTF for translated text rendering
    std::string face;           // exact UTF-8 GDI face (no substitution)
    int weight = 400, em = 22, baseline = 20;
    bool proportional = false; // opt-in, strict left/100%-scale/zero-gap slot domain
    bool operator==(const NativeFontConfig &) const = default;
};
struct Counters {
    std::uint64_t parser_entries{}, source_matches{}, substitutions{}, dialogues{}, glyphs{}, refusals{};
};
// Gate startup state-load, quicksave/load AND warm reset before any EE/RAM change.
bool state_requires_cold_boot();
void retire_replaced_heap();
// Live F5/F8 only. Both timelines must already own the same immutable
// presentation profile; never bootstrap a cold process from guest RAM.
bool checkpoint_identity(std::array<std::uint8_t,32> &digest);
void checkpoint_state(state::Stream &);
// Authenticate the loaded executable before enabling translated text.
bool supports_elf(std::span<const std::uint8_t> elf);
// Synchronous, thread-confined localization bootstrap. Borrow the exact loaded
// buffer: its owner must keep it alive and unchanged through the last consumer.
// Neither an accepted nor a refused identity survives this borrow.
class ColdTextElf {
public:
    explicit ColdTextElf(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    explicit ColdTextElf(const RetailElf &source);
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
// Native plan callees (tools/native_plan.py), each bound before its decoded
// retail instruction. False ALWAYS falls through to that instruction; only the
// 131440 glyph leaf returns true after completing it. Fatal checked-heap or
// published-state drift throws and MUST terminate the emulation session.
bool parser_entry(Cpu &);                        // 195d74 event parser entry
bool parser_complete(Cpu &);                     // 196014 parsed descriptor
bool select_dialogue(Cpu &);                     // 13f444 dialogue record
bool retire_dialogue_slot(Cpu &);                // 13f2e8, before at1_ui_text::copied_dialogue
bool publish_dialogue(Cpu &);                    // 13f2e8, after it
bool translate_choices(Cpu &);                   // 18bdd0 choice group
bool metric_advance(Cpu &, std::uint32_t pc);    // 1321d4/132cd8, after at1_ui_text::metric
bool glyph_leaf(Cpu &);                          // 131440 private glyph cache fill
bool fit_dialogue_balloon(Cpu &);                // 1401e0 balloon safe area
void observe_actor_anchor(const Cpu &, std::uint32_t pc); // 13f9e4/13fcc0
// The authenticated native sprite writer publishes the actor tip by value.
void observe_screen(const Cpu &,screen_source::Draw &);
Counters counters();
struct NativeGlyphMetrics { int advance{}, ink_right{}; };
// Shared exact private-font path; Russian, printable ASCII, ellipsis, № and «»„“,
// never authored PUA/fullwidth. Retail Japanese 8163 remains entirely native.
// Proportional virtual-domain tiles share a one-texel pen inset (supports j=-1's
// bearing without clipping); advances stay GDI, ink_right includes the inset.
// ASCII space is a valid all-zero tile with its real GDI advance.
bool rasterize_translated_glyph(char32_t scalar, const NativeFontConfig &font, Tile &out, std::string &error, NativeGlyphMetrics *metrics = nullptr);
std::uint16_t translated_ascii_cp932(char32_t scalar); // F040..F09F, skips F07F
// Additive shared wire mapping; old ASCII/Russian APIs retain their exact domain.
std::uint16_t translated_glyph_cp932(char32_t scalar); // U+2026 -> F0A0, U+2116 -> F0A1, «» -> F0A4..5
char32_t translated_glyph_scalar(std::uint16_t pair); // 0 for original/unowned
// Explicit story roles only; the UI and names retain their existing alphabet.
inline constexpr std::uint16_t inner_open_pair=0xf0a6,inner_close_pair=0xf0a7;
inline char32_t dialogue_glyph_scalar(std::uint16_t pair) {
    return pair==inner_open_pair ? U'„' : pair==inner_close_pair ? U'“' : translated_glyph_scalar(pair);
}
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
