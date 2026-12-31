#include "at1_texture_labels.hpp"
#include "ps2/crc32.hpp"
#include "ps2/gs_types.hpp"
#include "at1_battle_numbers_source.hpp"
#include "at1_battle_commands.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_battle_hud.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_names.hpp"
#include "at1_battle_text.hpp"
#include "at1_caption_geometry.hpp"
#include "at1_caption_image.hpp"
#define STB_TRUETYPE_IMPLEMENTATION
#include "at1_caption_outline.hpp"
#include "at1_enemy_name_captions.hpp"
#include "at1_map_captions.hpp"
#include "at1_input_prompts.hpp"
#include "at1_item_sheet.hpp"
#include "at1_status_panel.hpp"
#include "at1_pc_caption_font.hpp"
#include "at1_result_captions.hpp"
#include "at1_sha256.hpp"
#include "at1_texture_manager.hpp"
#include "at1_ui_layout_data.hpp"
#include "ps2/utf8.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace ps2::at1_texture_labels {
namespace {
namespace ui = at1::native_ui;
namespace material = ::at1::battle_materials;
namespace map_label = ::at1::map_captions;
namespace enemy_label = ::at1::enemy_name_captions;
namespace result_label = ::at1::result_captions;
struct Label {
    std::uint32_t sprite{};
    int preferred{}, minimum{}, align{}, padding{}, width{}, height{};
    unsigned preset{}, layout{};
    unsigned preserve_top{};
    ui::Canvas prepared;
    std::optional<at1_caption_image::PreparedImage> source_image;
    std::u32string text;
};
// Accessed only on the EE execution thread. Immutable after first opt-in load;
// queued draws keep a lease on their catalog pixels across resets and fades.
using DenseGlyph = at1::caption_outline::Glyph;
struct Face { unsigned em{}; std::vector<DenseGlyph> glyphs; };
struct State {
    bool attempted{}, requested{}, ready{}, shared_titles{};
    std::vector<Face> faces;
    at1::identity::Hash profile{}, catalog_digest{};
    std::vector<Label> labels;
    std::vector<std::uint8_t> ring_annotation_pixels;
    std::vector<std::uint8_t> resistance_pixels;
    std::vector<std::uint8_t> status_chart_pixels;
    ui::Canvas status_title;
} state;
constexpr int system_width=74;
Counters stats;
bool span(std::uint32_t a, std::size_t n) { return a >= 0x100000 && n <= kRamSize && a <= kRamSize - n; }
template<class T> T read(std::uint32_t a) {
    T value;
    std::memcpy(&value,ram_access_range(a,sizeof value),sizeof value);
    return value;
}
bool matches_bytes(std::uint32_t a,std::span<const std::uint8_t> bytes) {
    return span(a,bytes.size()) && std::equal(bytes.begin(),bytes.end(),ram_access_range(a,bytes.size()));
}
void require(bool b, const char *why) { if (!b) throw std::runtime_error(why); }
// The collection sign is a Days One caption glyph, not a requirement for
// every bundled PC settings font and its fixed 24-pixel tiles.
constexpr unsigned numero_index=at1::caption_outline::glyph_count;
int glyph_index(char32_t c) {
    if (c >= 32 && c <= 126) return int(c - 32);
    if (c == U'Ё') return 95;
    if (c >= U'А' && c <= U'я') return int(c - U'А') + 96;
    if (c == U'№') return int(numero_index);
    return c == U'ё' ? 160 : -1;
}
std::u32string utf8(std::span<const std::uint8_t> b) {
    std::u32string result;
    const auto status=::ps2::utf8::decode(
        std::string_view(reinterpret_cast<const char*>(b.data()),b.size()),120,result);
    require(status!=::ps2::utf8::Error::encoding,"label UTF-8 scalar encoding");
    require(status==::ps2::utf8::Error::none,"label length");
    for (auto c : result) {
        require(c == U'\n' || glyph_index(c)>=0, "unsupported native label glyph/control");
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
        if (!matches_bytes(g.address,g.bytes)) return false;
    return !b.guards.empty();
}
constexpr int menu_min_ink_width_per_mille = 700;
std::array<ui::Glyph, at1::caption_outline::glyph_count> pc_font;
bool pc_glyph(char32_t scalar, ui::Glyph &out) {
    const int index=glyph_index(scalar);
    if(index<0 || unsigned(index)>=pc_font.size()) return false;
    out=pc_font[unsigned(index)]; return true;
}
void prepare_pc_font() {
    const auto face=std::find_if(state.faces.begin(),state.faces.end(),
        [](const auto &f){return f.em==at1::pc_caption_font::source_em;});
    if(face==state.faces.end()) return;
    try {
        decltype(pc_font) next;
        for(unsigned i=0;i<next.size();++i)
            if(!at1::pc_caption_font::convert(face->glyphs[i],next[i])) return;
        pc_font=std::move(next);
        ui::pc_caption_rasterizer.store(pc_glyph,std::memory_order_release);
        std::fprintf(stderr,"[at1-native-ui] PC font: authenticated em19 contours; complete ASCII/Russian glyph coverage\n");
    } catch(const std::bad_alloc &) {
        std::fprintf(stderr,"[at1-native-ui] PC outline allocation failed; using complete platform font\n");
    }
}
// Coverage is rasterized from the same outlines at each requested size.
const DenseGlyph *glyph(const Face &face, char32_t c) {
    const int index = glyph_index(c);
    return index >= 0 && std::size_t(index) < face.glyphs.size() ? &face.glyphs[std::size_t(index)] : nullptr;
}
using at1::caption_outline::Mask;
using at1::caption_outline::dilate;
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
    case CaptionStyle::tint_mask:
    case CaptionStyle::status_neutral: return {9, 8, true};
    case CaptionStyle::system_option: return {13, 4, true};
    case CaptionStyle::save_empty: return {0, 28, false};
    case CaptionStyle::formation: return {12, 8, true};
    case CaptionStyle::shop_category: return {8, 6, true};
    case CaptionStyle::shop_page: case CaptionStyle::song_page: return {4, 5, true};
    case CaptionStyle::song_level: case CaptionStyle::song_total:
    case CaptionStyle::battle_total: return {6, 4, true};
    case CaptionStyle::command: return {16, 3, false};
    case CaptionStyle::turn_marker: return {0, 3, false};
    case CaptionStyle::result_name: case CaptionStyle::result_recovery: return {4, 6, false};
    case CaptionStyle::charge_harmony: case CaptionStyle::charge_boost: return {16, 8, true};
    case CaptionStyle::charge_level: return {8, 6, true};
    case CaptionStyle::charge_multiplier: return {9, 0, true};
    case CaptionStyle::enemy_name: return {9, 1, true};
    default: return {16, 8, false};
    }
}
// Retail draw authentication remains independent of the authored paint role.
constexpr unsigned status_mask_texture=67;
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
struct PlacedGlyph { const DenseGlyph *g; int x; };
struct CaptionRun {
    int left=100000, right=-1, top=100000, bottom=-1;
    int inset{}, width{};
};
// Measure exactly the contours that will be painted. No raster surfaces are
// allocated while looking for a size that fits a whole row family.
bool measure_caption(const Label &l,const Face &face,CaptionStyle style,CaptionRun &run,
                     std::vector<PlacedGlyph> *placed=nullptr) {
    const auto [inset, tracking, fit_width]=l.layout==1 ? CaptionMetrics{16,4,true} : caption_metrics(style);
    run.inset=inset;
    int pen25=400; // exact /25 dense-pixel units: space=.28em
    for (auto c:l.text) {
        const auto g=glyph(face,c); if (!g || c==U'\n') return false;
        if (c==U' ') { pen25 += int(face.em)*28; continue; }
        const int x=(pen25+100+12)/25;
        if(placed)placed->push_back({g,x});
        run.left=std::min(run.left,x); run.right=std::max(run.right,x+int(g->width));
        run.top=std::min(run.top,g->y); run.bottom=std::max(run.bottom,g->y+int(g->height));
        pen25 += (int(g->width)+tracking)*25;
        if (pen25>8192*25) return false;
    }
    if (run.right<=run.left) return false;
    const int source_width=run.right-run.left, margin=2*inset+8*l.padding;
    run.width=source_width;
    if (style==CaptionStyle::command) {
        run.width=(source_width*int(at1::battle_commands::ink_width_percent)+99)/100;
    } else if (fit_width) {
        // The two longest complete titles need 64-67% width; the longest
        // enemy name needs 69.58% after rounding to the 4x lattice.
        const int minimum_ink_width = l.layout==1 ? 620 : style == CaptionStyle::shop_category ? 550 :
            style == CaptionStyle::enemy_name ? 695 :
            style == CaptionStyle::system_option ? 650 : menu_min_ink_width_per_mille;
        run.width=std::min(source_width,l.width*4-margin);
        if (1000*run.width<minimum_ink_width*source_width) return false;
    }
    return run.width+margin<=l.width*4 && run.bottom-run.top+margin<=l.height*4;
}

int caption_baseline(const Face &face,int height) {
    const auto *cap=glyph(face,U'Н'), *tail=glyph(face,U'р');
    require(cap && tail,"caption face missing baseline glyphs");
    return (height*4-cap->y-tail->y-int(tail->height))/2;
}

struct CaptionLine { int em{}, baseline{}; };
std::vector<CaptionLine> catalog_lines(std::span<const Label> labels,
        std::span<const Source *const> sources,std::span<const Face> faces) {
    // The catalog carries an authored type scale, not a final pixel size.
    // Width varies with the Japanese word. The paint, alignment and line
    // box identify peers; generic menu ink also spans distinct size ranges
    // (e.g. a reward caption and a destination in equally tall cells).
    using Role=std::tuple<CaptionStyle,int,int,int,int>;
    std::map<Role,std::vector<std::size_t>> groups;
    for(std::size_t i=0;i<labels.size();++i) {
        const auto &l=labels[i];
        const auto paint=sources[i]->paint;
        if(l.layout || paint==CaptionStyle::system_option)continue; // existing fixed rails
        groups[{paint,l.align,l.height,l.preferred,paint==CaptionStyle::menu ? l.minimum : 0}].push_back(i);
    }
    std::vector<CaptionLine> lines(labels.size());
    for(const auto &[role,indices]:groups) {
        if(indices.size()<2)continue;
        const auto &first=labels[indices.front()];
        CaptionLine chosen;
        for(auto face=faces.rbegin();face!=faces.rend();++face) {
            const int em=int(face->em);
            if(em>first.preferred || em<first.minimum)continue;
            int low=0,high=first.height*4;
            const bool fits=std::all_of(indices.begin(),indices.end(),[&](auto i){
                const auto &l=labels[i];
                CaptionRun run;
                if(em<l.minimum || !measure_caption(l,*face,sources[i]->paint,run))return false;
                const int edge=run.inset+4*l.padding;
                low=std::max(low,edge-run.top);
                high=std::min(high,l.height*4-edge-run.bottom);
                return true;
            });
            if(!fits)continue;
            const int baseline=caption_baseline(*face,first.height);
            // A custom edit can exhaust the vertical margin even at its
            // minimum. Prefer a shared line, then a shared em with the
            // smallest necessary per-row adjustment, never clipped ink.
            if(!chosen.em)chosen={em,baseline};
            if(low>high)continue;
            chosen={em,std::clamp(baseline,low,high)};
            break;
        }
        // Incompatible custom edits keep their individual authored bounds;
        // never shrink below a minimum or lose an otherwise valid catalog.
        for(auto i:indices)lines[i]=chosen;
    }
    return lines;
}

