#include "at1_texture_labels.hpp"
#include "at1_battle_commands.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_battle_hud.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_names.hpp"
#include "at1_battle_text.hpp"
#include "at1_caption_geometry.hpp"
#include "at1_caption_image.hpp"
#include "at1_enemy_name_captions.hpp"
#include "at1_map_captions.hpp"
#include "at1_pc_caption_font.hpp"
#include "at1_result_captions.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_utf8.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace ps2::at1_texture_labels {
namespace {
namespace ui = at1::native_ui;
namespace material = ::at1::battle_materials;
namespace map_label = ::at1::map_captions;
namespace enemy_label = ::at1::enemy_name_captions;
namespace result_label = ::at1::result_captions;
struct Label {
    std::uint32_t sprite{}, fill{}, outline{};
    int preferred{}, minimum{}, stroke{}, align{}, padding{}, spacing{}, width{}, height{};
    unsigned preset{}, layout{};
    ui::Canvas prepared;
    std::u32string text;
};
// Accessed only on the EE execution thread. Immutable after first opt-in load;
// native_ui publishes/copies each complete owned canvas synchronously.
struct DenseGlyph {
    int x{}, y{}, advance{}; unsigned width{}, height{};
    std::vector<std::uint8_t> alpha;
};
struct Face { unsigned em{}; int ascent{}, descent{}; std::vector<DenseGlyph> glyphs; };
struct State { bool attempted{}, ready{}, shared_titles{}; std::vector<Face> faces; std::array<std::uint8_t, 32> profile{}; std::vector<Label> labels; } state;
Counters stats;
struct Font { ui::Raster raster{}; unsigned em{}; } caption_font;
bool span(std::uint32_t a, std::size_t n) { return a >= 0x100000 && n <= kRamSize && a <= kRamSize - n; }
template<class T> T read(std::uint32_t a) { return ps2::load<T>(PS2_RAM + a); }
void require(bool b, const char *why) { if (!b) throw std::runtime_error(why); }
std::u32string utf8(std::span<const std::uint8_t> b) {
    std::u32string result;
    const auto status=::at1::utf8::decode(
        std::string_view(reinterpret_cast<const char*>(b.data()),b.size()),120,result);
    require(status!=::at1::utf8::Error::encoding,"label UTF-8 scalar encoding");
    require(status==::at1::utf8::Error::none,"label length");
    for (auto c : result) {
        require(c == U'\n' || (c >= 32 && c <= 126) || (c >= U'А' && c <= U'я') || c == U'Ё' || c == U'ё', "unsupported native label glyph/control");
    }
    require(!result.empty() && result.size() <= 120, "label length");
    require(result.front() != U'\n' && result.back() != U'\n' && result.find(U"\n\n") == std::u32string::npos &&
        std::count(result.begin(), result.end(), U'\n') < 4, "label line grammar");
    return result;
}
bool same(const Binding &b) { return state.ready && state.profile == b.profile_sha256; }
bool shared_titles(const Binding &b) { return b.shared_title_layout && state.shared_titles && same(b); }
bool resident(const Binding &b) {
    for (const auto &g : b.guards)
        if (!span(g.address, g.bytes.size()) || !std::equal(g.bytes.begin(), g.bytes.end(), PS2_RAM + g.address)) return false;
    return !b.guards.empty();
}
constexpr std::array<std::uint8_t, 32> caption_font_sha{0x7b,0x5a,0x0e,0x6d,0x88,0x69,0x6e,0x43,0xe9,0x5f,0x63,0x20,0x61,0x39,0x08,0xe5,0x3d,0x36,0xad,0x85,0x4b,0x4a,0x18,0xe4,0xa1,0xb8,0xd1,0xc1,0x9f,0xdb,0xf1,0xfe};
constexpr int menu_min_ink_width_percent = 70;
constexpr unsigned scalar(unsigned index) {
    return index < 95 ? index + 32 : index == 95 ? 0x401 : index < 160 ? 0x410 + index - 96 : 0x451;
}
std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
    std::uint32_t crc=0xffffffffu;
    for (auto b:bytes) { crc^=b; for (unsigned i=0;i<8;++i) crc=(crc>>1)^(0xedb88320u & (0u-(crc&1u))); }
    return ~crc;
}
int glyph_index(char32_t c) {
    if (c >= 32 && c <= 126) return int(c - 32);
    if (c == U'Ё') return 95;
    if (c >= U'А' && c <= U'я') return int(c - U'А') + 96;
    return c == U'ё' ? 160 : -1;
}
std::array<ui::Glyph,161> pc_font;
bool pc_glyph(char32_t scalar, ui::Glyph &out) {
    const int index=glyph_index(scalar);
    if(index<0) return false;
    out=pc_font[unsigned(index)]; return true;
}
void prepare_pc_font() {
    const auto face=std::find_if(state.faces.begin(),state.faces.end(),
        [](const auto &f){return f.em==at1::pc_caption_font::source_em;});
    if(face==state.faces.end() || face->glyphs.size()!=161) return;
    try {
        std::array<ui::Glyph,161> next;
        for(unsigned i=0;i<161;++i)
            if(!at1::pc_caption_font::convert(face->glyphs[i],next[i])) return;
        pc_font=std::move(next);
        ui::pc_caption_rasterizer.store(pc_glyph,std::memory_order_release);
        std::fprintf(stderr,"[at1-native-ui] PC font: authenticated em19 caption catalog; complete ASCII/Russian 96px atlas\n");
    } catch(const std::bad_alloc &) {
        std::fprintf(stderr,"[at1-native-ui] PC high atlas unavailable; using complete platform font\n");
    }
}
// This is the caption provider, not the System/GDI alpha4 callback. Font assets
// are exact-size FreeType contours; no upsampling of a 24px bitmap tile.
const DenseGlyph *glyph(const Face &face, char32_t c) {
    const int index = glyph_index(c);
    return index >= 0 && std::size_t(index) < face.glyphs.size() ? &face.glyphs[std::size_t(index)] : nullptr;
}
using Mask = std::vector<std::uint8_t>;
Mask dilate(const Mask &ink, int w, int h, int radius) {
    Mask out(ink.size());
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        unsigned a = 0;
        for (int dy = -radius; dy <= radius; ++dy) for (int dx = -radius; dx <= radius; ++dx) {
            if (dx*dx+dy*dy > radius*radius || x+dx < 0 || x+dx >= w || y+dy < 0 || y+dy >= h) continue;
            a = std::max(a, unsigned(ink[std::size_t(y+dy)*w+x+dx]));
        }
        out[std::size_t(y)*w+x] = std::uint8_t(a);
    }
    return out;
}
Mask shadow(const Mask &rim, int w, int h) {
    // Gaussian sigma=1 dense sample = .25 source px; bounded support +/-3.
    std::array<double, 7> kernel{}; double sum = 0;
    for (int i=-3; i<=3; ++i) { kernel[std::size_t(i+3)] = std::exp(-.5*i*i); sum += kernel[std::size_t(i+3)]; }
    for (auto &v:kernel) v /= sum;
    std::vector<double> tmp(rim.size()); Mask out(rim.size());
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x)
        for (int i=-3; i<=3; ++i) if (x+i>=0 && x+i<w && y>=2)
            tmp[std::size_t(y)*w+x] += kernel[std::size_t(i+3)]*rim[std::size_t(y-2)*w+x+i];
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        double a=0; for (int i=-3; i<=3; ++i) if (y+i>=0 && y+i<h) a += kernel[std::size_t(i+3)]*tmp[std::size_t(y+i)*w+x];
        out[std::size_t(y)*w+x] = std::uint8_t(std::lround(a));
    }
    return out;
}
std::uint32_t over(std::uint32_t dst, std::array<int,3> rgb, unsigned a) {
    const auto da = dst >> 24, remainder = (da*(255-a)+127)/255, alpha = a+remainder;
    if (!alpha) return 0;
    std::uint32_t out = alpha << 24;
    for (unsigned c=0; c<3; ++c) out |= ((unsigned(rgb[c])*a+(dst>>(c*8)&255)*remainder+alpha/2)/alpha) << (c*8);
    return out;
}
struct CaptionMetrics { int inset, tracking; bool fit_width; };
constexpr CaptionMetrics caption_metrics(CaptionStyle style) {
    switch (style) {
    case CaptionStyle::menu: return {16, 8, true};
    case CaptionStyle::status_gradient: return {10, 8, true};
    case CaptionStyle::status_neutral: return {9, 8, true};
    case CaptionStyle::system_option: return {12, 6, true};
    case CaptionStyle::save_empty: return {0, 28, false};
    case CaptionStyle::formation: return {12, 8, true};
    case CaptionStyle::shop_category: return {8, 6, true};
    case CaptionStyle::command: return {16, 3, false};
    case CaptionStyle::result_name: case CaptionStyle::result_recovery: return {4, 6, false};
    case CaptionStyle::charge_harmony: case CaptionStyle::charge_boost: return {16, 8, true};
    case CaptionStyle::charge_level: return {8, 6, true};
    case CaptionStyle::enemy_name: return {9, 1, true};
    default: return {16, 8, false};
    }
}
constexpr std::uint32_t critical_status_sprite=0x411e0c, burst_speed_status_sprite=0x411e84;
bool status_caption_sprite(std::uint32_t sprite) {
    return sprite==critical_status_sprite || sprite==burst_speed_status_sprite;
}
bool status_caption_widget(std::uint32_t widget,std::uint32_t sprite) {
    return sprite==critical_status_sprite ? widget==0x41a540 || widget==0x4235a0 || widget==0x424140 :
                                            widget==0x423a20;
}
constexpr bool is_map_style(CaptionStyle style) {
    return style == CaptionStyle::map_place || style == CaptionStyle::map_selected || style == CaptionStyle::map_town;
}
constexpr bool is_result_style(CaptionStyle style) {
    return style == CaptionStyle::result_name || style == CaptionStyle::result_recovery;
}
bool outline_a(const Label &l, const std::vector<Face> &faces, ui::Canvas &canvas,
               int *baseline=nullptr, CaptionStyle style=CaptionStyle::menu) {
    if(baseline) *baseline=-1;
    const auto [inset, tracking, fit_width]=caption_metrics(style);
    const int minimum_ink_width=style==CaptionStyle::shop_category ? 55 : menu_min_ink_width_percent;
    const bool status_gradient=style==CaptionStyle::status_gradient;
    const bool blue_gradient=style==CaptionStyle::menu || status_gradient;
    const bool charge=style==CaptionStyle::charge_harmony || style==CaptionStyle::charge_boost || style==CaptionStyle::charge_level;
    const auto charge_top=style==CaptionStyle::charge_harmony ? std::array{255,242,255} :
        style==CaptionStyle::charge_boost ? std::array{243,224,255} : std::array{255,212,182};
    const auto charge_bottom=style==CaptionStyle::charge_harmony ? std::array{244,36,207} :
        style==CaptionStyle::charge_boost ? std::array{164,0,230} : std::array{211,21,5};
    const auto charge_edge=style==CaptionStyle::charge_harmony ? std::array{220,0,133} :
        style==CaptionStyle::charge_boost ? std::array{106,0,148} : std::array{123,10,5};
    const auto blue_top=status_gradient ? std::array{105,119,144} : std::array{106,119,145};
    const auto blue_bottom=status_gradient ? std::array{29,43,88} : std::array{48,62,102};
    const auto blue_rim=status_gradient ? std::array{212,220,243} : std::array{212,219,242};
    for (int em=l.preferred; em>=l.minimum; --em) {
        const auto face=std::find_if(faces.begin(),faces.end(),[&](const auto &f){return f.em==unsigned(em);});
        if (face==faces.end()) return false;
        struct Placed { const DenseGlyph *g; int x; };
        std::vector<Placed> placed;
        int left=100000,right=-1,top=100000,bottom=-1;
        int pen25=400; // exact /25 dense-pixel units: space=.28em
        for (auto c:l.text) {
            const auto g=glyph(*face,c); if (!g || c==U'\n') return false;
            if (c==U' ') { pen25 += em*28; continue; }
            const int x=(pen25+100+12)/25;
            placed.push_back({g,x});
            left=std::min(left,x); right=std::max(right,x+int(g->width));
            top=std::min(top,g->y); bottom=std::max(bottom,g->y+int(g->height));
            pen25 += (int(g->width)+tracking)*25;
            if (pen25>8192*25) return false;
        }
        if (placed.empty()) return false;
        const int source_width=right-left,bh=bottom-top;
        const int cw=l.width*4,ch=l.height*4;
        constexpr auto command_percent=at1::battle_commands::ink_width_percent;
        int bw=source_width;
        if (style==CaptionStyle::command) {
            bw=(source_width*int(command_percent)+99)/100;
        } else if (fit_width) {
            bw=std::min(source_width,cw-2*inset-8*l.padding);
            if (100*bw<minimum_ink_width*source_width) continue;
        }
        const int w=bw+2*inset,h=bh+2*inset;
        if (w+8*l.padding>cw || h+8*l.padding>ch) continue;
        Mask body(std::size_t(source_width)*bh),ink(std::size_t(w)*h);
        for (const auto &p:placed) for (unsigned y=0;y<p.g->height;++y) for (unsigned x=0;x<p.g->width;++x) {
            auto &a=body[std::size_t(p.g->y-top+int(y))*source_width+p.x-left+x];
            a=std::max(a,p.g->alpha[std::size_t(y)*p.g->width+x]);
        }
        // Fit one complete upright run before drawing the original rim.
        // Battle commands retain their fixed width ratio and shared baseline.
        const double step=style==CaptionStyle::command ? 100.0/command_percent : double(source_width)/bw;
        for (int y=0;y<bh;++y) {
            const auto body_row=body.begin()+std::size_t(y)*source_width;
            const auto ink_row=ink.begin()+std::size_t(y+inset)*w+inset;
            if (step==1.0) {
                std::copy_n(body_row,bw,ink_row);
                continue;
            }
            for (int x=0;x<bw;++x) {
                const double x0=x*step,x1=(x+1)*step;
                double a=0;
                for(int sx=int(x0);sx<int(std::ceil(x1)) && sx<source_width;++sx) {
                    a+=body_row[sx]*(std::min(x1,double(sx+1))-std::max(x0,double(sx)));
                }
                ink_row[x]=std::uint8_t(std::clamp(std::lround(a/step),0l,255l));
            }
        }
        // Apply a thinner circular rim after condensing the ink; keep
        // the common vertical bearing and original command palette.
        const int radius = style == CaptionStyle::command ? at1::battle_commands::outline_dense :
            style == CaptionStyle::map_town ? 10 :
            (style == CaptionStyle::stat || style == CaptionStyle::status_neutral) ? 8 :
            (style == CaptionStyle::map_selected || style == CaptionStyle::system_option ||
             style == CaptionStyle::enemy_name) ? 6 :
            style == CaptionStyle::shop_category ? 5 : 4;
        const auto rim=style == CaptionStyle::save_empty || is_result_style(style) ? Mask{} : dilate(ink,w,h,radius);
        const auto dark=(style == CaptionStyle::formation || style == CaptionStyle::enemy_name) ? dilate(ink,w,h,8) :
            blue_gradient ? dilate(ink,w,h,5) : Mask{};
        const auto shade=blue_gradient || style == CaptionStyle::heading ||
            style == CaptionStyle::system_option ? shadow(rim,w,h) : Mask{};
        const int free=cw-w-8*l.padding;
        const int ox=4*l.padding+(l.align==1 ? free/2 : l.align==2 ? free : 0),oy=(ch-h)/2;
        canvas.width=unsigned(l.width); canvas.height=unsigned(l.height); canvas.raster_scale=4;
        canvas.rgba.assign(std::size_t(cw)*ch,0);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const auto i=std::size_t(y)*w+x;
            // Battle commands have a flat blue-violet body and translucent
            // white outline in all ten original AT_RING_MOJI rows. Keep this
            // separate from the accepted gradient/shadow menu-title profile.
            auto pixel=std::uint32_t{};
            if (style == CaptionStyle::command) {
                pixel=over(0,{255,255,255},(unsigned(rim[i])*175+127)/255);
                pixel=over(pixel,{81,81,120},ink[i]);
            } else if (style == CaptionStyle::heading) {
                pixel=over(0,{0,0,0},(unsigned(shade[i])*95+127)/255);
                pixel=over(pixel,{132,70,254},rim[i]);
                pixel=over(pixel,{248,231,255},ink[i]);
            } else if (style == CaptionStyle::stat || style == CaptionStyle::status_neutral) {
                pixel=over(0,{50,50,50},rim[i]);
                pixel=over(pixel,{255,255,255},ink[i]);
            } else if (style == CaptionStyle::enemy_name) {
                pixel=over(0,{2,2,2},(unsigned(dark[i])*182+127)/255);
                pixel=over(pixel,{128,101,227},rim[i]);
                pixel=over(pixel,{241,241,254},ink[i]);
            } else if (style == CaptionStyle::system_option) {
                pixel=over(0,{1,1,1},(unsigned(shade[i])*190+127)/255);
                pixel=over(pixel,{255,255,255},rim[i]);
                pixel=over(pixel,{65,66,107},ink[i]);
            } else if (style == CaptionStyle::save_empty) {
                // The original empty-slot lettering uses a thin single stroke.
                // Remove half a source pixel from the dense contour edges.
                unsigned thin=0;
                if (x>=2 && x+2<w && y>=2 && y+2<h)
                    thin=std::min({ink[i],ink[i-2],ink[i+2],ink[i-2*w],ink[i+2*w],
                        ink[i-w-1],ink[i-w+1],ink[i+w-1],ink[i+w+1]});
                const auto coverage=std::max(thin,unsigned(ink[i])/5); // antialiasing and small punctuation
                pixel=over(0,{240,240,240},(coverage*244+127)/255);
            } else if (style == CaptionStyle::formation) {
                pixel=over(0,{0,0,0},dark[i]);
                pixel=over(pixel,{155,155,176},rim[i]);
                pixel=over(pixel,{124,125,152},ink[i]);
            } else if (style == CaptionStyle::shop_category) {
                pixel=over(0,{121,100,255},rim[i]);
                pixel=over(pixel,{255,255,255},ink[i]);
            } else if (charge) {
                const int span=std::max(1,bh-1), top_weight=std::clamp(bh-1-(y-inset),0,span);
                std::array<int,3> fill{};
                for (unsigned c=0;c<fill.size();++c)
                    fill[c]=(charge_top[c]*top_weight+charge_bottom[c]*(span-top_weight))/span;
                pixel=over(0,charge_edge,rim[i]);
                pixel=over(pixel,fill,ink[i]);
            } else if (style == CaptionStyle::map_place) {
                pixel=over(0,{74,34,182},rim[i]);
                pixel=over(pixel,{255,255,255},ink[i]);
            } else if (is_result_style(style)) {
                const auto color=style==CaptionStyle::result_name ? std::array{255,255,255} : std::array{52,229,180};
                pixel=over(0,color,ink[i]);
            } else if (style == CaptionStyle::map_selected || style == CaptionStyle::map_town) {
                const bool town=style==CaptionStyle::map_town;
                const int span=std::max(1,bh-1), top_weight=std::clamp(bh-1-(y-16),0,span);
                const std::array<int,3> top_color=town ? std::array{78,74,156} : std::array{197,193,237};
                const std::array<int,3> bottom_color=town ? std::array{12,8,74} : std::array{175,178,249};
                std::array<int,3> fill{};
                for (unsigned c=0;c<3;++c)
                    fill[c]=(top_color[c]*top_weight+bottom_color[c]*(span-top_weight))/span;
                pixel=over(0,town ? std::array{255,255,255} : std::array{1,1,1},rim[i]);
                pixel=over(pixel,fill,ink[i]);
            } else {
                pixel=over(0,{2,6,14},(unsigned(shade[i])*64+127)/255);
                pixel=over(pixel,{33,46,89},(unsigned(dark[i])*64+127)/255);
                pixel=over(pixel,blue_rim,rim[i]);
                const double t=std::clamp(double(y-inset)/std::max(1,bh-1),0.,1.);
                std::array<int,3> fill{};
                for (unsigned c=0;c<fill.size();++c)
                    fill[c]=int(std::nearbyint(blue_top[c]*(1-t)+blue_bottom[c]*t));
                pixel=over(pixel,fill,ink[i]);
            }
            // Exactly once, after layered alpha composition: straight RGB and
            // native GS alpha0..128. No /128 blend on a 0..255 opacity.
            pixel=(pixel&0xffffffu)|((((pixel>>24)*128+127)/255)<<24);
            canvas.rgba[std::size_t(y+oy)*cw+x+ox]=pixel;
        }
        if(baseline) *baseline=oy+inset-top;
        return true;
    }
    return false;
}

