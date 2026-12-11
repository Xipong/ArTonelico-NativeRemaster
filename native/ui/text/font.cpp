#include "labels.hpp"
#include "../../at1_title_captions.hpp"
#include "ps2/memory.hpp"
#include <cstdio>
#include <stdexcept>
#if defined(_WIN32) || (defined(__linux__) && defined(AT1_PC_FONT_SHA256))
#include "../../at1_font_profiles.hpp"
#endif
#if defined(__linux__) && defined(AT1_PC_FONT_SHA256)
#include "../../at1_caption_outline.hpp"
#endif
#ifdef _WIN32
#include "../../at1_font_raster.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ps2::at1_ui_text::detail {
#ifdef _WIN32
namespace fonts = at1_text::font_backend;
bool label_outline(char32_t ch,ui::HighGlyph &tile,int &advance,fonts::LabelFont role) {
    at1_text::NativeGlyphMetrics metrics;
    std::string why;
    if(!fonts::rasterize_label(ch,tile,why,metrics,role)) {
        std::fprintf(stderr,"[at1-ui] outline glyph U+%04X refused: %s\n",unsigned(ch),why.c_str());
        return false;
    }
    advance=metrics.advance;return true;
}
bool bundled_label_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    return label_outline(ch,tile,advance,fonts::LabelFont::menu);
}
bool selected_dialogue_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    return label_outline(ch,tile,advance,fonts::LabelFont::translated_dialogue);
}
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
namespace outline = ::at1::caption_outline;
struct PortableLabelFace {
    const std::vector<std::uint8_t> bytes;
    const outline::Font font;
    const int em, baseline;

    PortableLabelFace(const std::filesystem::path &file,int em_px,int baseline_px)
        : bytes(outline::read_bundled_face(file)), font(bytes,outline::bundled_face),
          em(em_px*4), baseline(baseline_px*4) {}
};
thread_local std::unique_ptr<const PortableLabelFace> portable_face;

bool bundled_label_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    if (!portable_face || ch < 0x20 || ch > 0xffff || (ch >= 0xd800 && ch <= 0xdfff)) return false;
    try {
        constexpr int width=ui::label_font_units;
        const auto glyph=portable_face->font.rasterize_pixels(ch,portable_face->em);
        const int x=4+glyph.x,y=portable_face->baseline+glyph.y;
        advance=(glyph.advance+32)/64;
        if (advance<1 || advance>width || x<0 || y<0 ||
            x+int(glyph.width)>width || y+int(glyph.height)>width) return false;
        tile.fill(0);
        for (unsigned row=0; row<glyph.height; ++row) {
            for (unsigned col=0; col<glyph.width; ++col) {
                const auto alpha=(glyph.alpha[std::size_t(row)*glyph.width+col]*15+127)/255;
                const auto px=x+col;
                tile[(y+row)*(width/2)+px/2]|=std::uint8_t(alpha<<((px&1)*4));
            }
        }
        return true;
    } catch (const std::exception &) {
        return false;
    }
}
#endif
bool bundled_label_glyph(char32_t ch,ui::LabelGlyph &out) {
    return label_renderer.glyph(ch,out);
}
#ifdef _WIN32
bool selected_dialogue_glyph(char32_t ch,ui::LabelGlyph &out) {
    return dialogue_renderer.glyph(ch,out);
}
#endif
ui::LabelRaster dialogue_raster(unsigned text) {
    if (ld32(text) != text-64+244 && translated_dialogue_font)
        return dialogue_font_override; // A refused face retains the normal translated tiles.
    return label_font;
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

void set_dialogue_font(const at1_text::NativeFontConfig &font) {
    translated_dialogue_font = font;
}

void prepare_label_font() {
    ++dialogue_ink_font_epoch;
    dialogue_cache.ink.reset();
    for(auto &proof:dialogue_cache.sources)proof.size=0;
    prepared_labels.clear();
    load_label_edits();
    at1_title_captions::raster=label_font;
    label_renderer.reset();
    dialogue_renderer.reset();
#ifdef _WIN32
    dialogue_font_override = nullptr;
    try {
        std::wstring exe(32768, L'\0');
        const auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
        if (!n || n >= exe.size()) throw std::runtime_error("cannot resolve native executable folder");
        exe.resize(n);
        const auto root = std::filesystem::path(exe).parent_path();
        const auto catalog = ::at1::font_profiles::load(root);
        auto font = catalog.find({})->config<at1_text::NativeFontConfig>(root);
        font.proportional = true;
        std::string error;
        if (fonts::prepare_label(font, error)) {
            if(!label_renderer.bind(bundled_label_outline,font.baseline*4))
                throw std::runtime_error("invalid native label renderer configuration");
            ui::LabelGlyph period;
            (void)bundled_label_glyph(U'.', period); // Realize the outline path before frame 1.
        } else {
            std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",error.c_str());
        }
        if (translated_dialogue_font && label_renderer.ready()) {
            const auto &picked = *translated_dialogue_font;
            if (picked.file == font.file && picked.face == font.face && picked.weight == font.weight &&
                picked.em == font.em && picked.baseline == font.baseline)
                dialogue_font_override = bundled_label_glyph;
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",e.what());
    }
    if (translated_dialogue_font && !dialogue_font_override) try {
        const auto &font = *translated_dialogue_font;
        std::string error;
        if (!fonts::prepare_label(font, error, fonts::LabelFont::translated_dialogue))
            throw std::runtime_error(error);
        if(!dialogue_renderer.bind(selected_dialogue_outline,font.baseline*4))
            throw std::runtime_error("invalid native dialogue renderer configuration");
        ui::LabelGlyph period;
        (void)selected_dialogue_glyph(U'.', period);
        dialogue_font_override = selected_dialogue_glyph;
    } catch (const std::exception &e) {
        dialogue_renderer.reset();
        std::fprintf(stderr,"[at1-ui] selected dialogue face refused: %s\n",e.what());
    }
#elif defined(__linux__) && defined(AT1_PC_FONT_SHA256)
    portable_face.reset();
    try {
        const auto root=std::filesystem::read_symlink("/proc/self/exe").parent_path();
        const auto catalog=::at1::font_profiles::load(root);
        const auto &profile=*catalog.find({});
        auto face=std::make_unique<const PortableLabelFace>(root/profile.file,profile.em,profile.baseline);
        if (!label_renderer.bind(bundled_label_outline,face->baseline))
            throw std::runtime_error("invalid portable label metrics");
        portable_face=std::move(face);
        ui::LabelGlyph period;
        if (!bundled_label_glyph(U'.',period))
            throw std::runtime_error("bundled label face refused the startup probe");
    } catch (const std::exception &e) {
        label_renderer.reset();
        portable_face.reset();
        std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",e.what());
    }
#endif
}

bool label_font_ready() {
    return label_font && (label_font!=bundled_label_glyph || label_renderer.ready());
}

} // namespace ps2::at1_ui_text