bool outline_a(const Label &l, std::span<const Face> faces, ui::Canvas &canvas,
               int *baseline=nullptr, CaptionStyle style=CaptionStyle::menu, unsigned palette=0,
               CaptionLine line={}) {
    if(baseline) *baseline=-1;
    // CARD_MAGIC has three 256-entry banks. Entries 144 and 166 are flat
    // Page and caption ink; 97 and 70 are the level and total rims.
    struct SongColors { std::array<int,3> page, body, level, total; };
    static constexpr SongColors songs[]{
        {{100,106,144},{77,76,119},{182,184,202},{169,173,188}},
        {{132,107,123},{107,82,90},{198,189,189},{181,173,181}},
        {{107,123,132},{82,90,107},{189,189,198},{173,181,181}},
    };
    // Other sheets have their own CLUT numbering (e.g. card bank 3).
    // Only the CARD_MAGIC paint roles index this three-bank table.
    const bool song_ink = style==CaptionStyle::song_page || style==CaptionStyle::song_level ||
                          style==CaptionStyle::song_total;
    if(song_ink && palette>=std::size(songs))return false;
    const auto &song=songs[song_ink ? palette : 0];
    const bool status_gradient=style==CaptionStyle::status_gradient;
    const bool blue_gradient=style==CaptionStyle::menu || status_gradient;
    const bool multiplier=style==CaptionStyle::charge_multiplier;
    const bool charge=multiplier || style==CaptionStyle::charge_harmony ||
        style==CaptionStyle::charge_boost || style==CaptionStyle::charge_level;
    const auto charge_top=multiplier ? std::array{164,25,244} : style==CaptionStyle::charge_harmony ? std::array{255,242,255} :
        style==CaptionStyle::charge_boost ? std::array{243,224,255} : std::array{255,212,182};
    const auto charge_bottom=multiplier ? std::array{233,161,255} : style==CaptionStyle::charge_harmony ? std::array{244,36,207} :
        style==CaptionStyle::charge_boost ? std::array{164,0,230} : std::array{211,21,5};
    const auto charge_edge=multiplier ? std::array{104,0,142} : style==CaptionStyle::charge_harmony ? std::array{220,0,133} :
        style==CaptionStyle::charge_boost ? std::array{106,0,148} : std::array{123,10,5};
    const auto blue_top=status_gradient ? std::array{105,119,144} : std::array{106,119,145};
    const auto blue_bottom=status_gradient ? std::array{29,43,88} : std::array{48,62,102};
    const auto blue_rim=status_gradient ? std::array{212,220,243} : std::array{212,219,242};
    for (int em=l.preferred; em>=l.minimum; --em) {
        if(line.em && em!=line.em)continue;
        const auto face=std::find_if(faces.begin(),faces.end(),[&](const auto &f){return f.em==unsigned(em);});
        if (face==faces.end()) return false;
        CaptionRun run;
        std::vector<PlacedGlyph> placed;
        if(!measure_caption(l,*face,style,run,&placed))continue;
        const auto &[left,right,top,bottom,inset,bw]=run;
        const int source_width=right-left,bh=bottom-top;
        const int cw=l.width*4,ch=l.height*4;
        constexpr auto command_percent=at1::battle_commands::ink_width_percent;
        const int w=bw+2*inset,h=bh+2*inset;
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
             style == CaptionStyle::enemy_name || multiplier) ? 6 :
            style == CaptionStyle::shop_category ? 5 : 4;
        const bool plain=style==CaptionStyle::tint_mask || style==CaptionStyle::song_page ||
            style == CaptionStyle::turn_marker || is_result_style(style);
        const auto rim=style == CaptionStyle::save_empty || plain ? Mask{} : dilate(ink,w,h,radius);
        const auto dark=(style == CaptionStyle::formation || style == CaptionStyle::enemy_name) ? dilate(ink,w,h,8) :
            blue_gradient ? dilate(ink,w,h,5) : Mask{};
        const auto shade=blue_gradient || style==CaptionStyle::heading ? shadow(rim,w,h) : Mask{};
        const int free=cw-w-8*l.padding;
        const int ox=4*l.padding+(l.align==1 ? free/2 : l.align==2 ? free : 0);
        int oy=(ch-h)/2;
        if(line.em || l.layout==1 || style==CaptionStyle::system_option) {
            // Center one cap-to-descender band, not each word's lit pixels.
            // Keep unusually tall custom captions inside the reserved rim.
            const int target=line.em ? line.baseline : caption_baseline(*face,l.height);
            oy=std::clamp(target+top-inset,4*l.padding,ch-h-4*l.padding);
        }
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
            } else if (plain) {
                const auto color=style==CaptionStyle::result_recovery ? std::array{52,229,180} :
                    style==CaptionStyle::song_page ? song.page : std::array{255,255,255};
                pixel=over(0,color,ink[i]);
            } else if (style==CaptionStyle::song_level || style==CaptionStyle::song_total) {
                pixel=over(0,style==CaptionStyle::song_level ? song.level : song.total,rim[i]);
                pixel=over(pixel,song.body,ink[i]);
            } else if (style==CaptionStyle::battle_total) {
                pixel=over(0,{124,124,161},rim[i]);
                pixel=over(pixel,{11,12,64},ink[i]);
            } else if (style == CaptionStyle::stat || style == CaptionStyle::status_neutral) {
                pixel=over(0,{50,50,50},rim[i]);
                pixel=over(pixel,{255,255,255},ink[i]);
            } else if (style == CaptionStyle::enemy_name) {
                pixel=over(0,{2,2,2},(unsigned(dark[i])*182+127)/255);
                pixel=over(pixel,{128,101,227},rim[i]);
                pixel=over(pixel,{241,241,254},ink[i]);
            } else if (style == CaptionStyle::system_option) {
                // The original BGM and Japanese options share a dark silhouette
                // displaced below and to the right of the white keyline.
                constexpr int offset=6; // dense samples, 1.5 source pixels
                const auto cast=x>=offset && y>=offset ? rim[i-offset*(w+1)] : 0;
                pixel=over(0,{1,1,1},(unsigned(cast)*190+127)/255);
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
            } else if (style == CaptionStyle::shop_page) {
                // Dark flat ink like the printed page numbers beside it.
                // No contrast-destroying rim on the light item sheet.
                pixel=over(0,{81,84,119},ink[i]);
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

const enemy_label::PreparedCaption *prepare_enemy_name(unsigned index,const enemy_label::Caption &source) {
    static std::array<enemy_label::PreparedCaption,enemy_label::captions.size()> prepared;
    auto &entry=prepared[index];
    if (entry.width) return &entry;
    Label label;
    label.text=source.text;
    label.width=enemy_label::width_limit;
    label.height=int(source.height);
    label.preferred=14;
    label.minimum=11;
    ui::Canvas canvas;
    if (!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::enemy_name)) return nullptr;
    enemy_label::trim_to_ink(canvas,source.width);
    entry={canvas.width,at1_caption_image::prepare(canvas)};
    return &entry;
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
        return !text.empty() && outline_a(l,state.faces,source,&baseline,CaptionStyle::command) &&
            at1::battle_commands::prepare(source,baseline,result);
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
void prepare_battle_captions() {
    if(!state.ready)return;
    if(battle.attempted)return;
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
    const auto groups=at1::battle_text::caption_groups(loaded_words,
        os::env("PS2_AT1_NATIVE_BATTLE_NAMES"),os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS"),
        os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS"),os::env("PS2_AT1_NATIVE_BATTLE_STATS"));
    if(os::env("PS2_AT1_TEXT_GEOMETRY_TRACE")=="1")
        std::fprintf(stderr,"[at1-caption-geometry] battle-groups table=%d names=%d commands=%d headings=%d stats=%d\n",
            loaded_words!=nullptr,groups.names,groups.commands,groups.headings,groups.stats);
    const auto warn_fit=[](std::string_view id) {
        std::fprintf(stderr,"[at1-battle-text] %.*s does not fit its game slot; original sprite retained\n",
                     int(id.size()),id.data());
    };
    if(groups.names) {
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
    if (groups.headings) {
        const auto first = at1::battle_text::text_or(battle_words.headings[0],U"Рейватейль");
        const auto second = at1::battle_text::text_or(battle_words.headings[1],U"Команды");
        if (paint_battle_headings(first,second,battle.headings.prepared)) battle.headings.preset = 1;
        else warn_fit("battle headings");
    }
    if (groups.stats) {
        constexpr std::u32string_view labels[] = {U"HP",U"MP"};
        const auto catalog = material::sources.lease();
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
    if(groups.commands)
        battle.commands_ready=prepare_command_family(battle_words,battle.commands);
    for(auto &row:battle.commands)row.prepared.retain_caption();
    for(auto &row:battle.names)row.prepared.retain_caption(at1::image::ArtProfile::painted2d);
    battle.headings.prepared.retain_caption();
    for(auto &row:battle.stats)row.prepared.retain_caption();
}
bool battle_command_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    if(!battle.commands_ready || seam!=0x118b58 || widget!=0x4a39a8 || !span(sp,2320))return false;
    constexpr std::array<std::uint8_t,48> original_widget{
        48,222,73,0,24,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,232,182,148,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,
    };
    if(!matches_bytes(widget,std::span(original_widget).first<8>()) ||
       !matches_bytes(widget+10,std::span(original_widget).subspan<10>()))return false;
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
    return matches_bytes(0x49de30,sprites) &&
        matches_bytes(0x2ba4bc,caller) &&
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
    if(!matches_bytes(widget,std::span(original_widget).first<8>()) ||
       !matches_bytes(widget+10,std::span(original_widget).subspan<10>()))return false;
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
    return matches_bytes(0x49d970,sprites) &&
        matches_bytes(0x2b8bb4,caller) &&
        read<std::uint64_t>(sp+2216)==0x1163f4 && read<std::uint64_t>(sp+2256)==0x11907c &&
        read<std::uint64_t>(sp+2272)==0x2b8d70 && read<std::uint64_t>(sp+2296)==0x2b9264;
}

constexpr std::uint32_t battle_heading_widget = 0x4a3a38;
constexpr std::uint32_t battle_heading_sprite = 0x49e118;
bool battle_heading_source(std::uint32_t widget,std::uint32_t sp,std::uint32_t seam) {
    if (widget!=battle_heading_widget) return false;
    // This precedes the completed-packet geometry trace: a missing prepared
    // image or a rejected owner must not be indistinguishable from no draw.
    static const bool trace=os::env("PS2_AT1_TEXT_GEOMETRY_TRACE")=="1";
    static std::array<bool,3> logged{};
    const auto refuse=[&](unsigned reason,const char *name) {
        if(trace && !logged[reason]) {
            logged[reason]=true;
            std::fprintf(stderr,"[at1-caption-geometry] source=battle-heading result=%s widget=%08x sprite=%08x\n",
                name,unsigned(widget),unsigned(battle_heading_sprite));
        }
        return false;
    };
    if (!battle.headings.preset) return refuse(0,"not-prepared");
    if (seam!=0x118b58 || !span(sp,2280)) return refuse(1,"frame-refused");
    // Retail 1e6e54..1e6eb0 selects the separate song-panel list at 4a3a08.
    const auto hash=ram_source_hash(0x1e6e54,0x1e6eb0-0x1e6e54);
    if(hash!=0x59a07df0u || read<std::uint64_t>(sp+2216)!=0x1163f4 ||
        read<std::uint64_t>(sp+2256)!=0x11907c || read<std::uint64_t>(sp+2272)!=0x1e6eb0 ||
        read<std::uint32_t>(0x4a3a08)!=0x49e12c || read<std::uint32_t>(0x4a3a68)!=0x49e140 ||
        read<std::uint32_t>(0x4a3a98)!=0 || read<std::int16_t>(widget+4)!=7 ||
        read<std::int16_t>(widget+6)!=-20) return refuse(2,"owner-refused");
    return true;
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
                    std::uint16_t texture,unsigned x,unsigned y,unsigned width,unsigned height,
                    std::uint16_t variant=0,unsigned preserve_top=0) {
    const std::array<std::uint16_t,10> descriptor{
        texture, std::uint16_t(x), std::uint16_t(y), std::uint16_t(x+width-1),
        std::uint16_t(y+height-1), std::uint16_t(width), std::uint16_t(height), variant, 0, 0};
    for (unsigned i=0; i<descriptor.size(); ++i)
        if (read<std::uint16_t>(sprite+i*2)!=descriptor[i]) return false;
    return draw.vertices[0].u==x*16+8 && draw.vertices[0].v==(y+preserve_top)*16+8 &&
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
    namespace revision=source_memory_revision;
    static constexpr std::array<std::pair<unsigned,unsigned>,8> calls{{
        {0x2cfa14,0x0c0478f5}, {0x2d24a8,0x0c0478f5}, {0x11e428,0x0c047911},
        {0x11e4e0,0x0c046418}, {0x119074,0x0c0458ec}, {0x1163ec,0x0c045962},
        {0x118b88,0x0c04528a}, {0x114a68,0x0c0451fa}
    }};
    static_assert(std::all_of(calls.begin(),calls.end(),[](auto p) {
        return revision::covers_code(revision::Proof::map_captions,p.first,4);
    }));
    static revision::CachedCheck check;
    return check.matches(revision::revision(ram_identity(),revision::Proof::map_captions),[] {
        return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
    });
}

const at1_caption_image::PreparedImage &map_image(const map_label::Widget &widget,
                                          unsigned index,const map_label::Caption &row) {
    static std::array<at1_caption_image::PreparedImage,map_label::world_names.size()> normal,selected;
    static std::array<at1_caption_image::PreparedImage,map_label::town_names.size()> town;
    const auto style=widget.style==map_label::Style::town ? CaptionStyle::map_town :
        widget.style==map_label::Style::selected ? CaptionStyle::map_selected : CaptionStyle::map_place;
    auto &image=style==CaptionStyle::map_town ? town[index] :
        style==CaptionStyle::map_selected ? selected[index] : normal[index];
    if (!image.texture_width()) {
        ui::Canvas ink;
        require(paint_battle_label(row.name,int(row.width),int(row.height),style,ink),
                "native map caption does not fit its source slot");
        image=at1_caption_image::prepare(ink);
    }
    return image;
}

// Inventory embeds a second Triangle outside the IM footer, next to Page.
// Authenticate the active item sheet, not all uses of the same controller art.
bool draw_item_page_key(const Cpu &c,const Binding &b,unsigned widget,unsigned sp,screen_source::Draw &draw) {
    namespace input=at1_input_prompts;
    namespace coord=at1::ui_coordinates::source;
    if(input::title_device.load(std::memory_order_relaxed)!=input::Device::keyboard_mouse ||
       !same(b) || c.r[28].d[0]!=b.global_pointer || c.r[18].d[0]!=53)return false;
    const auto hint=at1_item_sheet::page_hint(sp);
    if(!hint || widget!=hint.widget ||
       draw.texture.image!=scene_source::ImageSource{0xadeae0u+53*320u,0,0} ||
       !caption_texels(at1_item_sheet::page_sprite,draw,53,0,66,20,22,3) || !resident(b))return false;
    const int x=read<std::int16_t>(hint.owner+8)+247;
    const int y=read<std::int16_t>(hint.owner+10)+int(hint.row);
    if(!source_bounds(draw,(coord::gs_origin_x+x)*16,(coord::gs_origin_y+y)*16,20,22))return false;
    ui::Canvas canvas;
    canvas.caption=input::load_keyboard_page_icon();
    if(!canvas.caption)return false;
    const auto &a=draw.vertices[0];
    canvas.x=x;canvas.y=y;canvas.width=20;canvas.height=22;
    canvas.tint=a.rgba;
    canvas.visual_owner={ui::VisualProducer::texture_label,widget,0};
    canvas.source_paint=ui::SourcePaint{x*16,y*16,(x+20)*16,(y+22)*16,a.z,a.rgba>>24,true};
    if(!ui::valid(canvas))return false;
    draw.canvas=std::move(canvas);
    ++stats.matched;++stats.submitted;
    return true;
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
    if(!map_source_code() || !resident(b)) return false;

    namespace coord=at1::ui_coordinates::source;
    const int x=read<std::int16_t>(unsigned(owner)+8)+w.x;
    const int y=read<std::int16_t>(unsigned(owner)+10)+w.y;
    if(!source_bounds(draw,(coord::gs_origin_x+x)*16,(coord::gs_origin_y+y)*16,
                      int(row.width),int(row.height))) return false;
    const auto opacity=draw.vertices[0].rgba>>24;
    if (opacity>128) return false;
    if (!opacity || x+int(row.width)<=0 || y+int(row.height)<=0 ||
        x>=coord::width || y>=coord::height) {
        draw.material_only=true;
    } else {
        constexpr std::uint64_t map_caption_image=0xca14000000000000ull;
        // The native sprite owns scissoring, tint and transition state.
        require(at1_caption_image::paint(c,map_image(w,index,row),
            {map_caption_image|sprite,0,0},row.u,row.v,draw),
            "Native map caption image could not match the source sprite");
    }
    ++stats.matched;++stats.submitted;
    return true;
}

const auto &result_images() {
    static const auto images=[] {
        std::array<at1_caption_image::PreparedImage,result_label::name_slots.size()+1+result_label::captions.size()> out;
        using namespace result_label;
        const auto prepare=[](std::u32string_view text,Slot slot,CaptionStyle style) {
            ui::Canvas ink;
            require(paint_battle_label(text,int(slot.width),int(slot.height),style,ink),
                    "native result caption does not fit its source slot");
            return at1_caption_image::prepare(ink);
        };
        for(unsigned i=0;i<name_slots.size();++i)
            out[i]=prepare(at1::battle_names::names[i],name_slots[i],CaptionStyle::result_name);
        out[name_slots.size()]=prepare(recovery_text,recovery_slot,CaptionStyle::result_recovery);
        for(unsigned i=0;i<captions.size();++i) {
            auto ink=captions[i].slot;
            // The separate grade digit begins inside the label's last few
            // columns. Leave those texels transparent, keeping the 50px UV.
            if(captions[i].panel==Panel::grades)ink.width-=6;
            out[name_slots.size()+1+i]=prepare(captions[i].text,ink,
                captions[i].panel==Panel::title ? CaptionStyle::heading : CaptionStyle::result_name);
        }
        return out;
    }();
    return images;
}

bool victory_party_owner(unsigned sp,unsigned index,const screen_source::Draw &draw,result_label::Slot slot,int x,int y) {
    if(read<std::uint64_t>(sp+2312)!=0x1163f4 || read<std::uint64_t>(sp+2352)!=0x322ef8)return false;
    const auto owner=read<std::uint64_t>(sp+2336),party=read<std::uint64_t>(sp+2344);
    if(owner>kRamSize-0x3ee2 || !span(unsigned(owner),0x3ee2) || (owner&3) ||
       party>=std::uint64_t(read<std::uint16_t>(unsigned(owner)+0x3ee0)) || party>=8)return false;
    const unsigned entry=unsigned(owner)+0x80+unsigned(party)*0x50;
    if(read<std::int16_t>(entry+0x38)!=int(index))return false;
    return source_bounds(draw,std::int64_t(read<int>(entry+4))+x*16,
                        std::int64_t(read<int>(entry+8))+y*16,int(slot.width),int(slot.height));
}

bool victory_panel_owner(unsigned sp,unsigned widget,const result_label::Caption &row,const screen_source::Draw &draw) {
    using namespace result_label;
    const auto x=read<std::int16_t>(widget+4),y=read<std::int16_t>(widget+6);
    // The total moves right when 323060 hides the two bonus widgets.
    if((x!=row.x && !(widget==0x4a4368 && x==256)) ||
       y!=row.y+25*int((widget-row.owner.widget)/grade_stride) || read<std::uint64_t>(sp+2312)!=0x1163f4)return false;
    if(row.panel==Panel::party)
        return victory_party_owner(sp,read<std::uint16_t>(names.widget+8),draw,row.slot,x,y);
    const auto caller=read<std::uint64_t>(sp+2352);
    const auto owner=read<std::uint64_t>(sp+(row.panel==Panel::items || row.panel==Panel::grades ? 2344 : 2336));
    if(owner>=kRamSize || (owner&3))return false;
    const auto result=unsigned(owner);
    const auto bounds=[&](std::int64_t left,std::int64_t top) {
        return source_bounds(draw,left+x*16,top+y*16,int(row.slot.width),int(row.slot.height));
    };
    unsigned position;
    switch(row.panel) {
    case Panel::title: if(caller!=0x322df0)return false;position=4;break;
    case Panel::money: if(caller!=0x322e28)return false;position=68;break;
    case Panel::stats: if(caller!=0x323098)return false;position=0x3c04;break;
    case Panel::grades: {
        // The list owner is s3 and the enemy row index is saved s6.
        const auto enemy=read<std::uint64_t>(sp+2288);
        if(caller!=0x323e8c || !span(result,434) || enemy>=4 || enemy>=read<std::uint16_t>(result+432))return false;
        position=52+unsigned(enemy)*96;
        break;
    }
    case Panel::items:
    case Panel::magic: {
        const bool magic=row.panel==Panel::magic;
        if(caller!=0x11907c || read<std::uint64_t>(sp+2368)!=(magic?0x3248c4u:0x323ca0u) ||
           !span(result,magic?0x9e80:41) || !read<std::uint8_t>(result+40))return false;
        if(magic && (read<std::uint16_t>(result+0x9e7e)>=3 ||
           read<std::uint16_t>(result+0x9e7e)!=read<std::uint16_t>(singers.widget+8)))return false;
        return bounds((1728+read<std::int16_t>(result+4))*16,(1824+read<std::int16_t>(result+6))*16);
    }
    default:return false;
    }
    return span(result,position+8) && bounds(read<int>(result+position),read<int>(result+position+4));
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
    static constexpr std::array<std::pair<unsigned,unsigned>,13> calls{{
        {0x322de8,0x0c0458ec}, {0x322e20,0x0c0458ec}, {0x322ef0,0x0c0458ec},
        {0x323090,0x0c0458ec}, {0x323c98,0x0c046418}, {0x323e84,0x0c0458ec},
        {0x3248bc,0x0c046418}, {0x324948,0x0c046418}, {0x3249ac,0x0c05ff49},
        {0x180048,0x0c06026f}, {0x18042c,0x0c06026f}, {0x180aa4,0x0c045962},
        {0x118c44,0x0c045652}
    }};
    static_assert(std::all_of(calls.begin(),calls.end(),[](auto p) {
        return revision::covers_code(revision::Proof::result_captions,p.first,4);
    }));
    static revision::CachedCheck check;
    return check.matches(revision::revision(ram_identity(),revision::Proof::result_captions),[] {
        return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
    });
}

bool draw_result_caption(Cpu &c,const Binding &b,screen_source::Draw &draw,bool stretched) {
    using namespace result_label;
    const auto sprite=c.r[17].d[0];
    if(sprite<captions.front().owner.sprites || sprite>captions.back().owner.sprites+20*captions.back().index)return false;
    const bool party=!stretched && sprite>=names.sprites && sprite<names.sprites+20*name_slots.size() &&
                     (sprite-names.sprites)%20==0;
    const auto info=std::find_if(captions.begin(),captions.end(),[&](const auto &row) {
        return !stretched && sprite==row.owner.sprites+20*row.index;
    });
    const bool overview=info!=captions.end();
    if(!party && !overview && sprite!=recovery.sprites)return false;
    auto owner=party ? names : overview ? info->owner : recovery;
    const auto index=party?unsigned(sprite-names.sprites)/20:overview?info->index:0;
    const auto slot=party ? name_slots[index] : overview ? info->slot : recovery_slot;
    const auto sp=c.r[29].d[0], context=c.r[16].d[0];
    if(!same(b) || state.faces.empty() || c.r[28].d[0]!=b.global_pointer ||
       sp>kRamSize-2576 || !span(unsigned(sp),2576) || (sp&15) || context>kRamSize-104 ||
       !span(unsigned(context),104) || (context&15))return false;
    const auto widget=read<std::uint64_t>(unsigned(sp)+40);
    if(overview && info->panel==Panel::grades) {
        const auto delta=widget-owner.widget;
        if(delta>=grade_stride*grade_count || delta%grade_stride)return false;
        owner.widget=unsigned(widget);
    }
    if(widget!=owner.widget || read<unsigned>(owner.widget)!=owner.sprites ||
       read<std::int16_t>(owner.widget+8)!=int(index) || read<std::int16_t>(owner.widget+10)!=0 ||
       c.r[stretched?19:18].d[0]!=owner.texture || draw.count!=2 || !draw.texture ||
       !draw.textured || !draw.fixed_uv || !draw.blend || draw.topology!=scene_source::WorldTopology::rectangle ||
       ((draw.texture.tex0>>26)&15)!=owner.tw || ((draw.texture.tex0>>30)&15)!=owner.th)return false;
    const auto kind=read<unsigned>(owner.widget+12);
    const bool animated=!party && !overview && kind==39;
    if(kind!=0 && !animated)return false;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    const auto tint=std::uint64_t(a.rgba)|(std::uint64_t(std::bit_cast<std::uint32_t>(a.q))<<32);
    const unsigned base=unsigned(sp)+(stretched?16:0);
    if(read<std::uint64_t>(base+48)!=(stretched?0x115980u:0x114a70u) ||
       read<std::uint64_t>(base+80)!=(stretched?0x118c4cu:0x118b90u) ||
       (stretched?read<std::uint64_t>(unsigned(sp)+56):c.r[23].d[0])!=context ||
       tint!=read<std::uint64_t>(0xa7a778) || a.rgba!=z.rgba || a.q!=z.q || a.z!=z.z)return false;
    const auto width=z.x-a.x,height=z.y-a.y;
    // The stretched writer uses 12.4 sizes directly, including fractional
    // pixels during the reward animation. Its registers and UVs prove the size.
    if(z.x<=a.x || z.y<=a.y ||
       (!stretched && (width!=slot.width*16 || height!=slot.height*16)) ||
       (stretched && (!animated || width!=c.r[18].w[0] || height!=c.r[20].w[0])))return false;
    const std::array<std::uint16_t,10> record{std::uint16_t(owner.texture),std::uint16_t(slot.u),std::uint16_t(slot.v),
        std::uint16_t(slot.u+slot.width-1),std::uint16_t(slot.v+slot.height-1),std::uint16_t(slot.width),
        std::uint16_t(slot.height),std::uint16_t(party || overview ? 0 : 256),0,0};
    for(unsigned i=0;i<record.size();++i)
        if(read<std::uint16_t>(unsigned(sprite)+i*2)!=record[i])return false;
    if(a.u!=slot.u*16+8 || a.v!=slot.v*16+8 ||
       z.u!=(slot.u+slot.width)*16+(stretched?slot.width*8/width:8) ||
       z.v!=(slot.v+slot.height)*16+(stretched?slot.height*8/height:8))return false;
    if(party) {
        if(read<std::int16_t>(owner.widget+4)!=16 || read<std::int16_t>(owner.widget+6)!=10 ||
           !victory_party_owner(base,index,draw,slot,16,10))return false;
    } else if(overview) {
        if(!victory_panel_owner(base,owner.widget,*info,draw))return false;
    } else if(read<unsigned>(owner.widget+4)!=0 ||
              (animated?!victory_recovery_animated(base):!victory_recovery_settled(base,draw,slot)))return false;
    if(!result_source_code())return false;
    const auto image_index=party ? index : unsigned(name_slots.size())+
        (overview ? 1u+unsigned(info-captions.begin()) : 0u);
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

struct ChargeImage {
    at1_caption_image::PreparedImage image;
    std::array<unsigned,4> ink{};
};

std::array<unsigned,4> charge_ink_uv(const ui::Canvas &canvas) {
    const unsigned w=canvas.width*canvas.raster_scale,h=canvas.height*canvas.raster_scale;
    unsigned left=w,top=h,right=0,bottom=0;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
        if(canvas.rgba[std::size_t(y)*w+x]>>24) {
            left=std::min(left,x);top=std::min(top,y);
            right=std::max(right,x+1);bottom=std::max(bottom,y+1);
        }
    require(left<right && top<bottom,"Native charge caption has no ink");
    // Keep one transparent texel for linear sampling of the outer glow.
    return {(left ? left-1 : 0)*16,(top ? top-1 : 0)*16,
            std::min(w,right+1)*16,std::min(h,bottom+1)*16};
}

const auto &charge_images() {
    static const auto images=[] {
        std::array<ChargeImage,charge_captions.size()> out;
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
                const auto canvas=render(source.text,source.height,24);
                out[i]={at1_caption_image::prepare(canvas),charge_ink_uv(canvas)};
                continue;
            }
            auto image=render(source.text,source.height/2,16);
            const auto line=render(source.second_line,source.height-image.height,16);
            image.rgba.insert(image.rgba.end(),line.rgba.begin(),line.rgba.end());
            image.height=source.height;
            out[i].image=at1_caption_image::prepare(image);
        }
        return out;
    }();
    return images;
}

// CON_MOJI4 contains the authored type-7 sign and the type-22 decimal
// sprites. Keep their live dimensions, tint and ordering while making both
// sample one immutable outline atlas.
constexpr unsigned charge_percent=0x4a18dc, charge_digits=0x4a1940, charge_texture=815;
constexpr unsigned charge_glyph_height=36, charge_atlas_columns=4;
constexpr std::uint64_t charge_multiplier_image=0xca12000000000004ull;
constexpr unsigned charge_glyph_width(unsigned index) {return index<10 ? 30u : 41u;}
constexpr std::array<unsigned,2> charge_atlas_origin(unsigned index) {
    return {index==10 ? 64u : 1+index%charge_atlas_columns*31,1+index/charge_atlas_columns*38};
}

at1_caption_image::PreparedImage charge_outline;
at1_caption_image::PreparedImage render_charge_outline(const at1::caption_outline::Font &font) {
    const std::u32string_view scalars=U"0123456789%";
    Face face{32,std::vector<DenseGlyph>(at1::caption_outline::glyph_count)};
    for(const auto scalar:scalars)face.glyphs[glyph_index(scalar)]=font.rasterize(scalar,face.em);
    constexpr unsigned scale=4;
    ui::Canvas atlas{0,0,31*charge_atlas_columns,38*3,{},scale};
    const auto pitch=atlas.width*scale;
    atlas.rgba.resize(std::size_t(pitch)*atlas.height*scale);
    for(unsigned i=0;i<scalars.size();++i) {
        Label label;
        label.preferred=label.minimum=32;
        label.align=1;
        label.width=int(charge_glyph_width(i));
        label.height=int(charge_glyph_height);
        label.text.assign(1,scalars[i]);
        ui::Canvas glyph;
        require(outline_a(label,std::span(&face,1),glyph,nullptr,CaptionStyle::charge_multiplier),
            "Native charge glyph does not fit its authored bounds");
        const auto [x,y]=charge_atlas_origin(i);
        const auto stride=glyph.width*scale;
        for(unsigned row=0;row<glyph.height*scale;++row)
            std::copy_n(glyph.rgba.data()+row*stride,stride,atlas.rgba.data()+(y*scale+row)*pitch+x*scale);
    }
    return at1_caption_image::prepare(atlas);
}

bool charge_source_code() {
    namespace revision=source_memory_revision;
    static constexpr std::array<std::pair<unsigned,unsigned>,6> calls{{
        {0x115920,0x0c045333}, {0x118878,0x0c04563c}, {0x307a20,0x0c046418},
        {0x307a38,0x0c046418}, {0x307a50,0x0c046418}, {0x307b20,0x0c046418}
    }};
    static_assert(std::all_of(calls.begin(),calls.end(),[](auto p){
        return revision::covers_code(revision::Proof::charge_captions,p.first,4);
    }));
    static revision::CachedCheck check;
    return check.matches(revision::revision(ram_identity(),revision::Proof::charge_captions),[] {
        return std::all_of(calls.begin(),calls.end(),[](auto p){return read<unsigned>(p.first)==p.second;});
    });
}

void paint_charge_glyph(Cpu &c,unsigned index,unsigned u,unsigned v,screen_source::Draw &draw) {
    const auto [x,y]=charge_atlas_origin(index);
    const auto scale=charge_outline.raster_scale();
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    require(at1_caption_image::paint(c,charge_outline,{charge_multiplier_image,0,0},
        {(x*16+a.u-u*16)*scale,(y*16+a.v-v*16)*scale,
         (x*16+z.u-u*16)*scale,(y*16+z.v-v*16)*scale},draw),
        "Native charge multiplier paint does not match the sprite UVs");
    ++stats.matched;++stats.submitted;
}

void paint_charge_digit(Cpu &c,unsigned glyph,screen_source::Draw &draw) {
    if(glyph<charge_digits || glyph>=charge_digits+200 || (glyph-charge_digits)%20)return;
    const auto index=(glyph-charge_digits)/20;
    const auto u=(index%8)*31, v=index<8 ? 99u : 136u;
    namespace revision=source_memory_revision;
    constexpr auto proof=revision::Proof::charge_captions;
    static_assert(revision::covers_data(proof,charge_digits,200));
    static revision::CachedCheck check;
    if(!check.matches(revision::revision(ram_identity(),proof),[] {
        for(unsigned i=0;i<10;++i) {
            const unsigned p=charge_digits+20*i,x=(i%8)*31,y=i<8?99:136;
            const std::array<unsigned,10> record{charge_texture,x,y,x+29,y+35,30,36,0,0,0};
            for(unsigned k=0;k<record.size();++k)if(ld16(p+2*k)!=record[k])return false;
        }
        return true;
    }) || !charge_source_code())return;
    paint_charge_glyph(c,index,u,v,draw);
}

bool draw_charge_caption(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    const auto sprite=c.r[17].d[0];
    const auto row=std::find_if(charge_captions.begin(),charge_captions.end(),[sprite](auto &value){return value.sprite==sprite;});
    const bool percent=sprite==charge_percent;
    if ((!percent && row==charge_captions.end()) || state.faces.empty() || !same(b)) return false;
    constexpr ChargeCaption percent_source{0x4a8058,charge_percent,0x307a58,62,136,41,36,
        CaptionStyle::charge_multiplier,{}};
    const auto &source=percent ? percent_source : *row;
    const auto sp=c.r[29].d[0], context=c.r[16].d[0];
    constexpr unsigned texture=charge_texture;
    constexpr scene_source::ImageSource image{0xadeae0u+texture*320u,0,0};
    if (sp>kRamSize-2392 || !span(unsigned(sp),2392) || (sp&15) || context>kRamSize-104 ||
        !span(unsigned(context),104) || (context&15) || c.r[28].d[0]!=b.global_pointer ||
        read<std::uint64_t>(unsigned(sp)+40)!=source.widget || read<std::uint64_t>(unsigned(sp)+56)!=context ||
        read<std::uint64_t>(unsigned(sp)+64)!=0x115928 || read<std::uint64_t>(unsigned(sp)+96)!=0x118880 ||
        read<std::uint64_t>(unsigned(sp)+2328)!=0x1163f4 || read<std::uint64_t>(unsigned(sp)+2368)!=0x11907c ||
        read<std::uint64_t>(unsigned(sp)+2384)!=source.caller || read<unsigned>(source.widget)!=source.sprite ||
        (!percent && read<unsigned>(source.widget+4)) || read<unsigned>(source.widget+8) || read<unsigned>(source.widget+12)!=7 ||
        read<unsigned>(0x96812c)!=0x116ae8 || c.r[19].d[0]!=texture || draw.texture.image!=image ||
        draw.count!=2 || !draw.textured || !draw.fixed_uv || !draw.blend ||
        draw.topology!=scene_source::WorldTopology::rectangle) return false;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    if (a.x>=z.x || a.y>=z.y || a.rgba!=z.rgba || a.q!=z.q || a.z!=z.z ||
        (std::uint64_t(a.rgba)|(std::uint64_t(std::bit_cast<std::uint32_t>(a.q))<<32))!=read<std::uint64_t>(0xa7a778)) return false;
    const auto width=z.x-a.x,height=z.y-a.y;
    const std::array<std::uint16_t,10> record{texture,std::uint16_t(source.u),std::uint16_t(source.v),
        std::uint16_t(source.u+source.width-1),std::uint16_t(source.v+source.height-1),
        std::uint16_t(source.width),std::uint16_t(source.height),0,0,0};
    for (unsigned i=0;i<record.size();++i)
        if (read<std::uint16_t>(source.sprite+i*2)!=record[i]) return false;
    if (width!=c.r[18].w[0] || height!=c.r[20].w[0] || a.u!=source.u*16+8 || a.v!=source.v*16+8 ||
        z.u!=(source.u+source.width)*16+source.width*8/width ||
        z.v!=(source.v+source.height)*16+source.height*8/height || !charge_source_code() || !resident(b)) return false;
    if(percent) {
        paint_charge_glyph(c,10,source.u,source.v,draw);
        return true;
    }
    const auto index=unsigned(row-charge_captions.begin());
    const auto &caption=charge_images()[index];
    const scene_source::ImageSource identity{0xca12000000000001ull+index,0,0};
    const bool rail=source.second_line.empty() && at1_battle_numbers_source::charge_caption_owner(c,source.sprite);
    require(rail ? at1_caption_image::paint(c,caption.image,identity,caption.ink,draw) :
                   at1_caption_image::paint(c,caption.image,identity,source.u,source.v,draw),
            "Native charge caption paint does not match the sprite UVs");
    ++stats.matched;++stats.submitted;
    return true;
}

void draw_projected_save_caption(Cpu &c,const Binding &binding,screen_source::Draw &draw) {
    constexpr unsigned sprite=0x4157d0, atlas_index=18, atlas_width=256, atlas_height=128;
    constexpr float u=73.f,v=66.f,width=163.f,height=16.f;
    constexpr scene_source::ImageSource atlas{0xadeae0u+atlas_index*320u,0,0};
    const auto stack=c.r[29].w[0];
    // 30CF60 projects a complete carousel slot through 12DDBC and 12DE10.
    // Other widgets reuse the fogged strip writer and the same save atlas.
    if (!same(binding) || !span(stack,136) ||
        read<std::uint64_t>(stack+64)!=0x12de68 || read<std::uint64_t>(stack+104)!=0x12ddec ||
        read<std::uint64_t>(stack+128)!=0x30d0f4 ||
        draw.count!=4 || draw.topology!=scene_source::WorldTopology::strip || draw.fixed_uv ||
        !draw.fog || !draw.textured || draw.texture.image!=atlas ||
        ((draw.texture.tex0>>26)&15)!=8 || ((draw.texture.tex0>>30)&15)!=7) return;
    for (unsigned i=0;i<draw.count;++i) {
        const auto &p=draw.vertices[i];
        const auto s=(u+.5f+(i&1 ? width : 0.f))/atlas_width;
        const auto t=(v+.5f+(i&2 ? height : 0.f))/atlas_height;
        if (!(p.q>0.f && std::abs(p.s/p.q-s)<=1e-6f && std::abs(p.t/p.q-t)<=1e-6f)) return;
    }
    const auto label=std::find_if(state.labels.begin(),state.labels.end(),[](const auto &row){return row.sprite==sprite;});
    if (label==state.labels.end() || !label->source_image || !resident(binding)) return;
    const auto source=std::find_if(binding.sources.begin(),binding.sources.end(),
        [](const auto &row){return row.sprite==sprite && row.paint==CaptionStyle::save_empty;});
    if (source==binding.sources.end() || !matches_bytes(sprite,source->bytes)) return;
    constexpr std::uint64_t owner=0xca13000000000000ull;
    const auto &image=*label->source_image;
    const auto x_scale=float(image.raster_scale())/float(image.texture_width()), y_scale=float(image.raster_scale())/float(image.texture_height());
    draw.paint=screen_source::ImagePaint{at1_caption_image::texture(c,image,{owner|sprite,0,0},draw)};
    draw.paint->projective_uv=screen_source::ImagePaint::ProjectiveUv{
        atlas_width*x_scale,atlas_height*y_scale,-u*x_scale,-v*y_scale};
    ++stats.matched;++stats.submitted;
}

std::span<const std::uint8_t> localize_battle_turn_image(const at1_tim2_transfer::RamUpload &payload) {
    const auto &layout=payload.value;
    // Retail registry 810 names fpack/battle.fp member 56, TURNICON2.tim.
    // 108e58 copies its power-of-two T8 rows unchanged into the upload.
    constexpr auto descriptor=at1_texture_manager::battle_turn_descriptor;
    constexpr unsigned size=128;
    constexpr at1::identity::Hash original{
        0xdc,0x90,0x06,0x14,0x16,0xef,0x53,0xbd,0x4c,0x74,0xec,0x06,0x2a,0x9d,0xc1,0x3d,
        0x39,0x8d,0x45,0xed,0x48,0xa0,0xa5,0x46,0x14,0x60,0x6e,0x48,0xb0,0x56,0x36,0xd0
    };
    if (layout.source!=scene_source::ImageSource{descriptor,0,0} ||
        !state.ready || state.faces.empty() ||
        layout.width!=size || layout.height!=size || payload.bytes!=size*size ||
        !ps2::gs::is_eight(layout.format)) return {};
    const auto source=payload.observe();
    if (at1::identity::sha256(source.pixels)!=original) return {};

    struct Marker {
        unsigned x,y,width,height;
        std::uint8_t last_ink_index;
        std::array<std::uint8_t,5> palette;
        std::u32string_view text;
    };
    // These are glyph bounds inside descriptors 4a11ec and 4a122c.
    // The white BOSS ink shares a narrow strip with the magenta enemy icon.
    // Only its grayscale indices belong to the label. ACTION is outside its frame.
    // The pinned TIM has one CLUT: its entries 0 and 1 are transparent and
    // both labels reuse the existing grayscale/magenta ramps from that bank.
    static constexpr std::array markers{
        Marker{0,48,10,36,54,{0,15,20,47,54},U"БОСС"},
        Marker{119,47,9,47,255,{1,55,59,65,70},U"ХОД"},
    };
    static const auto pixels=[&] {
        std::vector<std::uint8_t> result(source.pixels.begin(),source.pixels.end());
        for (const auto &marker:markers) {
            Label label;
            label.text=marker.text;
            label.width=int(marker.height);
            label.height=int(marker.width);
            label.preferred=label.minimum=11;
            label.align=1;
            ui::Canvas canvas;
            require(outline_a(label,state.faces,canvas,nullptr,CaptionStyle::turn_marker),
                    "Native turn queue label exceeds its source glyph bounds");

            constexpr unsigned density=4, max_coverage=128*density*density;
            for (unsigned y=0;y<marker.height;++y) for (unsigned x=0;x<marker.width;++x) {
                auto &index=result[(marker.y+y)*size+marker.x+x];
                if (index>marker.last_ink_index) continue;
                // Keep the source orientation (baseline points up the turn rail).
                const auto row=x*density, column=(marker.height-1-y)*density;
                unsigned coverage=0;
                for (unsigned sy=0;sy<density;++sy) for (unsigned sx=0;sx<density;++sx)
                    coverage+=canvas.rgba[(row+sy)*marker.height*density+column+sx]>>24;
                index=marker.palette[(4*coverage+max_coverage/2)/max_coverage];
            }
        }
        return result;
    }();
    return pixels;
}


// Only a valid battle table opts into the indexed Russian annotations. The
// labels catalogue (and its font) can be selected independently.
bool battle_annotations_enabled() {
    const auto path=os::env("PS2_AT1_BATTLE_TEXT");
    if(path.empty())return false;
    try { (void)at1::battle_text::load_runtime(os::path(path)); }
    catch(const std::exception &) { return false; }
    return true;
}

// AT_RING is a source-authored 4-bit sheet; both live status rows refer to
// the same 7 entries of 4a1d10. Localize the semantic atlas cells before any
// projection, selection, draw or animation; keep the indexed material, every
// palette bank, descriptor, transparent texel and all neighboring art intact.
std::span<const std::uint8_t> localize_battle_ring_image(const at1_tim2_transfer::RamUpload &payload) {
    constexpr unsigned size=256, cell=16, y0=239;
    constexpr auto descriptor=at1_texture_manager::battle_ring_descriptor;
    constexpr at1::identity::Hash original{
        0x63,0x8a,0x89,0x61,0x14,0x14,0x18,0x3f,0x1f,0xec,0x97,0xe4,0xab,0x8c,0xfa,0x62,
        0x01,0x36,0x44,0x13,0x5c,0xe4,0xb5,0x95,0xe7,0x2c,0x59,0xb8,0xc8,0x6a,0xd0,0xc9};
    const auto &layout=payload.value;
    // T4, T4HL and T4HH carry the same packed index plane at this boundary.
    // Keep the transfer's format and authenticate the complete plane below.
    if (layout.source!=scene_source::ImageSource{descriptor,0,0} || !state.ready ||
        layout.width!=size || layout.height!=size || payload.bytes!=size*size/2 ||
        at1_tim2_transfer::transfer_bits(layout.format)!=4) return {};
    if(!battle_annotations_enabled())return {};
    const auto source=payload.observe();
    if(at1::identity::sha256(source.pixels)!=original) return {};
    struct Marker {
        unsigned bank;
        std::array<std::uint8_t,5> ramp;
        std::u32string_view text;
    };
    // White-backed attack/defense/speed, then colored-fire/ice/wind/thunder.
    // These ramps are subsets of the existing per-bank glyph colors, ordered
    // from original background to foreground. No new CLUT colors are needed.
    static constexpr std::array markers{
        Marker{2,{1,12,8,11,14},U"А"},
        Marker{3,{1,12,13,14,15},U"З"},
        Marker{4,{1,3,4,5,6},U"С"},
        Marker{2,{13,10,6,2,5},U"О"},
        Marker{3,{6,8,10,3,5},U"Л"},
        Marker{4,{8,10,5,12,15},U"В"},
        Marker{5,{4,7,9,12,15},U"М"},
    };
    // Verify the exact immutable sprite ranges and banks. The two row owners
    // select these entries dynamically, so their live positions and indices
    // must not be used as translation identity.
    for (unsigned i=0;i<markers.size();++i) {
        const auto x=cell*i;
        const std::array<std::uint16_t,10> words{789,std::uint16_t(x),y0,
            std::uint16_t(x+cell-1),y0+cell-1,cell,cell,std::uint16_t(markers[i].bank),0,0};
        for (unsigned j=0;j<words.size();++j)
            if(read<std::uint16_t>(0x4a1d10u+i*20+j*2)!=words[j]) return {};
    }
    // The font/catalog is a process-once State, like the battle-text snapshot.
    // Cache only successful preparation in that owner, not a local static
    // which would permanently capture an earlier failed glyph attempt.
    if(state.ring_annotation_pixels.empty()) {
        std::vector<std::uint8_t> result(source.pixels.begin(),source.pixels.end());
        constexpr unsigned density=4, max_coverage=128*density*density, inset=1, ink_size=cell-2*inset;
        for(unsigned i=0;i<markers.size();++i) {
            const auto &marker=markers[i];
            Label label;
            label.text=marker.text;label.width=label.height=ink_size;
            label.preferred=label.minimum=14;label.align=1;
            ui::Canvas canvas;
            if(!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::turn_marker))
                return {}; // retain the complete original family
            for(unsigned y=0;y<cell;++y) for(unsigned x=0;x<cell;++x) {
                const unsigned at=(y0+y)*size+cell*i+x, shift=(at&1u)*4u;
                auto &packed=result[at/2];
                if(((packed>>shift)&15u)==0) continue; // preserve the silhouette exactly
                unsigned coverage=0;
                if(x>=inset && x<cell-inset && y>=inset && y<cell-inset)
                    for(unsigned sy=0;sy<density;++sy) for(unsigned sx=0;sx<density;++sx)
                        coverage+=canvas.rgba[((y-inset)*density+sy)*ink_size*density+(x-inset)*density+sx]>>24;
                const auto index=marker.ramp[(4*coverage+max_coverage/2)/max_coverage];
                packed=std::uint8_t((packed&~(15u<<shift))|(unsigned(index)<<shift));
            }
        }
        state.ring_annotation_pixels=std::move(result);
    }
    return state.ring_annotation_pixels;
}

// CON_MOJI3.TIM (battle.fp #25). Both effect paths at 2bc024/2bc134 select
// the same sprite table. Keep the two original arrows and sample their own
// vertical color ramp for the letters, without taking over the animated draw.
std::span<const std::uint8_t> localize_resistance_image(const at1_tim2_transfer::RamUpload &payload) {
    constexpr unsigned size=256;
    constexpr at1::identity::Hash original{
        0x55,0x73,0xf5,0xbc,0xeb,0xe5,0xe9,0x25,0x23,0x94,0x56,0xd5,0x51,0xbf,0x94,0xc1,
        0x6a,0x7a,0xc8,0x9f,0x9f,0x8e,0xb2,0xd0,0x2d,0x04,0x6c,0x4d,0xc8,0xfd,0x35,0xf1};
    const auto &layout=payload.value;
    if(layout.source!=scene_source::ImageSource{at1_texture_manager::battle_effect_descriptor,0,0} ||
       !state.ready || layout.width!=size || layout.height!=size || payload.bytes!=size*size/2 ||
       at1_tim2_transfer::transfer_bits(layout.format)!=4 || !battle_annotations_enabled())return {};
    const auto source=payload.observe();
    if(at1::identity::sha256(source.pixels)!=original)return {};
    // The per-bank antialias entries mix the gradient with the light (up)
    // or dark (down) outline in the upper, middle and lower bands.
    struct Effect {
        unsigned id,sprite,v,width,height,bank;
        std::array<unsigned,3> fringe;
        std::u32string_view text;
    };
    static constexpr std::array effects{
        Effect{22,0x4a179c, 26,151,21,0,{4,4,6},U"Защита от огня"},
        Effect{23,0x4a17b0, 48,151,21,1,{3,2,15},U"Защита от огня"},
        Effect{24,0x4a17c4, 70,192,21,6,{4,4,5},U"Защита от молний"},
        Effect{25,0x4a17d8, 92,194,21,7,{14,1,13},U"Защита от молний"},
        Effect{26,0x4a17ec,114,143,20,2,{5,4,3},U"Защита от льда"},
        Effect{27,0x4a1800,135,143,21,3,{5,3,2},U"Защита от льда"},
        Effect{31,0x4a1850,157,163,20,8,{5,6,9},U"Защита от ветра"},
        Effect{32,0x4a1864,178,163,21,9,{7,6,5},U"Защита от ветра"},
    };
    for(const auto &e:effects) {
        if(read<unsigned>(0x890a28+4*e.id)!=e.sprite)return {};
        const std::array<unsigned,10> record{814,0,e.v,e.width-1,e.v+e.height-1,e.width,e.height,e.bank,0,0};
        for(unsigned j=0;j<record.size();++j)
            if(read<std::uint16_t>(e.sprite+2*j)!=record[j])return {};
    }
    if(!state.resistance_pixels.empty())return state.resistance_pixels;
    std::vector<std::uint8_t> result(source.pixels.begin(),source.pixels.end());
    for(const auto &e:effects) {
        constexpr unsigned inset=20;
        Label label;
        label.text=e.text;label.width=int(e.width-2*inset);label.height=20;
        label.align=1;label.preferred=label.minimum=16;
        ui::Canvas canvas;
        if(!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::tint_mask)) {
            label.preferred=14;label.minimum=11;
            if(!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::tint_mask))return {};
        }
        const auto scale=canvas.raster_scale,pitch=canvas.width*scale;
        Mask body(canvas.rgba.size());
        std::transform(canvas.rgba.begin(),canvas.rgba.end(),body.begin(),[](auto p){return p>>24;});
        const auto rim=dilate(body,int(pitch),int(canvas.height*scale),int(2*scale));
        // The text rim touches the arrowheads. A rectangular cut would leave
        // English fragments near the tips or erase the edge of the arrows.
        constexpr std::array<unsigned,20> arrow{14,15,16,17,18,19,20,20,20,20,20,20,20,17,17,17,17,17,17,17};
        const auto center=[&](unsigned y){return source.pixels[(e.v+y)*size/2+4]>>4;};
        for(unsigned y=0;y<e.height;++y) {
            const auto edge=y==20 ? 17 : arrow[e.bank%2 ? 19-y : y];
            for(unsigned x=edge;x<e.width-edge;++x) {
                unsigned fill=0,outline=0;
                if(x>=inset && x<e.width-inset && y<canvas.height)
                    for(unsigned dy=0;dy<scale;++dy)for(unsigned dx=0;dx<scale;++dx) {
                        const auto i=(y*scale+dy)*pitch+(x-inset)*scale+dx;
                        fill+=body[i];outline+=rim[i];
                    }
                const auto area=scale*scale;
                const unsigned ink=fill>=88*area ? center(y) : fill>=32*area ? e.fringe[y/7] :
                                   outline>=64*area ? center(0) : 0;
                const unsigned shift=4*(x%2);
                auto &packed=result[(e.v+y)*size/2+x/2];
                packed=std::uint8_t((packed&~(15u<<shift))|(ink<<shift));
            }
        }
    }
    state.resistance_pixels=std::move(result);
    return state.resistance_pixels;
}