const ui::Canvas *prepare_enemy_name(unsigned index,const enemy_label::Caption &source) {
    static std::array<ui::Canvas,enemy_label::captions.size()> prepared;
    auto &canvas=prepared[index];
    if (canvas.width) return &canvas;
    Label label;
    label.text=source.text;
    label.width=enemy_label::width_limit;
    label.height=int(source.height);
    label.preferred=14;
    label.minimum=11;
    if (!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::enemy_name)) return nullptr;
    enemy_label::trim_to_ink(canvas,source.width);
    return &canvas;
}

// Supplementary battle captions share the authenticated native font catalog.
struct BattleCaptions {
    bool attempted{}, commands_ready{}, names_ready{};
    std::array<Label,10> commands;
    std::array<Label,8> names;
    Label headings;
    std::array<Label,2> stats;
} battle;

bool paint_battle_label(std::u32string_view text, int width, int height, CaptionStyle style, ui::Canvas &canvas) {
    Label label;
    label.text = text;
    label.width = width;
    label.height = height;
    const bool centered=style == CaptionStyle::stat || is_map_style(style) || style==CaptionStyle::result_recovery;
    label.align = centered ? 1 : 0;
    for (auto face = state.faces.rbegin(); face != state.faces.rend(); ++face) {
        if (face->em > 24) continue;
        label.preferred = label.minimum = int(face->em);
        if (outline_a(label,state.faces,canvas,nullptr,style)) return true;
    }

    // The installed catalog need not have an authored face small enough for
    // these slots. Rasterize with its verified em24 face and reduce both axes
    // by the same ratio using alpha-weighted box coverage.
    label.preferred = label.minimum = 24;
    label.width = 432;
    label.height = 64;
    label.align = 0;
    ui::Canvas source;
    if (!outline_a(label,state.faces,source,nullptr,style)) return false;
    const int source_width = int(source.width)*4, source_height = int(source.height)*4;
    int left=source_width, right=0, top=source_height, bottom=0;
    for (int y=0; y<source_height; ++y) for (int x=0; x<source_width; ++x) {
        if (!(source.rgba[y*source_width+x]>>24)) continue;
        left=std::min(left,x); right=std::max(right,x+1);
        top=std::min(top,y); bottom=std::max(bottom,y+1);
    }
    if (right<=left || bottom<=top) return false;
    const int cw=width*4,ch=height*4;
    const double fit=std::min(double(cw-8)/(right-left),double(ch-8)/(bottom-top));
    const double ratio=is_map_style(style) || is_result_style(style) ? std::min(1.0,fit) : fit;
    if (ratio<0.28 || ratio>1.0) return false;
    const int w=std::min(cw-8,int(std::ceil((right-left)*ratio)));
    const int h=std::min(ch-8,int(std::ceil((bottom-top)*ratio)));
    const int ox=centered ? (cw-w)/2 : 4, oy=(ch-h)/2;
    const double step = 1.0/ratio;
    canvas = {0,0,unsigned(width),unsigned(height),{},4};
    canvas.rgba.assign(std::size_t(cw)*ch,0);
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        const double x0=x*step, x1=(x+1)*step, y0=y*step, y1=(y+1)*step;
        double alpha=0;
        std::array<double,3> rgb{};
        for (int sy=int(y0); sy<std::ceil(y1) && top+sy<bottom; ++sy)
            for (int sx=int(x0); sx<std::ceil(x1) && left+sx<right; ++sx) {
                const double wx=std::min(x1,double(sx+1))-std::max(x0,double(sx));
                const double wy=std::min(y1,double(sy+1))-std::max(y0,double(sy));
                const auto pixel=source.rgba[(top+sy)*source_width+left+sx];
                const double a=(pixel>>24)*wx*wy;
                alpha+=a;
                for(unsigned c=0;c<3;++c) rgb[c]+=((pixel>>(8*c))&255)*a;
            }
        const auto a=std::uint32_t(std::clamp(std::lround(alpha*ratio*ratio),0l,128l));
        if (!a) continue;
        auto &dest=canvas.rgba[(y+oy)*cw+x+ox];
        dest=a<<24;
        for(unsigned c=0;c<3;++c)
            dest|=std::uint32_t(std::clamp(std::lround(rgb[c]/alpha),0l,255l))<<(8*c);
    }
    return true;
}
bool paint_battle_headings(std::u32string_view reyvateil, std::u32string_view commands, ui::Canvas &canvas,
                           const at1::ui_layout::Headings &profile=at1::ui_layout::battle_headings) {
    constexpr auto slot=material::slots[material::headings];
    constexpr unsigned width=slot.width, height=slot.height, scale=4;
    if(profile.top_width<=0 || profile.top_height<=0 || profile.top_width>int(width) ||
       profile.top_height>int(height) || profile.bottom_x<0 || profile.bottom_x>=int(width) ||
       profile.bottom_y<0 || profile.bottom_y>=int(height) || profile.bottom_width<=0 || profile.bottom_height<=0 ||
       profile.bottom_width>int(width)-profile.bottom_x || profile.bottom_height>int(height)-profile.bottom_y ||
       (profile.bottom_x<profile.top_width && profile.bottom_y<profile.top_height)) return false;
    ui::Canvas top, bottom;
    if (!paint_battle_label(reyvateil,profile.top_width,profile.top_height,CaptionStyle::heading,top) ||
        !paint_battle_label(commands,profile.bottom_width,profile.bottom_height,CaptionStyle::heading,bottom)) return false;
    canvas = {0,0,width,height,{},scale};
    canvas.rgba.assign(std::size_t(width) * height * scale * scale,0);
    for (unsigned y=0; y<top.height*scale; ++y)
        std::copy_n(top.rgba.data()+y*top.width*scale,top.width*scale,canvas.rgba.data()+y*width*scale);
    for (unsigned y=0; y<bottom.height*scale; ++y)
        std::copy_n(bottom.rgba.data()+y*bottom.width*scale,bottom.width*scale,
                    canvas.rgba.data()+(profile.bottom_y*scale+y)*width*scale+profile.bottom_x*scale);
    return true;
}
// Build the complete command family before publishing any of it. A too-wide
// edit reuses its canonical word at the SAME profile; the other edited rows
// remain effective. If the canonical face/profile cannot render all ten,
// report a preparation error for the complete family.
bool prepare_command_family(const at1::battle_text::Table &words,std::array<Label,10> &out) {
    std::array<Label,10> next;
    const auto render_word=[](std::u32string_view text,ui::Canvas &result) {
        Label l;l.text=text;l.preferred=l.minimum=at1::ui_layout::battle_source_em;
        l.width=256;l.height=40;l.align=1;
        ui::Canvas source;int baseline=-1;
        if(!outline_a(l,state.faces,source,&baseline,CaptionStyle::command) || baseline<0)return false;
        const auto render=[&](std::u32string_view,ui::Canvas &canvas){canvas=std::move(source);return true;};
        return at1::battle_commands::prepare(text,render,result,baseline);
    };
    for(unsigned i=0;i<next.size();++i) {
        const auto canonical=at1::battle_commands::captions[i];
        const auto text=at1::battle_text::text_or(words.commands[i],canonical);
        if(!render_word(text,next[i].prepared)) {
            if(text==canonical || !render_word(canonical,next[i].prepared)) {
                std::fprintf(stderr,"[at1-battle-text] command family refused: %.*s; original atlas retained for all commands\n",
                    int(at1::battle_text::command_ids[i].size()),at1::battle_text::command_ids[i].data());
                return false;
            }
            std::fprintf(stderr,"[at1-battle-text] %.*s edit does not fit; canonical command at shared font size retained\n",
                int(at1::battle_text::command_ids[i].size()),at1::battle_text::command_ids[i].data());
        }
        next[i].preset=1;
    }
    out=std::move(next);
    return true;
}
// EE and render owners may finish initialization in either order. Font
// preparation is one-shot, but material publication must not be lost when
// the catalog or GPU becomes ready after the font.
void publish_battle_materials() {
    if(!material::active || std::atomic_load(&material::materials))return;
    try {
        auto ready = std::make_shared<material::Materials>();
        for (unsigned i=0;i<battle.commands.size();++i)
            ready->rows[material::commands+i]=battle.commands[i].prepared;
        for (unsigned i=0;i<battle.names.size();++i)
            ready->rows[material::names+i]=battle.names[i].prepared;
        ready->rows[material::headings]=battle.headings.prepared;
        for (unsigned i=0;i<battle.stats.size();++i)
            ready->rows[material::stats+i]=battle.stats[i].prepared;
        std::atomic_store(&material::materials,std::shared_ptr<const material::Materials>(std::move(ready)));
    } catch (const std::bad_alloc &) { /* Retry publication on the next admitted owner. */ }
}
void prepare_battle_captions() {
    if(!state.ready)return;
    if(battle.attempted){publish_battle_materials();return;}
    battle.attempted=true;
    const auto face=std::find_if(state.faces.begin(),state.faces.end(),[](const auto &f){return f.em==at1::ui_layout::battle_source_em;});
    if(face==state.faces.end())return;
    const auto path=os::env("PS2_AT1_BATTLE_TEXT");
    const at1::battle_text::Table empty_words;
    const at1::battle_text::Table *loaded_words = nullptr;
    if(!path.empty()) {
        try { loaded_words=&at1::battle_text::load_runtime(os::path(path)); }
        catch(const std::exception &e) {
            std::fprintf(stderr,"[at1-battle-text] %s; original sprites retained\n",e.what());return;
        }
        std::fprintf(stderr,"[at1-battle-text] loaded editable captions\n");
    }
    const auto &battle_words = loaded_words ? *loaded_words : empty_words;
    const auto warn_fit=[](std::string_view id) {
        std::fprintf(stderr,"[at1-battle-text] %.*s does not fit its game slot; original sprite retained\n",
                     int(id.size()),id.data());
    };
    if(os::env("PS2_AT1_NATIVE_BATTLE_NAMES")=="1") {
        std::array<std::u32string_view,std::size(at1::battle_names::names)> names;
        for(unsigned i=0;i<names.size();++i)
            names[i]=at1::battle_text::text_or(battle_words.names[i],at1::battle_names::names[i]);
        for(unsigned i=0;i<names.size();++i) {
            auto &row=battle.names[i];
            if(!at1::battle_names::render(i,names,[&](char32_t c){return glyph(*face,c);},row.prepared))
                warn_fit(at1::battle_text::name_ids[i]);
            else {
                row.preset=1;
                battle.names_ready=true;
            }
        }
    }
    if (os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS")=="1") {
        const auto first = at1::battle_text::text_or(battle_words.headings[0],U"Рейватель");
        const auto second = at1::battle_text::text_or(battle_words.headings[1],U"Команды");
        if (paint_battle_headings(first,second,battle.headings.prepared)) battle.headings.preset = 1;
        else warn_fit("battle headings");
    }
    if (os::env("PS2_AT1_NATIVE_BATTLE_STATS")=="1") {
        constexpr std::u32string_view labels[] = {U"HP",U"MP"};
        const auto catalog = material::active ? std::atomic_load(&material::sources) : nullptr;
        const auto glyphs = catalog ? at1::battle_glyphs::find_atlas(*catalog) : std::nullopt;
        for (unsigned i=0; i<2; ++i) {
            const auto text = at1::battle_text::text_or(battle_words.stats[i],labels[i]);
            // The original sheet already contains these labels. Keep its
            // raster and sampling path unless the player actually edits one.
            if (text == labels[i]) continue;
            auto &canvas = battle.stats[i].prepared;
            if (glyphs && at1::battle_glyphs::render_stat(*glyphs,text,material::stats+i,canvas)) {
                battle.stats[i].preset = 1;
                continue;
            }
            // Other Unicode strings use the admitted battle face.
            const auto &slot=material::slots[material::stats+i];
            if (paint_battle_label(text,slot.width,slot.height,CaptionStyle::stat,canvas))
                battle.stats[i].preset = 1;
            else warn_fit(at1::battle_text::stat_ids[i]);
        }
    }
    if(os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS")=="1")
        battle.commands_ready=prepare_command_family(battle_words,battle.commands);
    publish_battle_materials();
}
bool battle_command_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    if(!battle.commands_ready || seam!=0x118b58 || widget!=0x4a39a8 || !span(sp,2320))return false;
    constexpr std::array<std::uint8_t,48> original_widget{
        48,222,73,0,24,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,232,182,148,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,
    };
    for(unsigned i=0;i<48;++i) if(i!=8 && i!=9 && PS2_RAM[widget+i]!=original_widget[i])return false;
    constexpr std::array<std::uint8_t,200> sprites{
        22,3,0,0,0,0,90,0,22,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,23,0,90,0,45,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,46,0,90,0,68,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,69,0,90,0,91,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,92,0,90,0,114,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,115,0,90,0,137,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,138,0,90,0,160,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,161,0,90,0,183,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,184,0,90,0,206,0,91,0,23,0,0,0,0,0,0,0,
        22,3,0,0,207,0,90,0,229,0,91,0,23,0,0,0,0,0,0,0,
    };
    constexpr std::array<std::uint8_t,108> caller{
        224,255,189,39,0,0,176,255,8,0,177,255,16,0,178,255,24,0,191,255,
        45,144,128,0,13,0,175,144,13,0,224,17,45,136,160,0,74,0,16,60,
        120,57,16,38,145,234,10,12,45,32,160,0,56,0,2,166,80,4,38,142,
        60,255,198,36,84,4,39,142,230,255,231,36,0,0,68,142,24,100,4,12,
        45,40,0,2,0,0,176,223,8,0,177,223,16,0,178,223,24,0,191,223,
        8,0,224,3,32,0,189,39,
    };
    return std::equal(sprites.begin(),sprites.end(),PS2_RAM+0x49de30) &&
        std::equal(caller.begin(),caller.end(),PS2_RAM+0x2ba4bc) &&
        read<std::uint64_t>(sp+2216)==0x1163f4 && read<std::uint64_t>(sp+2256)==0x11907c &&
        read<std::uint64_t>(sp+2272)==0x2ba510 && read<std::uint64_t>(sp+2312)==0x1cf1d0;
}


