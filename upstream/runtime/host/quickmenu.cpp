#include "quickmenu.hpp"
#include "at1_utf8.hpp"

#include <algorithm>
#include <limits>

namespace quickmenu {
namespace {

GlyphProvider g_font = nullptr;
bool g_russian = false;
template<class Visit> void visit_text(std::string_view text,Visit &&visit) {
    for(std::size_t at=0;at<text.size();) {
        const auto scalar=at1::utf8::next(text,at);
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
constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
constexpr std::uint32_t kPanel = rgba(12, 14, 20, 215), kFrame = rgba(96, 104, 124, 255), kTitle = rgba(240, 200, 110, 255);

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
            for(int row=0;row<24/divisor;++row)for(int col=0;col<24/divisor;++col){
                unsigned coverage = 0;
                for (int dy=0;dy<divisor;++dy) for (int dx=0;dx<divisor;++dx) {
                    const int px=col*divisor+dx, py=row*divisor+dy;
                    const int byte=g.alpha4[py*12+px/2];
                    coverage += (px&1) ? byte>>4 : byte&15;
                }
                const int alpha=int(coverage*17)/(divisor*divisor);
                if(!alpha)continue;
                for(int dy=0;dy<s;++dy)for(int dx=0;dx<s;++dx){
                    const int px=x+col*s+dx,py=y+row*s+dy;if(px<0||px>=p.width||py<0||py>=p.height)continue;
                    auto &dest=p.rgba[py*p.width+px];
                    const unsigned a=unsigned(alpha)*(color>>24)/255,da=dest>>24,outa=a+da*(255-a)/255;
                    std::uint32_t out=outa<<24;
                    for(int shift:{0,8,16}){const unsigned src=(color>>shift)&255,dst=(dest>>shift)&255;
                        out|=(outa?(src*a+dst*da*(255-a)/255)/outa:0)<<shift;}
                    dest=out;
                }
            }
            x+=((g.advance+divisor-1)/divisor)*s;
        });
    }

    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        if (x0 >= x1) return;
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
};

int fit_panel(int width,int height,int units_w,int units_h,int max_scale) noexcept {
    if (width <= 0 || height <= 0 || units_w <= 0 || units_h <= 0) return 0;
    return std::min({width / units_w,height / units_h,max_scale});
}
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
    if (!units_w) {out={};return;}
    const int s = std::max(1,std::min(window_height/240,
        fit_panel(int(std::int64_t(window_width)*9/10),window_height-y,units_w,units_h,6)));
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = y;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    const int frame = std::max(1, s / 2);
    c.fill(0, 0, out.width, frame, kFrame);
    c.fill(0, out.height - frame, out.width, frame, kFrame);
    c.fill(0, 0, frame, out.height, kFrame);
    c.fill(out.width - frame, 0, frame, out.height, kFrame);
    c.ui_text(pad*s,pad*s,s,text,kTitle,divisor);
}

}  // namespace quickmenu