// HEROINE_STATUS (status.fp #4): the graph frame, gauge and legends are
// baked into two adjoining sprites. Localize the original indexed surface
// before either sprite is sampled; the live graph and numbers are separate.
std::span<const std::uint8_t> localize_status_chart(const at1_tim2_transfer::RamUpload &payload) {
    constexpr unsigned size=256;
    constexpr at1::identity::Hash original{
        0xca,0xf7,0x41,0x8a,0x19,0x2a,0x66,0xcc,0xdb,0xfd,0x6a,0x5d,0x60,0xbf,0xea,0x1c,
        0x84,0x78,0x8e,0x2d,0x5e,0x48,0x6c,0x98,0x44,0xed,0xb7,0xef,0xdd,0x67,0x09,0xd5};
    const auto &layout=payload.value;
    if(!state.ready || layout.source!=scene_source::ImageSource{at1_texture_manager::heroine_status_descriptor,0,0} ||
       layout.width!=size || layout.height!=size || payload.bytes!=size*size || !gs::is_eight(layout.format))return {};
    constexpr std::array<std::uint16_t,20> sprites{
        58,0,200,114,255,115,56,0,0,0, 58,115,85,235,255,121,171,0,0,0};
    for(unsigned i=0;i<sprites.size();++i)
        if(read<std::uint16_t>(0x412810+2*i)!=sprites[i])return {};
    const auto source=payload.observe();
    if(at1::identity::sha256(source.pixels)!=original)return {};
    if(!state.status_chart_pixels.empty())return state.status_chart_pixels;

    // Sample the intact dithered margins on each scanline, preserving the
    // upper plate's 45-degree cut and the lower plate's horizontal edge.
    struct Band {unsigned x,y,w,h,margin; int em,align; std::u32string_view text;};
    constexpr std::array bands{
        Band{157,95,65,20,222,19,2,U"Рост"},
        Band{123,115,99,20,222,19,2,U"заряда"},
        Band{123,152,102,21,122,16,1,U"Защита от GD"},
        Band{11,208,104,21,9,16,1,U"Гармония"},
    };
    std::vector<std::uint8_t> pixels(source.pixels.begin(),source.pixels.end());
    for(const auto &band:bands) {
        Label label;
        label.text=band.text;label.width=int(band.w);label.height=int(band.h);
        label.preferred=label.minimum=band.em;label.align=band.align;
        ui::Canvas canvas;
        if(!outline_a(label,state.faces,canvas,nullptr,CaptionStyle::tint_mask))return {};
        const auto scale=canvas.raster_scale;
        const auto coverage=[&](unsigned x,unsigned y) {
            unsigned sum=0;
            for(unsigned dy=0;dy<scale;++dy)for(unsigned dx=0;dx<scale;++dx)
                sum+=canvas.rgba[((y*scale+dy)*band.w+x)*scale+dx]>>24;
            return sum/(scale*scale);
        };
        for(unsigned y=0;y<band.h;++y)for(unsigned x=0;x<band.w;++x) {
            const auto u=band.x+x,v=band.y+y;
            const auto margin=band.margin==222 && u+v<254 ? 120u : band.margin;
            const auto background=source.pixels[v*size+margin+(u&3)];
            const auto ink=coverage(x,y),shade=x && y>=2 ? coverage(x-1,y-2) : 0u;
            // Original periwinkle lettering and offset shadow, in the
            // source CLUT. Leave coverage outside these four bands alone.
            pixels[v*size+u]=ink>=106 ? 215 : ink>=76 ? 181 : ink>=44 ? 131 : ink>=20 ? 79 :
                            shade>=76 ? 19 : shade>=32 ? 28 : background;
        }
    }
    state.status_chart_pixels=std::move(pixels);
    return state.status_chart_pixels;
}