bool battle_name_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    if(!battle.names_ready || seam!=0x118b58 || (widget!=0x4a2da8 && widget!=0x4a2f58) || !span(sp,2304))return false;
    constexpr std::array<std::uint8_t,48> original_widget{
        112,217,73,0,30,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,232,182,148,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,
    };
    for(unsigned i=0;i<48;++i)if(i!=8 && i!=9 && PS2_RAM[widget+i]!=original_widget[i])return false;
    constexpr std::array<std::uint8_t,160> sprites{
        17,3,54,0,22,0,117,0,39,0,64,0,18,0,0,0,0,0,0,0,
        17,3,54,0,40,0,117,0,57,0,64,0,18,0,0,0,0,0,0,0,
        17,3,54,0,58,0,117,0,75,0,64,0,18,0,0,0,0,0,0,0,
        17,3,118,0,22,0,181,0,39,0,64,0,18,0,0,0,0,0,0,0,
        17,3,118,0,40,0,181,0,57,0,64,0,18,0,0,0,0,0,0,0,
        17,3,118,0,58,0,181,0,75,0,64,0,18,0,0,0,0,0,0,0,
        17,3,182,0,22,0,245,0,39,0,64,0,18,0,0,0,0,0,0,0,
        17,3,182,0,40,0,245,0,57,0,64,0,18,0,0,0,0,0,0,0,
    };
    constexpr std::array<std::uint8_t,456> caller{
        240,255,189,39,0,0,176,255,8,0,191,255,56,0,174,132,255,255,15,36,
        190,0,207,17,45,128,160,0,58,0,175,132,9,0,227,5,80,0,15,142,
        58,0,160,164,60,0,175,140,68,0,175,172,72,0,175,172,76,0,175,140,
        84,0,175,172,88,0,175,172,80,0,15,142,39,0,224,93,74,0,14,60,
        74,0,14,60,120,45,206,37,92,0,15,158,255,0,239,49,1,0,239,49,
        255,0,239,49,8,0,207,165,45,104,192,1,88,0,15,222,1,0,14,36,
        124,112,14,0,36,120,238,1,2,0,224,21,10,0,14,36,56,0,14,150,
        56,0,174,165,74,0,5,60,120,45,165,36,60,0,15,142,160,0,175,172,
        64,0,15,142,0,1,175,172,5,0,15,36,88,1,175,164,68,0,15,142,
        112,1,175,172,72,0,15,142,116,1,175,172,120,1,160,172,64,0,15,142,
        124,1,175,172,4,0,6,142,3,49,6,0,64,249,198,36,8,0,7,142,
        3,57,7,0,52,0,0,16,224,248,231,36,40,47,206,37,92,0,15,158,
        255,0,239,49,1,0,239,49,255,0,239,49,8,0,207,165,45,104,192,1,
        88,0,15,222,1,0,14,36,124,112,14,0,36,120,238,1,2,0,224,21,
        10,0,14,36,56,0,14,150,56,0,174,165,74,0,5,60,40,47,165,36,
        60,0,15,142,160,0,175,172,64,0,15,142,0,1,175,172,5,0,14,36,
        88,1,174,164,68,0,15,142,112,1,175,172,72,0,15,142,116,1,175,172,
        120,1,160,172,64,0,15,142,124,1,175,172,76,0,15,142,192,1,175,172,
        80,0,15,142,32,2,175,172,120,2,174,164,84,0,15,142,144,2,175,172,
        88,0,15,142,148,2,175,172,152,2,160,172,80,0,15,142,156,2,175,172,
        8,0,7,142,3,57,7,0,224,248,231,36,70,1,238,40,69,1,15,36,
        10,56,238,1,4,0,6,142,3,49,6,0,64,249,198,36,24,100,4,12,
        0,0,0,0,68,0,14,142,60,0,15,142,6,0,207,21,
    };
    return std::equal(sprites.begin(),sprites.end(),PS2_RAM+0x49d970) &&
        std::equal(caller.begin(),caller.end(),PS2_RAM+0x2b8bb4) &&
        read<std::uint64_t>(sp+2216)==0x1163f4 && read<std::uint64_t>(sp+2256)==0x11907c &&
        read<std::uint64_t>(sp+2272)==0x2b8d70 && read<std::uint64_t>(sp+2296)==0x2b9264;
}

