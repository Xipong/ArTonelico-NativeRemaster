#pragma once
// Lifecycle/input fixtures control fonts and rendering. They exercise the
// selected source identity and ordered value slot; native_ui_text_test.cpp
// separately compares this page API with the actual JP/RU type-16 consumer.
#include "at1_ui_text.hpp"
#include "at1_text_renderer.hpp"

namespace ps2::at1_ui_text {
std::optional<LabelText> system_value(std::uint32_t source) {
    LabelText text;text.decoded[0]=char32_t(source);text.value_size=1;return text;
}
const ::at1::native_ui::Canvas *prepare_setting_value(const LabelText &text,int x16,int y16,
                                                    unsigned opacity,::at1::native_ui::Canvas &out) {
    namespace ui=::at1::native_ui;
    const auto raster=+[](char32_t,ui::Glyph &glyph){glyph.advance=12;glyph.alpha4.fill(0xff);return true;};
    out={x16/16,y16/16,14,14,{},2};
    out.glyph_mode=true;out.glyph_opacity=opacity;
    if(!::at1::text_renderer::line(U"V",0,0,raster,out.glyphs))return nullptr;
    for(unsigned i=0;i<4;++i)out.glyphs.front().glyph.alpha4[i]=std::uint8_t(text.decoded[0]>>(8*i));
    return &out;
}
}