std::span<const std::uint8_t> localize_annotation_image(const at1_tim2_transfer::RamUpload &payload) {
    if(payload.value.source.object==at1_texture_manager::heroine_status_descriptor)
        return localize_status_chart(payload);
    if(payload.value.source.object==at1_texture_manager::battle_effect_descriptor)
        return localize_resistance_image(payload);
    if(payload.value.source.object==at1_texture_manager::battle_ring_descriptor)
        return localize_battle_ring_image(payload);
    return localize_battle_turn_image(payload);
}

}

bool load_catalog(const std::filesystem::path &path, const Binding &b, std::string &error) {
    error.clear();
    if (state.attempted) { error = "native labels are process-once/cold-boot"; return false; }
    state.attempted = true;
    state.requested = !path.empty();
    if (path.empty()) return true;
    try {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        require(bool(f), "cannot open PS2_AT1_NATIVE_LABELS");
        const auto n = f.tellg();
        require(n >= 84 && n <= 512 * 1024, "native label package bounds");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
        f.seekg(0); f.read(reinterpret_cast<char *>(bytes.data()), n);
        require(bool(f), "truncated native labels");
        require(std::equal(bytes.begin(), bytes.begin() + 8, "AT1LBL3\0"), "native label format");
        require(ps2::crc32(std::span(bytes).first(bytes.size() - 4)) ==
                ps2::load<std::uint32_t>(bytes.data() + bytes.size() - 4), "caption package CRC32");
        const auto catalog_digest = at1::identity::sha256(bytes);
        bytes.resize(bytes.size() - 4);
        require(std::equal(b.elf_sha256.begin(), b.elf_sha256.end(), bytes.begin() + 8) &&
                std::equal(b.profile_sha256.begin(), b.profile_sha256.end(), bytes.begin() + 40),
                "native label source binding drift");
        std::size_t at = 72;
        const auto word = [&]() {
            require(bytes.size() - at >= 4, "truncated label row");
            const auto v = ps2::load<std::uint32_t>(bytes.data() + at);
            at += 4;
            return v;
        };
        const auto count = word();
        require(count && count <= b.sources.size(), "native label row count");
        const auto font_size = word();
        require(font_size && font_size <= bytes.size() - at, "caption font extent");
        const auto font_bytes = std::span(bytes).subspan(at, font_size);
        at += font_size;

        std::array<bool, 33> sizes{};
        for (auto em : {11, 12, 13, 14, 16, 19, 24}) sizes[em] = true;
        std::vector<Label> labels;
        std::vector<const Source *> sources;
        labels.reserve(count);
        sources.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            Label l;
            l.preset = word();
            l.layout = word();
            require(l.preset == 1 && l.layout <= 2, "unknown caption preset/layout");
            l.sprite = word();
            const auto source = std::find_if(b.sources.begin(), b.sources.end(),
                [&](const auto &s) { return s.sprite == l.sprite; });
            require(source != b.sources.end(), "unknown native label sprite");
            require(std::none_of(labels.begin(), labels.end(), [&](const auto &p) { return p.sprite == l.sprite; }),
                    "duplicate native label");
            const auto number = [&](unsigned low, unsigned high) {
                const auto value = word();
                require(low <= value && value <= high, "native label numeric bounds");
                return int(value);
            };
            l.preferred = number(8, 32); l.minimum = number(8, l.preferred);
            l.align = number(0, 2); l.padding = number(0, 16);
            l.width = number(1, 432); l.height = number(1, 268);
            l.preserve_top=source->preserve_top;
            require(!l.preserve_top || !l.layout,"cannot move a partial System caption");
            require((l.layout == 1 && l.width == 154 && l.height == 32) ||
                    (l.layout == 2 && source->sibling.owner!=SiblingOwner::none &&
                     l.align == 2 && l.width == source->sibling.width && source->sibling.gap<=16 &&
                     l.height == ps2::load<std::int16_t>(source->bytes.data() + 12)) ||
                    (l.layout == 0 && (l.width == ps2::load<std::int16_t>(source->bytes.data() + 10) ||
                        (source->paint==CaptionStyle::system_option && l.width==system_width)) &&
                     l.height + int(l.preserve_top) == ps2::load<std::int16_t>(source->bytes.data() + 12)), "native label geometry drift");
            const auto size = word();
            require(size > 0 && size <= 480 && size <= bytes.size() - at, "label UTF-8 bounds");
            l.text = utf8(std::span(bytes).subspan(at, size));
            at += size;
            require(l.text.find(U'\n') == std::u32string::npos, "caption preset line grammar");
            for (int em = l.minimum; em <= l.preferred; ++em) sizes[em] = true;
            labels.push_back(std::move(l));
            sources.push_back(&*source);
        }
        require(at == bytes.size(), "trailing native label bytes");

        const at1::caption_outline::Font font(font_bytes);
        std::vector<Face> faces;
        for (unsigned em = 8; em < sizes.size(); ++em) {
            if (!sizes[em]) continue;
            Face face;
            face.em = em;
            face.glyphs.reserve(numero_index+1);
            for (unsigned i = 0; i < at1::caption_outline::glyph_count; ++i)
                face.glyphs.push_back(font.rasterize(at1::caption_outline::scalar(i), em));
            face.glyphs.push_back(font.rasterize(U'№',em));
            faces.push_back(std::move(face));
        }
        // The picker and the character sheet share the translated string, not
        // its role. Only the picker occupies the full menu heading rail.
        ui::Canvas status_title;
        const auto title=std::find_if(labels.begin(),labels.end(),[](const auto &v){return v.layout==1;});
        const auto lines=catalog_lines(labels,sources,faces);
        for (std::size_t i = 0; i < labels.size(); ++i) {
            auto &label = labels[i];
            const auto &source = *sources[i];
            if (!outline_a(label, faces, label.prepared, nullptr, source.paint,source.bytes[14],lines[i]))
                throw std::runtime_error("caption text exceeds authored bounds for sprite " + std::to_string(label.sprite));
            // Item and Shop category tabs share the authored sprite atlas.
            // Replace its ink within the draw so TEST, depth and tint still
            // belong to the tab, including the first inventory frame.
            if (label.layout || source.resident_ink || source.paint == CaptionStyle::shop_category ||
                source.paint == CaptionStyle::save_empty || source.paint == CaptionStyle::system_option) {
                label.source_image=at1_caption_image::prepare(label.prepared);
                label.prepared={};
            } else label.prepared.retain_caption();
            if(label.sprite==0x411f88 && title!=labels.end()) {
                Label picker;
                picker.text=label.text;
                picker.layout=1; picker.width=title->width; picker.height=title->height;
                picker.preferred=title->preferred; picker.minimum=title->minimum;
                picker.align=1;
                if(outline_a(picker,faces,status_title))status_title.retain_caption();
            }
            label.text.clear();
        }
        charge_outline=render_charge_outline(font);
        state.faces = std::move(faces); state.labels = std::move(labels); state.profile = b.profile_sha256;
        state.status_title=std::move(status_title);
        state.catalog_digest = catalog_digest;
        state.ready = true;
        charge_glyph=paint_charge_digit;
        prepare_pc_font();
        projected_save_caption=draw_projected_save_caption;
        system_caption=[](std::uint32_t sprite) {
            const auto it=std::find_if(state.labels.begin(),state.labels.end(),[=](const auto &l){return l.sprite==sprite;});
            return it!=state.labels.end() && it->source_image ?
                SystemCaption{unsigned(it->width),it->preserve_top} : SystemCaption{};
        };
        state.shared_titles = std::any_of(state.labels.begin(),state.labels.end(),[](const Label &l){return l.layout==1;});
        stats.loaded = state.labels.size();
        stats.font_glyphs = state.faces.size() * state.faces.front().glyphs.size();
        stats.prepared = state.labels.size();
        at1_texture_manager::annotation_paint.store(localize_annotation_image,std::memory_order_release);
        std::fprintf(stderr, "[at1-labels] loaded=%zu; explicit PS2_AT1_NATIVE_LABELS; native source sprites own unchanged labels\n", state.labels.size());
        return true;
    } catch (const std::exception &e) { error = e.what(); return false; }
}
bool state_requires_cold_boot() { return state.ready; }
bool checkpoint_identity(std::array<std::uint8_t, 32> &digest) {
    if (state.ready) {
        digest = state.catalog_digest;
        return true;
    }
    if (state.requested || !os::env("PS2_AT1_NATIVE_LABELS").empty()) return false;
    digest = {};
    return true;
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
            (void)result_images();
            (void)charge_images();
        }
    }
}
static unsigned title_parent(const Cpu &c,const Binding &b,unsigned seam,unsigned widget,unsigned sp) {
    if (!shared_titles(b) || seam!=0x116690 || widget!=0x419760 || read<std::int16_t>(widget+4)!=130 || read<std::int16_t>(widget+6)!=19 ||
        c.r[22].d[0]!=1728*16 || c.r[30].d[0]!=1824*16 || !span(sp,2344) ||
        read<std::uint64_t>(sp+2216)!=0x1163f4 || read<std::uint64_t>(sp+2256)!=0x11907c ||
        read<std::uint64_t>(sp+2272)!=0x11e4e8 || read<std::uint64_t>(sp+2304)!=0x11e430) return 0;
    const auto owner=read<std::uint64_t>(sp+2224);
    if (owner<0x100064 || owner>kRamSize-200 || !span(unsigned(owner)-100,300) ||
        read<std::uint64_t>(sp+2288)!=owner || read<std::uint32_t>(unsigned(owner))!=widget ||
        read<std::uint32_t>(unsigned(owner)-100)!=0x418170 ||
        read<std::uint32_t>(unsigned(owner)+8)!=0 || read<std::uint32_t>(unsigned(owner)+96)!=1) return 0;
    const auto caller=read<std::uint64_t>(sp+2336);
    const auto index=read<std::uint16_t>(widget+8);
    if(index==6 || index==7) {
        // 3097e0 binds the title at carousel+100. Unlike 2bfb44, 30bfb0
        // saves the screen context in s0, not the title owner. It draws no
        // secondary heading. 30c138 selects index 6 (Save) or 7 (Load).
        const auto carousel=unsigned(owner)-100;
        if(caller!=0x30bfe8 || !span(sp,2368) || !span(carousel,63104) ||
           read<std::uint64_t>(sp+2320)!=0xade9c0 || !span(b.global_pointer-20544,4) ||
           read<unsigned>(b.global_pointer-20544)!=carousel ||
           read<std::uint16_t>(carousel+63078)!=(index==6 ? 3 : 2) ||
           read<unsigned>(0x30bfd8)!=0x8f85afc0 || read<unsigned>(0x30bfdc)!=0x24a50064 ||
           read<unsigned>(0x30bfe0)!=0x0c0478f5 || read<unsigned>(0x30bfe4)!=0x0200202d)return 0;
        const auto parent=read<std::uint64_t>(sp+2360);
        return parent==0x30c31c || parent==0x30c3a0 ? unsigned(owner) : 0;
    }
    if(caller!=0x2bfb88 || read<std::uint64_t>(sp+2320)!=owner ||
       read<std::uint32_t>(unsigned(owner)+100)!=0x426c90 ||
       read<std::uint32_t>(unsigned(owner)+108)!=(20u<<16|209u))return 0;
    return unsigned(owner);
}

