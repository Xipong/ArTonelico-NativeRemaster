#include "labels.hpp"

namespace ps2::at1_ui_text::detail {
// Keep dynamic initialization and reverse destruction in one translation unit.
State state;
Counters stats;
thread_local ::at1::text_renderer::GlyphCache label_renderer, dialogue_renderer;
std::optional<at1_text::NativeFontConfig> translated_dialogue_font;
// Controlled font seam for the AOT producer/consumer fixture.
ui::LabelRaster label_font=bundled_label_glyph;
thread_local ui::LabelRaster dialogue_font_override{};
thread_local LabelEdits label_edits;
thread_local DialogueCache dialogue_cache;
thread_local std::uint64_t dialogue_ink_font_epoch{};
thread_local std::list<PreparedLabel> prepared_labels;

} // namespace ps2::at1_ui_text::detail