constexpr std::uint32_t battle_heading_widget = 0x4a3a38;
constexpr std::uint32_t battle_heading_sprite = 0x49e118;
bool battle_heading_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    if (!battle.headings.preset || seam!=0x118b58 || widget!=battle_heading_widget || !span(sp,2280)) return false;
    // Retail 1e6e54..1e6eb0 selects the separate song-panel list at 4a3a08.
    std::uint32_t hash = 2166136261u;
    for (std::uint32_t p=0x1e6e54; p<0x1e6eb0; ++p) hash=(hash^PS2_RAM[p])*16777619u;
    return hash==0x59a07df0u && read<std::uint64_t>(sp+2216)==0x1163f4 &&
        read<std::uint64_t>(sp+2256)==0x11907c && read<std::uint64_t>(sp+2272)==0x1e6eb0 &&
        read<std::uint32_t>(0x4a3a08)==0x49e12c && read<std::uint32_t>(0x4a3a68)==0x49e140 &&
        read<std::uint32_t>(0x4a3a98)==0 && read<std::int16_t>(widget+4)==7 &&
        read<std::int16_t>(widget+6)==-20;
}

int battle_stat_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    const int index = widget==0x4a2dd8 || widget==0x4a2f88 ? 0 : widget==0x4a30a8 ? 1 : -1;
    if (index<0 || !battle.stats[unsigned(index)].preset || seam!=0x118b58 ||
        !at1_battle_hud::detail::owns(sp,widget,0)) return -1;
    if (read<std::int16_t>(widget+4)!=(index==0 ? 4 : 3) ||
        read<std::int16_t>(widget+6)!=(index==0 ? 30 : 54)) return -1;
    return index;
}

bool caption_texels(std::uint32_t sprite,const screen_source::Draw &draw,
                    std::uint16_t texture,unsigned x,unsigned y,unsigned width,unsigned height) {
    const std::array<std::uint16_t,10> descriptor{
        texture, std::uint16_t(x), std::uint16_t(y), std::uint16_t(x+width-1),
        std::uint16_t(y+height-1), std::uint16_t(width), std::uint16_t(height), 0, 0, 0};
    for (unsigned i=0; i<descriptor.size(); ++i)
        if (read<std::uint16_t>(sprite+i*2)!=descriptor[i]) return false;
    return draw.vertices[0].u==x*16+8 && draw.vertices[0].v==y*16+8 &&
        draw.vertices[1].u==(x+width)*16+8 && draw.vertices[1].v==(y+height)*16+8;
}

// Native HUD layout uses the same completed source geometry as its caption.
bool source_bounds(const screen_source::Draw &draw,std::int64_t x,std::int64_t y,
                   int width,int height) noexcept {
    if(width<=0 || height<=0 || x<0 || y<0 || x>65535 || y>65535)return false;
    return draw.vertices[0].x==x && draw.vertices[1].x==x+std::int64_t(width)*16 &&
        draw.vertices[0].y==y && draw.vertices[1].y==y+std::int64_t(height)*16;
}

bool map_source_code() {
    constexpr std::array<std::pair<unsigned,unsigned>,8> calls{{
        {0x2cfa14,0x0c0478f5}, {0x2d24a8,0x0c0478f5}, {0x11e428,0x0c047911},
        {0x11e4e0,0x0c046418}, {0x119074,0x0c0458ec}, {0x1163ec,0x0c045962},
        {0x118b88,0x0c04528a}, {0x114a68,0x0c0451fa}
    }};
    return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
}

struct MapCanvases {
    std::array<ui::Canvas,map_label::world_names.size()> normal, selected;
    std::array<ui::Canvas,map_label::town_names.size()> town;
};

const MapCanvases &prepare_map_canvases() {
    static const auto canvases=[] {
        MapCanvases result;
        const auto paint=[](auto &rows,const auto &w,CaptionStyle style) {
            for(unsigned i=0;i<rows.size();++i) {
                const auto row=map_label::caption(w,i);
                require(paint_battle_label(row.name,int(row.width),int(row.height),style,rows[i]),
                        "native map caption does not fit its source slot");
            }
        };
        paint(result.normal,map_label::widgets[0],CaptionStyle::map_place);
        paint(result.selected,map_label::widgets[1],CaptionStyle::map_selected);
        paint(result.town,map_label::widgets.back(),CaptionStyle::map_town);
        return result;
    }();
    return canvases;
}