// Status and Equip both cover the picker title with 2c4178's name plate.
// The translated title extends past the plate. A list can remain attached
// after backing out, so follow the actor sentinel and both 11e3d4 gates.
static std::optional<bool> name_plate_visible(unsigned name) {
    if(!span(name,204) || read<unsigned>(0x2c41a0)!=0x10940019)return {};
    const auto actor=read<unsigned>(name+200);
    if(actor>=8 && actor!=0xffffffffu)return {};
    if(read<unsigned>(name)!=0x419820 && !(actor==0xffffffffu && !read<unsigned>(name)))return {};
    return actor<8 && read<std::uint8_t>(name+17) && read<std::uint8_t>(name+44);
}

static bool equip_name_covers_title(unsigned owner,unsigned sp) {
    // 30dafc passes s1+1216 to 2bfb44, which saves s1 and draws its
    // title at +100. The later call passes the same s1+0xf950 to 2c4178.
    return owner>=1316 && span(sp,2376) && read<std::uint64_t>(sp+2368)==0x30db58 &&
        read<std::uint64_t>(sp+2360)==owner-1316 && read<unsigned>(0x30db4c)==0x262504c0 &&
        read<unsigned>(0x30db50)==0x0c0afed1 && read<unsigned>(0x30dbb4)==0x3405f950 &&
        read<unsigned>(0x30dbb8)==0x02252821 && read<unsigned>(0x30dbbc)==0x0c0b105e &&
        name_plate_visible(owner-1316+0xf950).value_or(false);
}

