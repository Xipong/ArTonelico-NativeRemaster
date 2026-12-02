#pragma once
#include "at1_text_overlay.hpp"

namespace ps2::at1_name_text {
// Optional cold-boot stage after core and UI configure.
// The SAME package must already be accepted by at1_ui_text in the SAME present
// mode/font. Authenticated style-0/1 speaker headers that fit at 24px use the
// common 96px outline compositor. The campaign catalog adds retail atlas
// identities to names supplied by the UI package.
bool configure(const std::filesystem::path &ui_package,
               const at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font,
               std::string &error, bool campaign = false);
inline bool configure(const std::filesystem::path &ui_package,
               std::span<const std::uint8_t> actual_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font,
               std::string &error, bool campaign = false) {
    return configure(ui_package, at1_text::ColdTextElf(actual_elf), mode, font, error, campaign);
}
bool configure(const std::filesystem::path &ui_package, const std::filesystem::path &actual_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error, bool campaign = false);
bool state_requires_cold_boot();
// Type-25 name-frame width read. The original guest record remains intact.
std::uint32_t frame_width_pixels(const Cpu &, std::uint32_t original);
// Direct pre-prologue source seam 116588. Zero leaves a foreign/authored image
// with its own native producer. Two completes one owned Canvas or a hidden name.
// Once this translated owner is admitted, renderer refusal terminates the draw.
int draw_high(Cpu &);
struct Counters { std::uint64_t matched{}, native_draws{}, expanded_draws{}; };
Counters counters();
void report();
}
