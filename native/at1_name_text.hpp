#pragma once
#include "at1_text_overlay.hpp"

namespace ps2::at1_name_text {
// Optional cold-boot stage AFTER core and UI configure, BEFORE shared allocation.
// The SAME package must already be accepted by at1_ui_text in the SAME present
// mode/font. Only authenticated ordinary style-0 header image IDs 1..10,49
// with a translated row use the common 96px outline compositor. Japanese,
// absent rows and foreign records keep their authored image.
bool configure(const std::filesystem::path &ui_package,
               std::span<const std::uint8_t> actual_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font,
               std::string &error);
bool configure(const std::filesystem::path &ui_package, const std::filesystem::path &actual_elf,
               at1_text::Mode mode, const at1_text::NativeFontConfig &font, std::string &error);
bool state_requires_cold_boot();
// Direct pre-prologue AOT seam 116588. 0 -> keep original/fallback, 1 -> flush
// preceding chrome with this PC as RA, 2 -> confirmed native draw or hide.
int draw_high(Cpu &);
// Compatibility on render/font refusal. False falls through; modifies ONLY
// r5 to an immutable checked shared-pool descriptor and r6 by the original
// native header X offset. No slot/template mutation,
// no renderer calls, budget/RA changes, inferred generation, or global hooks.
bool observe(Cpu &, std::uint32_t pc);
// AOT-only completed-jal seam 117640. True means LOCAL goto 117638 in the SAME
// 116588 native frame, not a completed leaf/dispatch return. Foreign calls are
// identity. Mid-admitted owner/buffer corruption is fatal before more writes.
bool next_pass(Cpu &);
struct Counters { std::uint64_t matched{}, redirected{}, refusals{}, outlined{}, layers{}, native_draws{}; };
Counters counters();
void report();
}