static bool draw_status_title(const Cpu &c,const Binding &b,unsigned sp,screen_source::Draw &draw) {
    const auto owner=title_parent(c,b,0x116690,0x419760,sp);
    if(owner<1316 || !span(sp,2376) || read<std::uint64_t>(sp+2368)!=0x2c2824 ||
       read<std::uint64_t>(sp+2352)!=owner-1316 || read<unsigned>(0x2c281c)!=0x0c0afed1 ||
       read<unsigned>(0x2c28b0)!=0x0c0b105e ||
       c.r[18].d[0]!=121 || draw.texture.image!=scene_source::ImageSource{0xadeae0u+121*320u,0,0} ||
       !caption_texels(0x411da8,draw,121,70,78,104,25) ||
       !source_bounds(draw,(1728+78)*16,(1824+19)*16,104,25) || !resident(b))return false;
    const auto covered=name_plate_visible(owner-1316+0x150a0);
    if(!covered)return false;
    const auto label=std::find_if(state.labels.begin(),state.labels.end(),[](const auto &v){return v.sprite==0x411f88;});
    if(label==state.labels.end() || !label->prepared.caption)return false;
    if(*covered)draw.material_only=true;
    else {
        auto canvas=state.status_title.caption ? state.status_title : label->prepared;
        const auto &a=draw.vertices[0],&z=draw.vertices[1];
        canvas.x=130-int(canvas.width)/2; canvas.y=19+std::max(0,(25-int(canvas.height))/2);
        canvas.tint=a.rgba;
        canvas.visual_owner={ui::VisualProducer::texture_label,0x419760,0};
        canvas.source_paint=ui::SourcePaint{int(a.x)-1728*16,int(a.y)-1824*16,
            int(z.x)-1728*16,int(z.y)-1824*16,a.z,a.rgba>>24,true};
        if(!ui::valid(canvas))return false;
        draw.canvas=std::move(canvas);
    }
    ++stats.matched;
    return true;
}

