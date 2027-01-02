#include "quickmenu.hpp"
#include "window/notification_text.hpp"
#include "ps2/utf8.hpp"

#include <algorithm>
#include <limits>
#include <string>

namespace quickmenu {
namespace {

GlyphProvider g_font = nullptr;
bool g_russian = false;
template<class Visit> void visit_text(std::string_view text,Visit &&visit) {
    for(std::size_t at=0;at<text.size();) {
        const auto scalar=::ps2::utf8::next(text,at);
        visit(scalar.valid?scalar.value:U'?');
        at+=scalar.bytes;
    }
}
const at1::native_ui::Glyph *find_glyph(char32_t scalar) {
    if (!g_font) return nullptr;
    if (const auto *glyph = g_font(scalar)) return glyph;
    return g_font(U'?');
}
int ui_width(std::string_view text, int divisor=1) {
    int width=0;
    visit_text(text,[&](char32_t ch) {
        const auto *glyph = find_glyph(ch);
        const int advance=glyph ? glyph->advance : 12;
        width+=std::min((advance+divisor-1)/divisor,std::numeric_limits<int>::max()-width);
    });
    return width;
}
struct Canvas {
    Picture &p;
    void ui_text(int x,int y,int s,std::string_view line,std::uint32_t color,int divisor=1) {
        visit_text(line,[&](char32_t ch) {
            const auto *glyph = find_glyph(ch);
            if (!glyph) {
                x+=((12+divisor-1)/divisor)*s;
                return;
            }
            const auto &g=*glyph;
            paint_glyph(p, x, y, 24, 24, divisor, s, color, [&](int px, int py) {
                const int byte = g.alpha4[py * 12 + px / 2];
                return ((px & 1) ? byte >> 4 : byte & 15) * 17;
            });
            x+=((g.advance+divisor-1)/divisor)*s;
        });
    }
};

} // namespace

void use_font(GlyphProvider font, bool russian) {
    g_font = font;
    g_russian = russian;
}
std::string_view player_text(std::string_view english, std::string_view russian) {
    return g_russian && !russian.empty() ? russian : english;
}

void draw_note(int window_width, int window_height, std::string_view text, Picture &out) {
    if (window_width<=0 || window_height<=0) {out={};return;}
    const int pad = 5;
    const int y=window_height/20;
    int divisor=g_russian && std::any_of(text.begin(),text.end(),[](unsigned char c){return c>=128;}) ? 1 : 3;
    // Keep the original size whenever it fits. Each smaller glyph grid
    // rounds advances separately, just as Canvas::ui_text does when painting.
    int units_w=0,units_h=0;
    for (;divisor<=3;++divisor) {
        units_h=2*pad+24/divisor;
        const int width=ui_width(text,divisor);
        if (width>window_width-units_h || units_h>window_height-y) continue;
        units_w=width+units_h;
        break;
    }
    // File diagnostics append unbounded paths and OS errors after ": ".
    // Keep the failure visible in fullscreen; the title and log retain the
    // full detail. Never cut a UTF-8 scalar or show only an ellipsis.
    std::string abbreviated;
    if (!units_w && units_h<=window_height-y && text.find(": ")!=text.npos) {
        divisor=3;
        const int dots=ui_width("...",divisor);
        const int available=window_width-units_h-dots;
        int width=0;
        std::size_t at=0;
        while (at<text.size()) {
            const auto bytes=::ps2::utf8::next(text,at).bytes;
            const int advance=ui_width(text.substr(at,bytes),divisor);
            if (advance>available-width) break;
            width+=advance;
            at+=bytes;
        }
        if (at && at>=text.find(' ')) {
            abbreviated=text.substr(0,at);
            abbreviated+="...";
            text=abbreviated;
            units_w=width+dots+units_h;
        }
    }
    if (!units_w) {out={};return;}
    const int s = note_scale(window_width, window_height, units_w, units_h);
    out.panel(window_width,window_height,units_w,units_h,s);
    Canvas c{out};
    c.ui_text(pad*s,pad*s,s,text,kTitle,divisor);
}

}  // namespace quickmenu
