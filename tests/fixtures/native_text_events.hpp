#pragma once
// Unit fixtures without generated AOT run the owner chain that
// tools/native_plan.py TEXT_CALLEES binds at each decoded text instruction,
// in plan order. A true result completes the source instruction.
#include "../../native/at1_ui_text.hpp"
#include <stdexcept>

namespace ps2::text_fixture {
inline bool text_event(Cpu &c, std::uint32_t pc) {
    switch (pc) {
    case 0x195d74: return at1_text::parser_entry(c);
    case 0x196014: return at1_text::parser_complete(c);
    case 0x1321d4: case 0x132cd8: return at1_ui_text::metric(c, pc) || at1_text::metric_advance(c, pc);
    case 0x13f2e8:
        return at1_text::retire_dialogue_slot(c) || at1_ui_text::copied_dialogue(c) || at1_text::publish_dialogue(c);
    case 0x13f444: return at1_text::select_dialogue(c);
    case 0x131440: return at1_text::glyph_leaf(c);
    case 0x18bdd0: return at1_text::translate_choices(c);
    case 0x1401e0: return at1_text::fit_dialogue_balloon(c);
    }
    throw std::logic_error("no planned text event at this instruction");
}
}