static bool live_status_stat(const Cpu &c,unsigned sp,unsigned widget,unsigned sprite) {
    if(sprite!=critical_status_sprite)return false;
    const auto list=at1_status_panel::list(c,sp,widget);
    return list && widget==list+29*48 && read<unsigned>(list)==0x411020 &&
        read<unsigned>(list+16)==396 && read<unsigned>(list+20)==181 &&
        read<unsigned>(widget+4)==0x009c000b;
}

static bool draw_prepared(Cpu &live, Cpu &c, const Binding &b, std::uint32_t seam, std::uint32_t sprite,
                         screen_source::Draw &draw) {
    if (seam != 0x118b58 && seam != 0x116690) return false;
    prepare_catalog(b);
    if (!same(b)) return false;
    prepare_battle_captions();
    const auto widget = c.r[21].w[0], context = c.r[23].w[0], sp = c.r[29].w[0];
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
    if(sprite==0x411da8 && seam==0x116690 && widget==0x419760 && index==20 && widget_table==0x411c18)
        return draw_status_title(c,b,sp,draw);
    constexpr scene_source::ImageSource status_atlas{0xadeae0u+status_mask_texture*320u,0,0};
    if (status_caption_sprite(sprite) && (seam!=0x118b58 || index!=0 ||
        (!status_caption_widget(widget,sprite) && !live_status_stat(c,sp,widget,sprite)) ||
        c.r[18].d[0]!=status_mask_texture || draw.texture.image!=status_atlas))
        return false;
    if (heading && !caption_texels(sprite,draw,786,38,63,83,40)) return false;
    if (stat>=0 && !caption_texels(sprite,draw,785,stat==0 ? 192 : 218,85,stat==0 ? 26 : 28,14)) return false;
    const Label *row=nullptr;
    SiblingAnchor sibling;
    if(supplementary) {
        if(!resident(b))return false;
        row=command ? &battle.commands[unsigned(index)] : name ? &battle.names[unsigned(index)] :
            heading ? &battle.headings : &battle.stats[unsigned(stat)];
    } else {
        const auto found=std::find_if(state.labels.begin(),state.labels.end(),[&](const auto &l){return l.sprite==sprite;});
        if(found==state.labels.end())return false;
        row=&*found;
        const auto original=std::find_if(b.sources.begin(),b.sources.end(),[&](const auto &v){return v.sprite==sprite;});
        if(original==b.sources.end() || !matches_bytes(sprite,original->bytes) || !resident(b)) {
            ++stats.refused;return false;
        }
        sibling=original->sibling;
        const auto texture=ps2::load<std::uint16_t>(original->bytes.data());
        const auto x=ps2::load<std::uint16_t>(original->bytes.data()+2);
        const auto y=ps2::load<std::uint16_t>(original->bytes.data()+4);
        const auto width=ps2::load<std::uint16_t>(original->bytes.data()+10);
        const auto height=ps2::load<std::uint16_t>(original->bytes.data()+12);
        const auto paint=original->paint;
        if (paint==CaptionStyle::save_empty) return false;
        const bool fixed_source=paint==CaptionStyle::system_option || original->preserve_top;
        if (original->resident_ink || fixed_source || paint==CaptionStyle::status_gradient || paint==CaptionStyle::formation ||
            paint==CaptionStyle::shop_category) {
            const scene_source::ImageSource image{0xadeae0u+unsigned(texture)*320u,0,0};
            if ((fixed_source && (seam!=0x118b58 || index!=0)) || c.r[18].d[0]!=texture || draw.texture.image!=image)
                return false;
        }
        if (!caption_texels(sprite,draw,texture,x,y,width,height,original->bytes[14])) return false;
    }
    std::optional<int> sibling_left;
    if (row->layout == 2) {
        switch (sibling.owner) {
        case SiblingOwner::item_sheet_counter:
            if (seam == 0x118b58) sibling_left=at1_item_sheet::page_counter_left(sp-96,widget);
            break;
        case SiblingOwner::none: break;
        }
        if(!sibling_left)return false;
    }
    unsigned title_owner=0;
    if (row->layout == 1) {
        // Widen a title only with its real menu/carousel parent frame,
        // including the 11e3d4 update wrapper (32 bytes).
        // A copied widget or the same atlas ID cannot opt in.
        title_owner=title_parent(c,b,seam,widget,sp);
        if(!title_owner)return false;
    }
    if (c.r[22].d[0] > 65535 || c.r[30].d[0] > 65535) return false;
    const auto original_width=read<std::int16_t>(sprite+10);
    const auto original_height=read<std::int16_t>(sprite+12);
    auto fx = c.r[22].sd[0] + (std::int64_t(read<std::int16_t>(widget + 4)) -
        (seam == 0x116690 ? (row->layout ? row->width : original_width)/2 : 0))*16;
    const auto fy = c.r[30].sd[0] + std::int64_t(read<std::int16_t>(widget + 6)) * 16;
    // Match the completed author bounds before preparing the replacement.
    const auto source_x=c.r[22].sd[0]+(std::int64_t(read<std::int16_t>(widget+4))-
        (seam==0x116690 ? original_width/2 : 0))*16;
    const auto source_y=c.r[30].sd[0]+std::int64_t(read<std::int16_t>(widget+6))*16;
    const auto actual_x0 = draw.vertices[0].x;
    const auto actual_x1 = draw.vertices[1].x;
    const auto right = source_x + original_width*16;
    // Resolve the anchor from the authored sibling, never from the width
    // of the old text. The sibling and its hit coordinates stay untouched.
    if (sibling_left) fx=c.r[22].sd[0]+(std::int64_t(*sibling_left)-row->width-sibling.gap)*16;
    static const bool geometry_trace=os::env("PS2_AT1_TEXT_GEOMETRY_TRACE")=="1";
    static at1::caption_geometry::Trace trace;
    const auto geometry=[&](at1::caption_geometry::Result result) {
        if(!geometry_trace)return;
        using GeometrySource=at1::caption_geometry::Source;
        const auto source = command ? GeometrySource::battle_command : name ? GeometrySource::battle_name :
            heading ? GeometrySource::battle_heading : stat>=0 ? GeometrySource::battle_stat : GeometrySource::menu;
        const int canvas_width=row->source_image ? row->width : int(row->prepared.width);
        const int canvas_height=row->source_image ? row->height : int(row->prepared.height);
        trace.write(stderr,{source,result,widget,sprite,stat>=0 ? stat : index,
            canvas_width,canvas_height,
            source_x,source_y,right,source_y+original_height*16,
            std::int64_t(actual_x0),std::int64_t(draw.vertices[0].y),
            std::int64_t(actual_x1),std::int64_t(draw.vertices[1].y),fx,fy});
    };
    if(!source_bounds(draw,source_x,source_y,original_width,original_height)) {
        geometry(at1::caption_geometry::Result::packet_mismatch);return false;
    }
    const auto rgba = read<std::uint32_t>(0xa7a778);
    if ((rgba >> 24) > 128 || c.r[31].d[0]!=seam) return false;
    if(title_owner && sprite==0x411cf4 && index==11 && c.r[18].d[0]==62 &&
       draw.texture.image==scene_source::ImageSource{0xadeae0u+62*320u,0,0} &&
       equip_name_covers_title(title_owner,sp)) {
        draw.material_only=true;
        ++stats.matched;
        return true;
    }
    if (row->source_image) {
        // Menus reuse immutable ink and keep the original sprite's blend,
        // alpha test, depth and tint through opening and closing fades.
        constexpr std::uint64_t menu_caption_image=0xca13000000000000ull;
        const scene_source::ImageSource source{menu_caption_image|sprite,0,0};
        const auto &image=*row->source_image;
        if (row->layout || row->width!=original_width || row->preserve_top) {
            const auto ink_width=unsigned(row->width)*16,ink_height=unsigned(row->height)*16;
            const auto ink_y=fy+row->preserve_top*16;
            if (fx<0 || ink_y<0 || fx+ink_width>65535 || ink_y+ink_height>65535) return false;
            // The field menu can still publish the retail list directly,
            // without prepare_root_scene. Keep the original logo in this
            // FIFO slot and apply the same System paint to the lower band.
            if(row->preserve_top) {
                const auto submit=screen_source::submit.load(std::memory_order_acquire);
                if(!submit)return false;
                auto logo=draw;
                logo.vertices[1].y=unsigned(ink_y);
                logo.vertices[1].v=draw.vertices[0].v+row->preserve_top*16;
                logo.material.second_context=logo.context!=0;
                require(submit(live,logo),"Native System artwork submission failed");
                draw.vertices[0].y=logo.vertices[1].y;
                draw.vertices[0].v=logo.vertices[1].v;
            }
            require(at1_caption_image::paint(c,image,source,{0,0,ink_width*image.raster_scale(),ink_height*image.raster_scale()},draw),
                    "Native menu title exceeds its resident image");
            draw.paint->bounds=std::array<unsigned,4>{unsigned(fx),unsigned(ink_y),
                unsigned(fx)+ink_width,unsigned(ink_y)+ink_height};
        } else {
            require(at1_caption_image::paint(c,image,source,
                read<std::uint16_t>(sprite+2),read<std::uint16_t>(sprite+4),draw),
                "Native menu caption image could not match the source sprite");
        }
        geometry(at1::caption_geometry::Result::prepared);
        ++stats.matched;
        return true;
    }
    if(supplementary && row->prepared.caption) {
        const auto slot=command ? material::commands+unsigned(index) : name ? material::names+unsigned(index) :
            heading ? material::headings : material::stats+unsigned(stat);
        if(const auto original=material::original(slot)) {
            const auto &rect=material::slots[slot];
            const auto &sheet=material::sheets[unsigned(rect.atlas)];
            const auto tex0=draw.texture.tex0;
            const unsigned psm=(tex0>>20)&63u;
            const bool format=psm==sheet.psm || (sheet.psm==0x13 && ps2::gs::is_eight(psm)) ||
                (sheet.psm==0x14 && ps2::gs::is_four(psm));
            if(!format || ((tex0>>26)&15u)!=sheet.width_bits || ((tex0>>30)&15u)!=sheet.height_bits ||
               !caption_texels(sprite,draw,read<std::uint16_t>(sprite),rect.x,rect.y,rect.width,rect.height))return false;
            draw.caption=screen_source::CaptionPaint{row->prepared.caption,original,
                {rect.x,rect.y,rect.width,rect.height}};
            geometry(at1::caption_geometry::Result::prepared);
            ++stats.matched;
            return true;
        }
    }
    // Only the integer Canvas needs whole-pixel placement. A resident sprite
    // keeps the authenticated 12.4 source position and the original scissor.
    if (fx % 16 || fy % 16 || fx < 1728 * 16 || fy < 1824 * 16 || fx > 3775 * 16 || fy > 3871 * 16) return false;
    if (!row->prepared.caption) {
        geometry(at1::caption_geometry::Result::layout_refused);
        ++stats.layout_refused;
        return false;
    }
    auto canvas = row->prepared;
    canvas.visual_owner={ui::VisualProducer::texture_label,widget,0};
    canvas.x = int(fx / 16 - 1728);
    canvas.y = int(fy / 16 - 1824);
    geometry(at1::caption_geometry::Result::prepared);
    canvas.tint=rgba;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    canvas.source_paint=ui::SourcePaint{int(a.x)-1728*16,int(a.y)-1824*16,
        int(z.x)-1728*16,int(z.y)-1824*16,a.z,a.rgba>>24,true};
    if (!ui::valid(canvas)) return false;
    ++stats.matched;
    // The prepared image remains in this source draw's ordered native slot.
    draw.canvas=std::move(canvas);
    return true;
}
bool draw_source(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    prepare_catalog(b);
    static const bool requested = !os::env("PS2_AT1_BATTLE_TEXT").empty() ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_NAMES")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_STATS")=="1";
    if(!requested && !same(b))return false;
    const auto sp=c.r[29].d[0],context=c.r[16].d[0],sprite=c.r[17].d[0];
    if(draw_result_caption(c,b,draw,false))return true;
    if(sp>kRamSize-2440 || (sp&15) || !span(unsigned(sp),2440) ||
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
    if(sprite==at1_item_sheet::page_sprite && index==0)return draw_item_page_key(c,b,unsigned(widget),unsigned(sp),draw);
    if(const auto *map_widget=map_label::widget(unsigned(widget)))
        return draw_map_caption(c,b,*map_widget,unsigned(index),unsigned(sprite),unsigned(sp),draw);
    if(enemy_label::owns_widget(unsigned(widget))) {
        if(!same(b) || state.faces.empty() || c.r[28].d[0]!=b.global_pointer || !resident(b)) return false;
        if(!enemy_label::draw(c,unsigned(widget),unsigned(index),unsigned(sprite),unsigned(sp),draw,prepare_enemy_name))
            return false;
        if(draw.paint) { ++stats.matched; ++stats.submitted; }
        return true;
    }
    Cpu source=c;source.r[29].d[0]=sp+96;source.r[21].d[0]=widget;
    const unsigned seam=read<std::uint32_t>(unsigned(widget)+12)?0x116690:0x118b58;
    source.r[31].d[0]=seam;
    if(!draw_prepared(c,source,b,seam,unsigned(sprite),draw))return false;
    ++stats.submitted;
    return true;
}
bool draw_stretched_source(Cpu &c,const Binding &b,screen_source::Draw &draw) {
    prepare_catalog(b);
    return draw_result_caption(c,b,draw,true) || draw_charge_caption(c,b,draw);
}