bool draw_map_caption(Cpu &c,const Binding &b,const map_label::Widget &w,
                      unsigned index,unsigned sprite,unsigned sp,screen_source::Draw &draw) {
    if(!same(b) || state.faces.empty() || c.r[28].d[0]!=b.global_pointer) return false;
    const auto row=map_label::caption(w,index);
    if(row.name.empty() || sprite!=row.sprite || c.r[18].d[0]!=row.texture ||
       ((draw.texture.tex0>>26)&15)!=row.exponent || ((draw.texture.tex0>>30)&15)!=row.exponent ||
       read<std::int16_t>(w.address+4)!=w.x || read<std::int16_t>(w.address+6)!=w.y ||
       read<unsigned>(w.address+12)!=0 || read<std::uint64_t>(sp+2312)!=0x1163f4 ||
       read<std::uint64_t>(sp+2352)!=0x11907c || read<std::uint64_t>(sp+2368)!=0x11e4e8 ||
       read<std::uint64_t>(sp+2400)!=0x11e430 || read<std::uint64_t>(sp+2432)!=w.caller ||
       (w.loop_index>=0 && read<std::uint64_t>(sp+2416)!=unsigned(w.loop_index))) return false;
    const auto owner=read<std::uint64_t>(sp+2320);
    if(owner>kRamSize-12 || !span(unsigned(owner),12) || (owner&3) ||
       read<std::uint64_t>(sp+2384)!=owner || read<unsigned>(unsigned(owner))!=w.list ||
       !caption_texels(sprite,draw,std::uint16_t(row.texture),row.u,row.v,row.width,row.height)) return false;
    static const bool verified=map_source_code();
    if(!verified || !resident(b)) return false;

    namespace coord=at1::ui_coordinates::source;
    const int x=read<std::int16_t>(unsigned(owner)+8)+w.x;
    const int y=read<std::int16_t>(unsigned(owner)+10)+w.y;
    if(!source_bounds(draw,(coord::gs_origin_x+x)*16,(coord::gs_origin_y+y)*16,
                      int(row.width),int(row.height))) return false;
    const auto tint=draw.vertices[0].rgba;
    const auto opacity=tint>>24;
    if(opacity>128) return false;
    const int left=std::max(0,x), right=std::min(coord::width,x+int(row.width));
    const int top=std::max(0,y), bottom=std::min(coord::height,y+int(row.height));
    if(!opacity || right<=left || bottom<=top) {
        draw.material_only=true;
    } else {
        const auto &all=prepare_map_canvases();
        const auto &ink=w.style==map_label::Style::town ? all.town[index] :
                         w.style==map_label::Style::selected ? all.selected[index] : all.normal[index];
        ui::Canvas out;
        out.x=left;out.y=top;out.width=unsigned(right-left);out.height=unsigned(bottom-top);
        out.raster_scale=ink.raster_scale;
        const auto scale=out.raster_scale, stride=ink.width*scale, width=out.width*scale;
        const auto ox=unsigned(left-x)*scale, oy=unsigned(top-y)*scale;
        out.rgba.resize(std::size_t(width)*out.height*scale);
        for(unsigned j=0;j<out.height*scale;++j)
            std::copy_n(ink.rgba.begin()+std::size_t(oy+j)*stride+ox,width,
                        out.rgba.begin()+std::size_t(j)*width);
        if(tint!=0x80808080u) for(auto &pixel:out.rgba) {
            auto next=(((pixel>>24)*opacity)/128)<<24;
            for(unsigned shift=0;shift<24;shift+=8)
                next|=std::min(255u,((pixel>>shift)&255)*((tint>>shift)&255)/128)<<shift;
            pixel=next;
        }
        out.source_paint=ui::SourcePaint{left*16,top*16,right*16,bottom*16,draw.vertices[0].z,opacity};
        require(ui::valid(out),"invalid native map caption canvas");
        draw.canvas=std::move(out);
    }
    ++stats.matched;++stats.submitted;
    return true;
}

const auto &result_images() {
    static const auto images=[] {
        std::array<at1_caption_image::Image,result_label::name_slots.size()+1> out;
        using namespace result_label;
        const auto prepare=[](std::u32string_view text,Slot slot,CaptionStyle style) {
            ui::Canvas ink;
            require(paint_battle_label(text,int(slot.width),int(slot.height),style,ink),
                    "native result caption does not fit its source slot");
            return at1_caption_image::prepare(ink);
        };
        for(unsigned i=0;i<name_slots.size();++i)
            out[i]=prepare(at1::battle_names::names[i],name_slots[i],CaptionStyle::result_name);
        out.back()=prepare(recovery_text,recovery_slot,CaptionStyle::result_recovery);
        return out;
    }();
    return images;
}

bool victory_party_owner(unsigned sp,unsigned index,const screen_source::Draw &draw,result_label::Slot slot) {
    if(read<std::uint64_t>(sp+2312)!=0x1163f4 || read<std::uint64_t>(sp+2352)!=0x322ef8)return false;
    const auto owner=read<std::uint64_t>(sp+2336),party=read<std::uint64_t>(sp+2344);
    if(owner>kRamSize-0x3ee2 || !span(unsigned(owner),0x3ee2) || (owner&3) ||
       party>=std::uint64_t(read<std::uint16_t>(unsigned(owner)+0x3ee0)) || party>=8)return false;
    const unsigned entry=unsigned(owner)+0x80+unsigned(party)*0x50;
    if(read<std::int16_t>(entry+0x38)!=int(index))return false;
    return source_bounds(draw,std::int64_t(read<int>(entry+4))+16*16,
                        std::int64_t(read<int>(entry+8))+10*16,int(slot.width),int(slot.height));
}

bool victory_recovery_settled(unsigned sp,const screen_source::Draw &draw,result_label::Slot slot) {
    if(read<std::uint64_t>(sp+2312)!=0x1163f4 || read<std::uint64_t>(sp+2352)!=0x11907c ||
       read<std::uint64_t>(sp+2368)!=0x324950)return false;
    const auto owner=read<std::uint64_t>(sp+2336),item=read<std::uint64_t>(sp+2344);
    if(owner>kRamSize-0x9ea0 || !span(unsigned(owner),0x9ea0) || (owner&3) || item>=23 ||
       !(read<std::uint64_t>(unsigned(owner)+0x38+unsigned(item)*0x6e0)&(1ull<<33)))return false;
    const int x=1728+read<std::int16_t>(unsigned(owner)+4)+228+278*int(item/12);
    const int y=1824+read<std::int16_t>(unsigned(owner)+6)+38+26*int(item%12);
    return source_bounds(draw,x*16,y*16,int(slot.width),int(slot.height));
}

bool victory_recovery_animated(unsigned sp) {
    // At 116588's base the parent is the 96-byte mode-3 frame. The next
    // frame saved the result pointer and item index before 17FD24's animation.
    const auto caller=read<std::uint64_t>(sp+2408);
    if(read<std::uint64_t>(sp+2312)!=0x180aac || (caller!=0x180050 && caller!=0x180434) ||
       read<std::uint64_t>(sp+2552)!=0x3249b4)return false;
    const auto owner=read<std::uint64_t>(sp+2496),item=read<std::uint64_t>(sp+2504);
    if(owner>kRamSize-0x9ea0 || !span(unsigned(owner),0x9ea0) || (owner&3) || item>=23)return false;
    const auto effect=unsigned(owner)+0x30+unsigned(item)*0x6e0;
    return read<std::uint64_t>(sp+2360)==effect && read<unsigned>(effect)==result_label::recovery.widget &&
        read<std::uint8_t>(effect+4)==3 && read<std::uint8_t>(effect+13)==0x39 &&
        !(read<std::uint64_t>(effect+8)&(1ull<<33));
}

bool result_source_code() {
    namespace revision=source_memory_revision;
    static constexpr std::array<std::pair<unsigned,unsigned>,7> calls{{
        {0x322ef0,0x0c0458ec}, {0x324948,0x0c046418}, {0x3249ac,0x0c05ff49},
        {0x180048,0x0c06026f}, {0x18042c,0x0c06026f}, {0x180aa4,0x0c045962},
        {0x118c44,0x0c045652}
    }};
    static_assert(std::all_of(calls.begin(),calls.end(),[](auto p) {
        return revision::covers_code(revision::Proof::result_captions,p.first,4);
    }));
    static revision::CachedCheck check;
    return check.matches(revision::revision(PS2_RAM,revision::Proof::result_captions),[] {
        return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
    });
}

bool draw_result_caption(Cpu &c,const Binding &b,screen_source::Draw &draw,bool stretched) {
    using namespace result_label;
    const auto sprite=c.r[17].d[0];
    const bool party=!stretched && sprite>=names.sprites && sprite<names.sprites+20*name_slots.size() &&
                     (sprite-names.sprites)%20==0;
    if(!party && sprite!=recovery.sprites)return false;
    const auto &owner=party?names:recovery;
    const auto index=party?unsigned(sprite-names.sprites)/20:0;
    const auto slot=party?name_slots[index]:recovery_slot;
    const auto sp=c.r[29].d[0], context=c.r[16].d[0];
    if(g_watch_on || !same(b) || state.faces.empty() || c.r[28].d[0]!=b.global_pointer ||
       sp>kRamSize-2576 || !span(unsigned(sp),2576) || (sp&15) || context>kRamSize-104 ||
       !span(unsigned(context),104) || (context&15) ||
       read<std::uint64_t>(unsigned(sp)+40)!=owner.widget || read<unsigned>(owner.widget)!=owner.sprites ||
       read<std::int16_t>(owner.widget+8)!=int(index) || read<std::int16_t>(owner.widget+10)!=0 ||
       c.r[stretched?19:18].d[0]!=owner.texture || draw.count!=2 || !draw.texture ||
       !draw.textured || !draw.fixed_uv || !draw.blend || draw.topology!=scene_source::WorldTopology::rectangle ||
       ((draw.texture.tex0>>26)&15)!=owner.tw || ((draw.texture.tex0>>30)&15)!=owner.th)return false;
    const auto kind=read<unsigned>(owner.widget+12);
    const bool animated=!party && kind==39;
    if(kind!=0 && !animated)return false;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    const auto tint=std::uint64_t(a.rgba)|(std::uint64_t(std::bit_cast<std::uint32_t>(a.q))<<32);
    const unsigned base=unsigned(sp)+(stretched?16:0);
    if(read<std::uint64_t>(base+48)!=(stretched?0x115980u:0x114a70u) ||
       read<std::uint64_t>(base+80)!=(stretched?0x118c4cu:0x118b90u) ||
       (stretched?read<std::uint64_t>(unsigned(sp)+56):c.r[23].d[0])!=context ||
       tint!=read<std::uint64_t>(0xa7a778) || a.rgba!=z.rgba || a.q!=z.q || a.z!=z.z)return false;
    const auto width=z.x-a.x,height=z.y-a.y;
    if(z.x<=a.x || z.y<=a.y || ((width|height)&15) ||
       (!stretched && (width!=slot.width*16 || height!=slot.height*16)) ||
       (stretched && (!animated || width!=c.r[18].w[0] || height!=c.r[20].w[0])))return false;
    const std::array<std::uint16_t,10> record{std::uint16_t(owner.texture),std::uint16_t(slot.u),std::uint16_t(slot.v),
        std::uint16_t(slot.u+slot.width-1),std::uint16_t(slot.v+slot.height-1),std::uint16_t(slot.width),
        std::uint16_t(slot.height),std::uint16_t(party?0:256),0,0};
    for(unsigned i=0;i<record.size();++i)
        if(read<std::uint16_t>(unsigned(sprite)+i*2)!=record[i])return false;
    if(a.u!=slot.u*16+8 || a.v!=slot.v*16+8 ||
       z.u!=(slot.u+slot.width)*16+(stretched?slot.width*8/width:8) ||
       z.v!=(slot.v+slot.height)*16+(stretched?slot.height*8/height:8))return false;
    if(party) {
        if(read<std::int16_t>(owner.widget+4)!=16 || read<std::int16_t>(owner.widget+6)!=10 ||
           !victory_party_owner(base,index,draw,slot))return false;
    } else if(read<unsigned>(owner.widget+4)!=0 ||
              (animated?!victory_recovery_animated(base):!victory_recovery_settled(base,draw,slot)))return false;
    if(!result_source_code())return false;
    const auto image_index=party?index:unsigned(name_slots.size());
    const auto &image=result_images()[image_index];
    require(at1_caption_image::paint(c,image,{native_image+image_index+1,0,0},slot.u,slot.v,draw),
            "Native result caption paint does not match the sprite UVs");
    ++stats.matched;++stats.submitted;
    return true;
}