bool draw_system_source(Cpu &c,std::uint32_t sprite,screen_source::Draw &draw) {
    if(!startup_binding)return false;
    const auto &b=*startup_binding;
    prepare_catalog(b);
    if(!same(b) || !resident(b))return false;
    const auto original=std::find_if(b.sources.begin(),b.sources.end(),[=](const auto &v){
        return v.sprite==sprite && (v.paint==CaptionStyle::system_option || v.preserve_top);
    });
    const auto label=std::find_if(state.labels.begin(),state.labels.end(),[=](const auto &v){return v.sprite==sprite;});
    if(original==b.sources.end() || label==state.labels.end() || !label->source_image || label->layout)return false;
    const auto field=[&](unsigned offset){return ps2::load<std::uint16_t>(original->bytes.data()+offset);};
    const scene_source::ImageSource image{0xadeae0u+unsigned(field(0))*320u,0,0};
    const unsigned top=original->preserve_top;
    if(draw.texture.image!=image || !caption_texels(sprite,draw,field(0),field(2),field(4),field(10),field(12),0,top) ||
       (draw.vertices[0].rgba>>24)>128)return false;
    const scene_source::ImageSource identity{0xca13000000000000ull|sprite,0,0};
    const auto &ink=*label->source_image;
    const auto &origin=draw.vertices[0];
    const unsigned w=unsigned(label->width)*16, h=unsigned(label->height)*16;
    if(!source_bounds(draw,origin.x,origin.y,field(10),field(12)-int(top)) ||
       origin.x+w>65535 || origin.y+h>65535)return false;
    require(at1_caption_image::paint(c,ink,identity,{0,0,w*ink.raster_scale(),h*ink.raster_scale()},draw),
            "Native System caption image could not match its owned sprite");
    draw.paint->bounds=std::array<unsigned,4>{origin.x,origin.y,origin.x+w,origin.y+h};
    ++stats.matched;++stats.submitted;
    return true;
}

Counters counters() { return stats; }
}