struct ChargeCaption {
    unsigned widget, sprite, caller, u, v, width, height;
    CaptionStyle style;
    std::u32string_view text, second_line{};
};
constexpr std::array charge_captions{
    ChargeCaption{0x4a7f98,0x4a18b4,0x307a28,0,0,254,54,CaptionStyle::charge_harmony,U"Гармония растёт!"},
    ChargeCaption{0x4a7ff8,0x4a18c8,0x307a40,0,54,255,45,CaptionStyle::charge_boost,U"Заряд ускорен!"},
    ChargeCaption{0x4a80e8,0x4a18f0,0x307b28,104,210,108,39,CaptionStyle::charge_level,U"Уровень",U"заряда"},
};

const auto &charge_images() {
    static const auto images=[] {
        std::array<at1_caption_image::Image,charge_captions.size()> out;
        for (unsigned i=0;i<out.size();++i) {
            const auto &source=charge_captions[i];
            const auto render=[&](std::u32string_view text,int height,int em) {
                Label label;
                label.text=text;label.width=source.width;label.height=height;
                label.minimum=label.preferred=em;label.align=1;
                ui::Canvas result;
                require(outline_a(label,state.faces,result,nullptr,source.style),"Native charge caption does not fit its sprite");
                return result;
            };
            if (source.second_line.empty()) {
                out[i]=at1_caption_image::prepare(render(source.text,source.height,24));
                continue;
            }
            auto image=render(source.text,source.height/2,16);
            const auto line=render(source.second_line,source.height-image.height,16);
            image.rgba.insert(image.rgba.end(),line.rgba.begin(),line.rgba.end());
            image.height=source.height;
            out[i]=at1_caption_image::prepare(image);
        }
        return out;
    }();
    return images;
}

bool charge_source_code() {
    namespace revision=source_memory_revision;
    static constexpr std::array<std::pair<unsigned,unsigned>,5> calls{{
        {0x115920,0x0c045333}, {0x118878,0x0c04563c}, {0x307a20,0x0c046418},
        {0x307a38,0x0c046418}, {0x307b20,0x0c046418}
    }};
    static_assert(std::all_of(calls.begin(),calls.end(),[](auto p){
        return revision::covers_code(revision::Proof::charge_captions,p.first,4);
    }));
    static revision::CachedCheck check;
    return check.matches(revision::revision(PS2_RAM,revision::Proof::charge_captions),[] {
        return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
    });
}

bool draw_charge_caption(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    const auto sprite=c.r[17].d[0];
    const auto row=std::find_if(charge_captions.begin(),charge_captions.end(),[sprite](auto &value){return value.sprite==sprite;});
    if (row==charge_captions.end() || state.faces.empty() || !same(b) || g_watch_on) return false;
    const auto sp=c.r[29].d[0], context=c.r[16].d[0];
    constexpr unsigned texture=815;
    constexpr scene_source::ImageSource image{0xadeae0u+texture*320u,0,0};
    if (sp>kRamSize-2392 || !span(unsigned(sp),2392) || (sp&15) || context>kRamSize-104 ||
        !span(unsigned(context),104) || (context&15) || c.r[28].d[0]!=b.global_pointer ||
        read<std::uint64_t>(unsigned(sp)+40)!=row->widget || read<std::uint64_t>(unsigned(sp)+56)!=context ||
        read<std::uint64_t>(unsigned(sp)+64)!=0x115928 || read<std::uint64_t>(unsigned(sp)+96)!=0x118880 ||
        read<std::uint64_t>(unsigned(sp)+2328)!=0x1163f4 || read<std::uint64_t>(unsigned(sp)+2368)!=0x11907c ||
        read<std::uint64_t>(unsigned(sp)+2384)!=row->caller || read<unsigned>(row->widget)!=row->sprite ||
        read<unsigned>(row->widget+4) || read<unsigned>(row->widget+8) || read<unsigned>(row->widget+12)!=7 ||
        read<unsigned>(0x96812c)!=0x116ae8 || c.r[19].d[0]!=texture || draw.texture.image!=image ||
        draw.count!=2 || !draw.textured || !draw.fixed_uv || !draw.blend ||
        draw.topology!=scene_source::WorldTopology::rectangle) return false;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    if (a.x>=z.x || a.y>=z.y || a.rgba!=z.rgba || a.q!=z.q || a.z!=z.z ||
        (std::uint64_t(a.rgba)|(std::uint64_t(std::bit_cast<std::uint32_t>(a.q))<<32))!=read<std::uint64_t>(0xa7a778)) return false;
    const auto width=z.x-a.x,height=z.y-a.y;
    const std::array<std::uint16_t,10> record{texture,std::uint16_t(row->u),std::uint16_t(row->v),
        std::uint16_t(row->u+row->width-1),std::uint16_t(row->v+row->height-1),
        std::uint16_t(row->width),std::uint16_t(row->height),0,0,0};
    for (unsigned i=0;i<record.size();++i)
        if (read<std::uint16_t>(row->sprite+i*2)!=record[i]) return false;
    if (width!=c.r[18].w[0] || height!=c.r[20].w[0] || a.u!=row->u*16+8 || a.v!=row->v*16+8 ||
        z.u!=(row->u+row->width)*16+row->width*8/width ||
        z.v!=(row->v+row->height)*16+row->height*8/height || !charge_source_code() || !resident(b)) return false;
    const auto index=unsigned(row-charge_captions.begin());
    require(at1_caption_image::paint(c,charge_images()[index],{0xca12000000000001ull+index,0,0},row->u,row->v,draw),
            "Native charge caption paint does not match the sprite UVs");
    ++stats.matched;++stats.submitted;
    return true;
}

struct Positioned { ui::Glyph glyph; int x{}, y{}, line{}; };
// Fit metrics/actual alpha ink at a uniform font size. Never stretch a translated
// bitmap to match the old UV or silently clip overflow. Same private native font
// asset ABI, but font ownership is explicit; recipe font/scale are NOT read.
bool layout(const Label &l, ui::Raster raster, unsigned source_em, ui::Canvas &canvas) {
    if (!raster || source_em < 8 || source_em > 32) return false;
    for (int em = l.preferred; em >= l.minimum; --em) {
        // The selected provider declares its actual em on a 24px tile.
        // Recipe font_size is source-pixel em, not tile size or font choice.
        const int size = (em * 24 + int(source_em / 2)) / int(source_em);
        const int radius = (l.stroke + 1) / 2;
        std::vector<Positioned> glyphs;
        struct Extent { int left = 100000, right = -1; };
        std::array<Extent, 4> lines{};
        int line = 0, pen24 = 0, top = 100000, bottom = -1;
        bool bad = false;
        for (auto c : l.text) {
            if (c == U'\n') { ++line; pen24 = 0; continue; }
            ui::Glyph glyph;
            if (!raster(c, glyph) || glyph.advance < 1 || glyph.advance > 24) return false;
            // Accumulate exact 1/24-pixel advances; rounding each glyph makes
            // long labels drift and can trigger an unnecessary smaller font.
            const int advance24 = std::max(24, glyph.advance * size) + 24 * l.spacing;
            const int pen = (pen24 + 12) / 24;
            if (advance24 <= 0 || pen > 1024) { bad = true; break; }
            glyphs.push_back({glyph, pen, line * size, line});
            for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
                const auto sx = x * 24 / size, sy = y * 24 / size;
                if (!((glyph.alpha4[sy * 12 + sx / 2] >> ((sx & 1) * 4)) & 15)) continue;
                lines[line].left = std::min(lines[line].left, pen + x);
                lines[line].right = std::max(lines[line].right, pen + x);
                top = std::min(top, line * size + y); bottom = std::max(bottom, line * size + y);
            }
            pen24 += advance24;
        }
        const int border = l.padding + radius;
        if (bad || bottom < top || bottom - top + 1 + 2 * border > l.height) continue;
        std::array<int, 4> offsets{};
        for (int i = 0; i <= line; ++i) {
            const auto width = lines[i].right - lines[i].left + 1;
            if (width < 1 || width + 2 * border > l.width) { bad = true; break; }
            const int free = l.width - 2 * border - width;
            offsets[i] = border - lines[i].left + (l.align == 1 ? free / 2 : l.align == 2 ? free : 0);
        }
        if (bad) continue;
        const int dy = (l.height - (bottom - top + 1)) / 2 - top;
        std::vector<std::uint8_t> ink(std::size_t(l.width) * l.height);
        for (const auto &g : glyphs) for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
            const auto sx = x * 24 / size, sy = y * 24 / size;
            const auto alpha = (g.glyph.alpha4[sy * 12 + sx / 2] >> ((sx & 1) * 4)) & 15;
            if (!alpha) continue;
            const int px = g.x + x + offsets[g.line], py = g.y + y + dy;
            if (px < radius || px >= l.width - radius || py < radius || py >= l.height - radius) return false;
            auto &value = ink[std::size_t(py) * l.width + px];
            value = std::max(value, std::uint8_t(alpha));
        }
        canvas.width = unsigned(l.width); canvas.height = unsigned(l.height);
        canvas.rgba.assign(ink.size(), 0);
        for (int y = 0; y < l.height; ++y) for (int x = 0; x < l.width; ++x) {
            const auto index = std::size_t(y) * l.width + x;
            unsigned outline = 0;
            if (l.stroke) for (int oy = -radius; oy <= radius; ++oy) for (int ox = -radius; ox <= radius; ++ox) {
                const int px = x + ox, py = y + oy;
                if (px >= 0 && px < l.width && py >= 0 && py < l.height) {
                    auto coverage = unsigned(ink[std::size_t(py) * l.width + px]);
                    // Half-pixel outline: half coverage on the outer ring.
                    // It is a coverage operation, not a rounded 1px stroke.
                    if (2 * std::max(std::abs(ox), std::abs(oy)) > l.stroke) coverage = (coverage + 1) / 2;
                    outline = std::max(outline, coverage);
                }
            }
            const auto fa = ink[index] * (l.fill >> 24) / 15;
            const auto oa = outline * (l.outline >> 24) / 15 * (128 - fa) / 128;
            const auto a = fa + oa;
            if (!a) continue;
            auto pixel = std::uint32_t(a << 24);
            for (unsigned shift = 0; shift < 24; shift += 8)
                pixel |= (((l.fill >> shift & 255) * fa + (l.outline >> shift & 255) * oa) / a) << shift;
            canvas.rgba[index] = pixel;
        }
        return true;
    }
    return false;
}
}

bool load_catalog(const std::filesystem::path &path, const Binding &b, std::string &error) {
    error.clear();
    if (state.attempted) { error = "native labels are process-once/cold-boot"; return false; }
    state.attempted = true;
    if (path.empty()) return true;
    try {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        require(bool(f), "cannot open PS2_AT1_NATIVE_LABELS");
        const auto n = f.tellg(); require(n >= 76 && n <= 16 * 1024 * 1024, "native label package bounds");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
        f.seekg(0); f.read(reinterpret_cast<char *>(bytes.data()), n); require(bool(f), "truncated native labels");
        const bool v2 = std::equal(bytes.begin(),bytes.begin()+8,"AT1LBL2\0");
        require(v2 || std::equal(bytes.begin(), bytes.begin() + 8, "AT1LBL1\0"), "native label format");
        require(v2 || n <= 64*1024, "v1 native label bounds");
        if (v2) {
            require(bytes.size()>=80 && crc32(std::span(bytes).first(bytes.size()-4))==ps2::load<std::uint32_t>(bytes.data()+bytes.size()-4),"caption package CRC32");
            bytes.resize(bytes.size()-4);
        }
        require(std::equal(b.elf_sha256.begin(), b.elf_sha256.end(), bytes.begin() + 8) &&
            std::equal(b.profile_sha256.begin(), b.profile_sha256.end(), bytes.begin() + 40), "native label source binding drift");
        std::size_t at = 72;
        const auto word = [&]() { require(at <= bytes.size() && bytes.size() - at >= 4, "truncated label row");
            auto v = ps2::load<std::uint32_t>(bytes.data() + at); at += 4; return v; };
        const auto count = word(); require(count && count <= b.sources.size() && count <= 64, "native label row count");
        std::vector<Face> faces;
        if (v2) {
            require(at<=bytes.size() && bytes.size()-at>=32 && std::equal(caption_font_sha.begin(),caption_font_sha.end(),bytes.begin()+at), "caption font identity"); at+=32;
            require(word()==4,"caption raster scale");
            const unsigned nf=word(); require(nf>=1 && nf<=25,"caption face count");
            for (unsigned fi=0;fi<nf;++fi) {
                Face face; face.em=word(); face.ascent=int(word()); face.descent=int(word());
                require(face.em>=8 && face.em<=32 && (faces.empty() || faces.back().em<face.em) && face.ascent>0 && face.ascent<=512 && face.descent>=0 && face.descent<=512,"caption font metrics");
                require(word()==161,"caption glyph coverage");
                for (unsigned gi=0;gi<161;++gi) {
                    require(word()==scalar(gi),"caption scalar coverage/order");
                    DenseGlyph g; g.x=int(std::int32_t(word())); g.y=int(std::int32_t(word())); g.advance=int(word()); g.width=word(); g.height=word(); const auto size=word();
                    require(g.x>=-192 && g.x<=192 && g.y>=-192 && g.y<=192 && g.advance>0 && g.advance<=192*64 && g.width<=192 && g.height<=192 && size==g.width*g.height,"caption glyph metrics/bounds");
                    require(gi==0 ? !size && !g.width && !g.height : size>0,"caption empty glyph");
                    require(at<=bytes.size() && size<=bytes.size()-at,"caption glyph truncation");
                    g.alpha.assign(bytes.begin()+at,bytes.begin()+at+size); at+=size;
                    if (size) require(std::any_of(g.alpha.begin(),g.alpha.end(),[](auto a){return a!=0;}),"caption missing ink");
                    face.glyphs.push_back(std::move(g));
                }
                faces.push_back(std::move(face));
            }
        }
        std::vector<Label> labels;
        for (unsigned i = 0; i < count; ++i) {
            Label l; if (v2) { l.preset=word(); l.layout=word(); require(l.preset==1 && l.layout<=1,"unknown caption preset/layout"); }
            l.sprite = word();
            const auto source = std::find_if(b.sources.begin(), b.sources.end(), [&](const auto &s) { return s.sprite == l.sprite; });
            require(source != b.sources.end(), "unknown native label sprite");
            require(std::none_of(labels.begin(), labels.end(), [&](const auto &p) { return p.sprite == l.sprite; }), "duplicate native label");
            const auto number = [&](int low, int high) { auto v = word(); require(v <= unsigned(high) || (low < 0 && v >= std::uint32_t(low)), "native label numeric bounds");
                int s = static_cast<std::int32_t>(v); require(s >= low && s <= high, "native label numeric domain"); return s; };
            l.preferred = number(8, 32); l.minimum = number(8, l.preferred);
            if (!v2) l.stroke = number(0, 6);
            l.align = number(0, 2); l.padding = number(0, 16);
            if (!v2) l.spacing = number(-4, 16);
            l.width = number(1, 432); l.height = number(1, 268);
            require((l.layout==1 && l.width==154 && l.height==32) || (l.layout==0 && l.width == ps2::load<std::int16_t>(source->bytes.data() + 10) &&
                l.height == ps2::load<std::int16_t>(source->bytes.data() + 12)), "native label geometry drift");
            if (!v2) { l.fill = word(); l.outline = word(); require((l.fill >> 24) <= 128 && (l.outline >> 24) <= 128, "label raw alpha domain"); }
            const auto size = word(); require(size > 0 && size <= 480 && at <= bytes.size() && size <= bytes.size() - at, "label UTF-8 bounds");
            l.text = utf8(std::span(bytes).subspan(at, size)); at += size;
            if (v2) {
                require(l.text.find(U'\n')==std::u32string::npos,"caption preset line grammar");
                for (int em=l.minimum;em<=l.preferred;++em) require(std::any_of(faces.begin(),faces.end(),[&](const auto &f){return f.em==unsigned(em);}),"caption face missing");
                outline_a(l,faces,l.prepared,nullptr,source->paint);
            }
            labels.push_back(std::move(l));
        }
        require(at == bytes.size(), "trailing native label bytes");
        state.faces = std::move(faces); state.labels = std::move(labels); state.profile = b.profile_sha256; state.ready = true;
        prepare_pc_font();
        state.shared_titles = std::any_of(state.labels.begin(),state.labels.end(),[](const Label &l){return l.layout==1;});
        stats.loaded = state.labels.size();
        stats.font_glyphs = state.faces.size()*161;
        stats.prepared = std::count_if(state.labels.begin(),state.labels.end(),[](const auto &l){return !l.prepared.rgba.empty();});
        std::fprintf(stderr, "[at1-labels] loaded=%zu; explicit PS2_AT1_NATIVE_LABELS; native source sprites own unchanged labels\n", state.labels.size());
        return true;
    } catch (const std::exception &e) { error = e.what(); return false; }
}
bool state_requires_cold_boot() { return state.ready; }
bool install_font(ui::Raster raster, unsigned source_em) {
    if (state.attempted || caption_font.raster || !raster || source_em < 8 || source_em > 32) return false;
    caption_font = {raster, source_em}; return true;
}
static void prepare_catalog(const Binding &b) {
    if (!state.attempted) {
        const auto path = os::env("PS2_AT1_NATIVE_LABELS"); std::string error;
        if (!load_catalog(os::path(path), b, error))
            std::fprintf(stderr, "[at1-labels] %s; native source sprites retained\n", error.c_str());
    }
}
void prepare_selected_catalog() {
    if (!startup_binding) return;
    prepare_catalog(*startup_binding);
    if (state.ready) {
        prepare_battle_captions();
        if(!state.faces.empty()) {
            (void)prepare_map_canvases();
            (void)result_images();
        }
    }
}
static bool draw_prepared(Cpu &c, const Binding &b, std::uint32_t seam, std::uint32_t sprite,
                         const screen_source::Draw &draw, ui::Canvas &prepared) {
    if (seam != 0x118b58 && seam != 0x116690) return false;
    prepare_catalog(b);
    if (!same(b) || (state.faces.empty() && !caption_font.raster) ||
        g_watch_on) return false;
    prepare_battle_captions();
    const auto widget = c.r[21].w[0], context = c.r[23].w[0], sp = c.r[29].w[0];
    // The source material owner can already provide the translated texture.
    // Preparing a second caption would duplicate that authored label.
    if (material::active && material::battle_resource_served &&
        std::atomic_load(&material::sources) &&
        (widget==0x4a39a8 || widget==0x4a2da8 || widget==0x4a2f58 ||
         widget==battle_heading_widget || widget==0x4a2dd8 || widget==0x4a2f88 || widget==0x4a30a8) &&
        std::atomic_load(&material::materials)) return false;
    const bool command=battle_command_source(widget,sp,seam);
    const bool name=battle_name_source(widget,sp,seam);
    const bool heading=battle_heading_source(widget,sp,seam);
    const int stat=battle_stat_source(widget,sp,seam);
    const bool supplementary=command || name || heading || stat>=0;
    const auto widget_table=read<std::uint32_t>(widget);
    const auto active_table=command ? 0x49de30u : name ? 0x49d970u : heading ? battle_heading_sprite :
                            stat==0 ? 0x49da10u : stat==1 ? 0x49da24u : widget_table;
    // The original 2224-byte 116588 frame is still alive; kind0 has decoded its
    // current animation/origin/tint. Saved RA belongs to the original list.
    if (c.r[28].d[0] != b.global_pointer || c.r[21].d[0] != widget || c.r[23].d[0] != context || c.r[29].d[0] != sp ||
        (sp & 15) || !span(sp, 2224) || (widget & 3) || !span(widget, 48) ||
        (context & 15) || !span(context, 104) || read<std::int32_t>(context + 100) < 0 ||
        widget_table != active_table ||
        read<std::uint16_t>(widget + 10) != 0 || read<std::uint32_t>(widget + 12) != (seam == 0x116690 ? 1u : 0u) ||
        read<std::uint32_t>(0x56e288) != 0x3f800000 || read<std::uint32_t>(0x56e28c) != 0x3f800000) return false;
    const auto index = read<std::int16_t>(widget + 8);
    const int last = command ? 9 : name ? 7 : 0;
    if (index<0 || (supplementary && index>last) ||
        std::uint64_t(active_table)+unsigned(index)*20!=sprite) return false;
    constexpr scene_source::ImageSource status_atlas{0xadeae0u+67u*320u,0,0};
    if (status_caption_sprite(sprite) && (seam!=0x118b58 || index!=0 ||
        !status_caption_widget(widget,sprite) || c.r[18].d[0]!=67 || draw.texture.image!=status_atlas))
        return false;
    if (heading && !caption_texels(sprite,draw,786,38,63,83,40)) return false;
    if (stat>=0 && !caption_texels(sprite,draw,785,stat==0 ? 192 : 218,85,stat==0 ? 26 : 28,14)) return false;
    const Label *row=nullptr;
    if(supplementary) {
        if(!resident(b))return false;
        row=command ? &battle.commands[unsigned(index)] : name ? &battle.names[unsigned(index)] :
            heading ? &battle.headings : &battle.stats[unsigned(stat)];
    } else {
        const auto found=std::find_if(state.labels.begin(),state.labels.end(),[&](const auto &l){return l.sprite==sprite;});
        if(found==state.labels.end())return false;
        row=&*found;
        const auto original=std::find_if(b.sources.begin(),b.sources.end(),[&](const auto &v){return v.sprite==sprite;});
        if(original==b.sources.end() || !std::equal(original->bytes.begin(),original->bytes.end(),PS2_RAM+sprite) || !resident(b)) {
            ++stats.refused;return false;
        }
        const auto texture=ps2::load<std::uint16_t>(original->bytes.data());
        const auto x=ps2::load<std::uint16_t>(original->bytes.data()+2);
        const auto y=ps2::load<std::uint16_t>(original->bytes.data()+4);
        const auto width=ps2::load<std::uint16_t>(original->bytes.data()+10);
        const auto height=ps2::load<std::uint16_t>(original->bytes.data()+12);
        const auto paint=original->paint;
        const bool fixed_source=paint==CaptionStyle::system_option || paint==CaptionStyle::save_empty;
        if (fixed_source || paint==CaptionStyle::status_gradient || paint==CaptionStyle::formation ||
            paint==CaptionStyle::shop_category) {
            const scene_source::ImageSource image{0xadeae0u+unsigned(texture)*320u,0,0};
            if ((fixed_source && (seam!=0x118b58 || index!=0)) || c.r[18].d[0]!=texture || draw.texture.image!=image)
                return false;
        }
        if (!caption_texels(sprite,draw,texture,x,y,width,height)) return false;
    }
    if (row->layout) {
        // The ONLY widened route: exact shared title, its real list/wrapper/
        // owning parent frame, including the 11e3d4 update wrapper (32 bytes).
        // A copied widget or the same atlas ID cannot opt in.
        if (!shared_titles(b) || seam!=0x116690 || widget!=0x419760 || read<std::int16_t>(widget+4)!=130 || read<std::int16_t>(widget+6)!=19 ||
            c.r[22].d[0]!=1728*16 || c.r[30].d[0]!=1824*16 || !span(sp,2344) ||
            read<std::uint64_t>(sp+2216)!=0x1163f4 || read<std::uint64_t>(sp+2256)!=0x11907c ||
            read<std::uint64_t>(sp+2272)!=0x11e4e8 || read<std::uint64_t>(sp+2304)!=0x11e430 ||
            read<std::uint64_t>(sp+2336)!=0x2bfb88) return false;
        const auto owner=read<std::uint64_t>(sp+2224);
        if (owner<0x100064 || owner>kRamSize-200 || !span(unsigned(owner)-100,300) ||
            read<std::uint64_t>(sp+2288)!=owner || read<std::uint64_t>(sp+2320)!=owner ||
            read<std::uint32_t>(unsigned(owner))!=widget ||
            read<std::uint32_t>(unsigned(owner)-100)!=0x418170 || read<std::uint32_t>(unsigned(owner)+100)!=0x426c90 ||
            read<std::uint32_t>(unsigned(owner)+8)!=0 || read<std::uint32_t>(unsigned(owner)+96)!=1 ||
            read<std::uint32_t>(unsigned(owner)+108)!=(20u<<16|209u)) return false;
    }
    if (c.r[22].d[0] > 65535 || c.r[30].d[0] > 65535) return false;
    const auto original_width=read<std::int16_t>(sprite+10);
    const auto original_height=read<std::int16_t>(sprite+12);
    const auto fx = c.r[22].sd[0] + (std::int64_t(read<std::int16_t>(widget + 4)) -
        (seam == 0x116690 ? (row->layout ? row->width : original_width)/2 : 0))*16;
    const auto fy = c.r[30].sd[0] + std::int64_t(read<std::int16_t>(widget + 6)) * 16;
    if (fx % 16 || fy % 16 || fx < 1728 * 16 || fy < 1824 * 16 || fx > 3775 * 16 || fy > 3871 * 16) return false;
    // Match the completed author bounds before preparing the replacement.
    const auto source_x=c.r[22].sd[0]+(std::int64_t(read<std::int16_t>(widget+4))-
        (seam==0x116690 ? original_width/2 : 0))*16;
    const auto source_y=c.r[30].sd[0]+std::int64_t(read<std::int16_t>(widget+6))*16;
    const auto actual_x0 = draw.vertices[0].x;
    const auto actual_x1 = draw.vertices[1].x;
    const auto right = source_x + original_width*16;
    static const bool geometry_trace=os::env("PS2_AT1_TEXT_GEOMETRY_TRACE")=="1";
    static at1::caption_geometry::Trace trace;
    const auto geometry=[&](at1::caption_geometry::Result result) {
        if(!geometry_trace)return;
        using GeometrySource=at1::caption_geometry::Source;
        const auto source = command ? GeometrySource::battle_command : name ? GeometrySource::battle_name :
            heading ? GeometrySource::battle_heading : stat>=0 ? GeometrySource::battle_stat : GeometrySource::menu;
        const int canvas_width = row->preset ? int(row->prepared.width) : row->width;
        trace.write(stderr,{source,result,widget,sprite,stat>=0 ? stat : index,
            canvas_width,row->preset?int(row->prepared.height):row->height,
            source_x,source_y,right,source_y+original_height*16,
            std::int64_t(actual_x0),std::int64_t(draw.vertices[0].y),
            std::int64_t(actual_x1),std::int64_t(draw.vertices[1].y),fx,fy});
    };
    if(!source_bounds(draw,source_x,source_y,original_width,original_height)) {
        geometry(at1::caption_geometry::Result::packet_mismatch);return false;
    }
    const auto rgba = read<std::uint32_t>(0xa7a778);
    if ((rgba >> 24) > 128) return false;
    ui::Canvas canvas; canvas.x = int(fx / 16 - 1728); canvas.y = int(fy / 16 - 1824);
    if (row->preset) {
        if (row->prepared.rgba.empty()) { geometry(at1::caption_geometry::Result::layout_refused); ++stats.layout_refused; return false; }
        const auto x=canvas.x,y=canvas.y; canvas=row->prepared; canvas.x=x; canvas.y=y;
    } else if (!layout(*row, caption_font.raster, caption_font.em, canvas)) { geometry(at1::caption_geometry::Result::layout_refused); ++stats.layout_refused; return false; }
    geometry(at1::caption_geometry::Result::prepared);
    for (auto &pixel : canvas.rgba) {
        const auto a = (pixel >> 24) * (rgba >> 24) / 128;
        std::uint32_t tinted = a << 24;
        for (unsigned s = 0; s < 24; s += 8)
            tinted |= std::min(255u, (pixel >> s & 255) * (rgba >> s & 255) / 128) << s;
        pixel = tinted;
    }
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    canvas.source_paint=ui::SourcePaint{int(a.x)-1728*16,int(a.y)-1824*16,
        int(z.x)-1728*16,int(z.y)-1824*16,a.z,a.rgba>>24};
    if (!ui::valid(canvas)) return false;
    ++stats.matched;
    // The prepared image remains in this source draw's ordered native slot.
    if(c.r[31].d[0]!=seam)return false;
    prepared=std::move(canvas);return true;
}
bool draw_source(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    prepare_catalog(b);
    static const bool requested = os::env("PS2_AT1_NATIVE_BATTLE_NAMES")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_STATS")=="1";
    if(!requested && !same(b))return false;
    const auto sp=c.r[29].d[0],context=c.r[16].d[0],sprite=c.r[17].d[0];
    if(draw_result_caption(c,b,draw,false))return true;
    if(g_watch_on || sp>kRamSize-2440 || (sp&15) || !span(unsigned(sp),2440) ||
       context!=c.r[23].d[0] || context>kRamSize-104 || (context&15) || !span(unsigned(context),104) ||
       sprite>kRamSize-20 || !span(unsigned(sprite),20) ||
       read<std::uint64_t>(unsigned(sp)+48)!=0x114a70 || read<std::uint64_t>(unsigned(sp)+80)!=0x118b90 ||
       draw.count!=2 || !draw.texture || !draw.textured || !draw.fixed_uv || !draw.blend)return false;
    const auto widget=read<std::uint64_t>(unsigned(sp)+40);
    if(widget>kRamSize-48 || !span(unsigned(widget),48) ||
       read<std::uint16_t>(unsigned(widget)+10) || read<std::uint32_t>(unsigned(widget)+12)>1 ||
       read<std::int16_t>(unsigned(sprite)+16) || read<std::int16_t>(unsigned(sprite)+18))return false;
    const int index=read<std::int16_t>(unsigned(widget)+8);
    if(index<0 || std::uint64_t(read<std::uint32_t>(unsigned(widget)))+unsigned(index)*20!=sprite)return false;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    const auto color=std::uint64_t(a.rgba)|(std::uint64_t(std::bit_cast<std::uint32_t>(a.q))<<32);
    if(color!=read<std::uint64_t>(0xa7a778) || a.rgba!=z.rgba || a.z!=z.z ||
       a.q!=z.q || a.u>16383 || a.v>16383 || z.u>16383 || z.v>16383 ||
       (draw.texture.tex0>>61)>1 || draw.topology!=scene_source::WorldTopology::rectangle)return false;
    if(const auto *map_widget=map_label::widget(unsigned(widget)))
        return draw_map_caption(c,b,*map_widget,unsigned(index),unsigned(sprite),unsigned(sp),draw);
    if(enemy_label::owns_widget(unsigned(widget))) {
        if(!same(b) || state.faces.empty() || c.r[28].d[0]!=b.global_pointer || !resident(b)) return false;
        if(!enemy_label::draw(c,unsigned(widget),unsigned(index),unsigned(sprite),unsigned(sp),draw,prepare_enemy_name))
            return false;
        if(draw.canvas) { ++stats.matched; ++stats.submitted; }
        return true;
    }
    Cpu source=c;source.r[29].d[0]=sp+96;source.r[21].d[0]=widget;
    const unsigned seam=read<std::uint32_t>(unsigned(widget)+12)?0x116690:0x118b58;
    source.r[31].d[0]=seam;
    ui::Canvas prepared;
    if(!draw_prepared(source,b,seam,unsigned(sprite),draw,prepared))return false;
    draw.canvas=std::move(prepared);++stats.submitted;
    return true;
}
bool draw_stretched_source(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    prepare_catalog(b);
    return draw_result_caption(c,b,draw,true) || draw_charge_caption(c,b,draw);
}
Counters counters() { return stats; }
}


