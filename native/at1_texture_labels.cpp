#include "at1_native_packets.hpp"
#include "ps2/ee_live.hpp"
#include "at1_texture_labels.hpp"
#include "at1_battle_commands.hpp"
#include "at1_battle_names.hpp"
#include "at1_caption_geometry.hpp"
#include "at1_rodin_pc_font.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace ps2::at1_texture_labels {
namespace {
namespace ui = at1::native_ui;
constexpr std::uint32_t table = 0x411c18;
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
struct State { bool attempted{}, ready{}; std::vector<Face> faces; std::array<std::uint8_t, 32> profile{}; std::vector<Label> labels; } state;
Counters stats;
struct Font { ui::Raster raster{}; unsigned em{}; } caption_font;
bool span(std::uint32_t a, std::size_t n) { return a >= 0x100000 && n <= kRamSize && a <= kRamSize - n; }
bool packet_pointer(std::uint32_t a) {
    // Original 10694c owns SPR DMA semantics. This predicate never dereferences
    // packet pointers through PS2_RAM, including 70000000/70002000.
    return span(a, 0) || (a >= kScratchpadBase && a - kScratchpadBase < kScratchpadSize);
}
template<class T> T read(std::uint32_t a) { return ps2::load<T>(PS2_RAM + a); }
void require(bool b, const char *why) { if (!b) throw std::runtime_error(why); }
std::u32string utf8(std::span<const std::uint8_t> b) {
    std::u32string result;
    for (std::size_t i = 0; i < b.size();) {
        char32_t c = b[i++];
        if (c >= 0xc2 && c <= 0xdf) {
            require(i < b.size() && (b[i] & 0xc0) == 0x80, "label UTF-8 continuation");
            c = ((c & 31) << 6) | (b[i++] & 63);
        } else require(c < 128, "label UTF-8 scalar encoding");
        require(c == U'\n' || (c >= 32 && c <= 126) || (c >= U'А' && c <= U'я') || c == U'Ё' || c == U'ё', "unsupported native label glyph/control");
        result += c;
    }
    require(!result.empty() && result.size() <= 120, "label length");
    require(result.front() != U'\n' && result.back() != U'\n' && result.find(U"\n\n") == std::u32string::npos &&
        std::count(result.begin(), result.end(), U'\n') < 4, "label line grammar");
    return result;
}
bool same(const Binding &b) { return state.ready && state.profile == b.profile_sha256; }
bool resident(const Binding &b) {
    for (const auto &g : b.guards)
        if (!span(g.address, g.bytes.size()) || !std::equal(g.bytes.begin(), g.bytes.end(), PS2_RAM + g.address)) return false;
    return !b.guards.empty();
}
constexpr std::array<std::uint8_t, 32> rodin_sha{9,135,197,121,68,181,5,231,188,98,181,30,252,33,2,148,42,172,185,236,115,90,66,118,232,101,114,168,200,190,90,199};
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
    const auto face=std::find_if(state.faces.begin(),state.faces.end(),[](const auto &f){return f.em==24;});
    if(face==state.faces.end() || face->glyphs.size()!=161) return;
    try {
        std::array<ui::Glyph,161> next;
        for(unsigned i=0;i<161;++i)
            if(!at1::rodin_pc_font::convert_high(face->glyphs[i],next[i])) return;
        pc_font=std::move(next);
        ui::pc_caption_rasterizer.store(pc_glyph,std::memory_order_release);
        std::fprintf(stderr,"[at1-native-ui] PC font: authenticated Rodin catalog; complete ASCII/Russian 96px atlas\n");
    } catch(const std::bad_alloc &) {
        std::fprintf(stderr,"[at1-native-ui] PC high atlas unavailable; complete platform-font fallback retained\n");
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
bool outline_a(const Label &l, const std::vector<Face> &faces, ui::Canvas &canvas, int *baseline=nullptr, bool battle_palette=false) {
    if(baseline) *baseline=-1;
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
            pen25 += (int(g->width)+8)*25;
            if (pen25>8192*25) return false;
        }
        if (placed.empty()) return false;
        const int bw=right-left,bh=bottom-top,extra=int(std::ceil(bh*.20));
        const int w=bw+extra+32,h=bh+32, cw=l.width*4,ch=l.height*4;
        if (w+8*l.padding>cw || h+8*l.padding>ch) continue;
        Mask body(std::size_t(bw)*bh),ink(std::size_t(w)*h);
        for (const auto &p:placed) for (unsigned y=0;y<p.g->height;++y) for (unsigned x=0;x<p.g->width;++x) {
            auto &a=body[std::size_t(p.g->y-top+int(y))*bw+p.x-left+x];
            a=std::max(a,p.g->alpha[std::size_t(y)*p.g->width+x]);
        }
        // Same run-global +.20 shear phase as accepted study. Bicubic sampling
        // changes placement, never the font outline, size or horizontal scale.
        const auto sample=[&](int x,int y){return double(body[std::size_t(y)*bw+std::clamp(x,0,bw-1)]);};
        for (int y=0;y<bh;++y) for (int x=0;x<bw+extra;++x) {
            const double sx=x+.20*(y+.5)-extra;
            if (sx<-.5 || sx>=bw-.5) continue;
            const int ix=int(std::floor(sx)); const double f=sx-ix;
            const double a=sample(ix-1,y),b=sample(ix,y),c=sample(ix+1,y),d=sample(ix+2,y);
            const double value=b+.5*f*(c-a+f*(2*a-5*b+4*c-d+f*(3*(b-c)+d-a)));
            ink[std::size_t(y+16)*w+x+16]=std::uint8_t(std::clamp(std::lround(value),0l,255l));
        }
        const auto rim=dilate(ink,w,h,4),dark=dilate(ink,w,h,5),shade=shadow(rim,w,h);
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
            if(battle_palette) {
                pixel=over(0,{255,255,255},(unsigned(rim[i])*175+127)/255);
                pixel=over(pixel,{81,81,120},ink[i]);
            } else {
            pixel=over(0,{2,6,14},(unsigned(shade[i])*64+127)/255);
            pixel=over(pixel,{33,46,89},(unsigned(dark[i])*64+127)/255);
            pixel=over(pixel,{212,219,242},rim[i]);
            const double t=std::clamp(double(y-16)/std::max(1,bh-1),0.,1.);
            pixel=over(pixel,{int(std::nearbyint(106*(1-t)+48*t)),int(std::nearbyint(119*(1-t)+62*t)),int(std::nearbyint(145*(1-t)+102*t))},ink[i]);
            }
            // Exactly once, after layered alpha composition: straight RGB and
            // native GS alpha0..128. No /128 blend on a 0..255 opacity.
            pixel=(pixel&0xffffffu)|((((pixel>>24)*128+127)/255)<<24);
            canvas.rgba[std::size_t(y+oy)*cw+x+ox]=pixel;
        }
        if(baseline) *baseline=oy+16-top;
        return true;
    }
    return false;
}

// Supplementary battle captions reuse only verified em24 Rodin glyph assets.
// Existing catalogs/profile hashes and all original menu layouts stay valid.
struct BattleCaptions { bool attempted{}, commands_ready{}, names_ready{}; std::array<Label,10> commands; std::array<Label,8> names; } battle;
void prepare_battle_captions() {
    if(battle.attempted || !state.ready) return;
    battle.attempted=true;
    const auto face=std::find_if(state.faces.begin(),state.faces.end(),[](const auto &f){return f.em==24;});
    if(face==state.faces.end())return;
    if(os::env("PS2_AT1_NATIVE_BATTLE_NAMES")=="1") {
        battle.names_ready=true;
        for(unsigned i=0;i<8;++i) if(!at1::battle_names::render(i,[&](char32_t c){return glyph(*face,c);},battle.names[i].prepared)) {
            battle.names_ready=false;break;
        }
    }
    if(battle.names_ready)for(auto &l:battle.names)l.preset=1;
    if(os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS")!="1")return;
    for(unsigned i=0;i<10;++i) {
        Label l;l.text=at1::battle_commands::captions[i];l.preferred=l.minimum=24;
        l.width=256;l.height=40;l.align=1;
        ui::Canvas source;int baseline=-1;
        if(!outline_a(l,state.faces,source,&baseline,true) || baseline<0)return;
        const auto render=[&](std::u32string_view text,ui::Canvas &canvas){
            if(text!=at1::battle_commands::captions[i])return false;
            canvas=std::move(source);return true;
        };
        if(!at1::battle_commands::prepare(i,render,battle.commands[i].prepared,baseline))return;
    }
    for(auto &l:battle.commands)l.preset=1;
    battle.commands_ready=true;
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
            require(at<=bytes.size() && bytes.size()-at>=32 && std::equal(rodin_sha.begin(),rodin_sha.end(),bytes.begin()+at), "caption font identity"); at+=32;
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
                outline_a(l,faces,l.prepared); // overflow is an explicit per-draw original fallback
            }
            labels.push_back(std::move(l));
        }
        require(at == bytes.size(), "trailing native label bytes");
        state.faces = std::move(faces); state.labels = std::move(labels); state.profile = b.profile_sha256; state.ready = true;
        prepare_pc_font();
        stats.loaded = state.labels.size();
        stats.font_glyphs = state.faces.size()*161;
        stats.prepared = std::count_if(state.labels.begin(),state.labels.end(),[](const auto &l){return !l.prepared.rgba.empty();});
        std::fprintf(stderr, "[at1-labels] loaded=%zu; explicit PS2_AT1_NATIVE_LABELS; original fallback retained\n", state.labels.size());
        return true;
    } catch (const std::exception &e) { error = e.what(); return false; }
}
bool state_requires_cold_boot() { return state.ready; }
bool install_font(ui::Raster raster, unsigned source_em) {
    if (state.attempted || caption_font.raster || !raster || source_em < 8 || source_em > 32) return false;
    caption_font = {raster, source_em}; return true;
}
int draw(Cpu &, const Binding &, std::uint32_t) {
    // Historical high-level hooks remain inert, including old generated AOT.
    return 0;
}
static void prepare_catalog(const Binding &b) {
    if (!state.attempted) {
        const auto path = os::env("PS2_AT1_NATIVE_LABELS"); std::string error;
        if (!load_catalog(os::path(path), b, error))
            std::fprintf(stderr, "[at1-labels] %s; original sprites retained\n", error.c_str());
    }
}
static int draw_prepared(Cpu &c, const Binding &b, std::uint32_t seam,
                         const ui::TextureTail &tail, ui::Canvas *prepared = nullptr) {
    if (seam != 0x118b58 && seam != 0x116690) return 0;
    prepare_catalog(b);
    if (!same(b) || !ui::submitter.load() || (state.faces.empty() && !caption_font.raster) || g_watch_on || c.budget < 0) return 0;
    prepare_battle_captions();
    const auto widget = c.r[21].w[0], context = c.r[23].w[0], sp = c.r[29].w[0];
    const bool command=battle_command_source(widget,sp,seam);
    const bool name=battle_name_source(widget,sp,seam);
    const bool supplementary=command || name;
    static const bool menu_titles=os::env("PS2_AT1_NATIVE_MENU_TITLES")=="1";
    if (prepared && !supplementary && !menu_titles) return 0;
    const auto active_table=command ? 0x49de30u : name ? 0x49d970u : table;
    // The original 2224-byte 116588 frame is still alive; kind0 has decoded its
    // current animation/origin/tint. Saved RA belongs to the original list.
    if (c.r[28].d[0] != b.global_pointer || c.r[21].d[0] != widget || c.r[23].d[0] != context || c.r[29].d[0] != sp ||
        (sp & 15) || !span(sp, 2224) || (widget & 3) || !span(widget, 48) ||
        (context & 15) || !span(context, 104) || read<std::int32_t>(context + 100) < 0 ||
        read<std::uint32_t>(context + 48) >= 512 || read<std::uint32_t>(context + 64) > 1 ||
        !packet_pointer(read<std::uint32_t>(context)) || !packet_pointer(read<std::uint32_t>(context + 4)) || read<std::uint32_t>(widget) != active_table ||
        read<std::uint16_t>(widget + 10) != 0 || read<std::uint32_t>(widget + 12) != (seam == 0x116690 ? 1u : 0u) ||
        read<std::uint32_t>(0x56e288) != 0x3f800000 || read<std::uint32_t>(0x56e28c) != 0x3f800000) return 0;
    const auto index = read<std::int16_t>(widget + 8);
    if (index < 0 || index > (command ? 9 : name ? 7 : 19)) return 0;
    const auto sprite = active_table + unsigned(index) * 20;
    const Label *row=nullptr;
    const Source *source=nullptr;
    if(supplementary) {
        if(!resident(b))return 0;
        row=command ? &battle.commands[unsigned(index)] : &battle.names[unsigned(index)];
    } else {
        const auto found=std::find_if(state.labels.begin(),state.labels.end(),[&](const auto &l){return l.sprite==sprite;});
        if(found==state.labels.end())return 0;
        row=&*found;
        const auto original=std::find_if(b.sources.begin(),b.sources.end(),[&](const auto &v){return v.sprite==sprite;});
        if(original==b.sources.end() || !std::equal(original->bytes.begin(),original->bytes.end(),PS2_RAM+sprite) || !resident(b)) {
            ++stats.refused;return 0;
        }
        source=&*original;
    }
    if (prepared && !supplementary && row->layout!=1) return 0; // shared-title owner only
    if (row->layout) {
        // The ONLY widened route: exact shared title, its real list/wrapper/
        // owning parent frame, including the 11e3d4 update wrapper (32 bytes).
        // A copied widget or the same atlas ID cannot opt in.
        if (!b.shared_title_layout || seam!=0x116690 || widget!=0x419760 || read<std::int16_t>(widget+4)!=130 || read<std::int16_t>(widget+6)!=19 ||
            c.r[22].d[0]!=1728*16 || c.r[30].d[0]!=1824*16 || !span(sp,2344) ||
            read<std::uint64_t>(sp+2216)!=0x1163f4 || read<std::uint64_t>(sp+2256)!=0x11907c ||
            read<std::uint64_t>(sp+2272)!=0x11e4e8 || read<std::uint64_t>(sp+2304)!=0x11e430 ||
            read<std::uint64_t>(sp+2336)!=0x2bfb88) return 0;
        const auto owner=read<std::uint64_t>(sp+2224);
        if (owner<0x100064 || owner>kRamSize-200 || !span(unsigned(owner)-100,300) ||
            read<std::uint64_t>(sp+2288)!=owner || read<std::uint64_t>(sp+2320)!=owner ||
            read<std::uint32_t>(unsigned(owner))!=widget ||
            read<std::uint32_t>(unsigned(owner)-100)!=0x418170 || read<std::uint32_t>(unsigned(owner)+100)!=0x426c90 ||
            read<std::uint32_t>(unsigned(owner)+8)!=0 || read<std::uint32_t>(unsigned(owner)+96)!=1 ||
            read<std::uint32_t>(unsigned(owner)+108)!=(20u<<16|209u)) return 0;
    }
    if (c.r[22].d[0] > 65535 || c.r[30].d[0] > 65535) return 0;
    const auto fx = c.r[22].sd[0] + (std::int64_t(read<std::int16_t>(widget + 4)) - (seam == 0x116690 ? (row->layout ? row->width : ps2::load<std::int16_t>(source->bytes.data()+10)) / 2 : 0)) * 16;
    const auto fy = c.r[30].sd[0] + std::int64_t(read<std::int16_t>(widget + 6)) * 16;
    if (fx % 16 || fy % 16 || fx < 1728 * 16 || fy < 1824 * 16 || fx > 3775 * 16 || fy > 3871 * 16) return 0;
    // The native caption geometry is certified only when the existing wide
    // projection left this sprite unchanged. Never silently undo panel_xyz.
    const auto original_width=read<std::int16_t>(sprite+10);
    const auto original_height=read<std::int16_t>(sprite+12);
    const auto packet_x=c.r[22].sd[0]+(std::int64_t(read<std::int16_t>(widget+4))-
        (seam==0x116690 ? original_width/2 : 0))*16;
    const auto packet_y=c.r[30].sd[0]+std::int64_t(read<std::int16_t>(widget+6))*16;
    static const bool geometry_trace=os::env("PS2_AT1_TEXT_GEOMETRY_TRACE")=="1";
    static at1::caption_geometry::Trace trace;
    const auto geometry=[&](at1::caption_geometry::Result result) {
        if(!geometry_trace)return;
        using GeometrySource=at1::caption_geometry::Source;
        const auto source=command?GeometrySource::battle_command:name?GeometrySource::battle_name:GeometrySource::menu;
        trace.write(stderr,{source,result,widget,sprite,index,
            row->preset?int(row->prepared.width):row->width,row->preset?int(row->prepared.height):row->height,
            packet_x,packet_y,packet_x+original_width*16,packet_y+original_height*16,
            std::int64_t(tail.xyz0&0xffff),std::int64_t((tail.xyz0>>16)&0xffff),
            std::int64_t(tail.xyz1&0xffff),std::int64_t((tail.xyz1>>16)&0xffff),fx,fy});
    };
    if(original_width<=0 || original_height<=0 || packet_x<0 || packet_y<0 ||
       (tail.xyz0&0xffff)!=std::uint64_t(packet_x) || ((tail.xyz0>>16)&0xffff)!=std::uint64_t(packet_y) ||
       (tail.xyz1&0xffff)!=std::uint64_t(packet_x+original_width*16) ||
       ((tail.xyz1>>16)&0xffff)!=std::uint64_t(packet_y+original_height*16)) {
        geometry(at1::caption_geometry::Result::packet_mismatch);return 0;
    }
    const auto rgba = read<std::uint32_t>(0xa7a778);
    if ((rgba >> 24) > 128) return 0;
    ui::Canvas canvas; canvas.x = int(fx / 16 - 1728); canvas.y = int(fy / 16 - 1824);
    if (row->preset) {
        if (row->prepared.rgba.empty()) { geometry(at1::caption_geometry::Result::layout_refused); ++stats.layout_refused; return 0; }
        const auto x=canvas.x,y=canvas.y; canvas=row->prepared; canvas.x=x; canvas.y=y;
    } else if (!layout(*row, caption_font.raster, caption_font.em, canvas)) { geometry(at1::caption_geometry::Result::layout_refused); ++stats.layout_refused; return 0; }
    geometry(at1::caption_geometry::Result::prepared);
    for (auto &pixel : canvas.rgba) {
        const auto a = (pixel >> 24) * (rgba >> 24) / 128;
        std::uint32_t tinted = a << 24;
        for (unsigned s = 0; s < 24; s += 8)
            tinted |= std::min(255u, (pixel >> s & 255) * (rgba >> s & 255) / 128) << s;
        pixel = tinted;
    }
    canvas.textured_state = true;
    canvas.texture_tail = tail;
    if (!ui::valid(canvas)) return 0;
    ++stats.matched;
    // Canvas preparation retains no guest pointers. The scratchpad transport
    // owns revision checks and discards pending preparation at yield/reset.
    if (c.r[31].d[0] != seam) return 0;
    if (prepared) { *prepared=std::move(canvas); return 2; }
    const auto submit = ui::submitter.load();
    if (submit && submit(canvas)) { ++stats.submitted; return 2; }
    ++stats.refused; return 0;
}
bool draw_packet(Cpu &c, const Binding &b) {
    if (!scratch_packet_contract_verified || ee::live::has_loaded_libraries()) return false;
    // The explicit authenticated package also owns the PC-page font. Load it
    // before caption opt-in so System does not depend on entering a battle.
    prepare_catalog(b);
    static const bool requested = os::env("PS2_AT1_NATIVE_BATTLE_NAMES")=="1" ||
                                  os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS")=="1" ||
                                  os::env("PS2_AT1_NATIVE_MENU_TITLES")=="1";
    if (!requested) return false;
    // Downstream of the actual 1147e8 resource owners, natural capacity flush
    // and complete 80-byte packet construction. No additional call or yield.
    const auto sp=c.r[29].d[0],context=c.r[16].d[0],sprite=c.r[17].d[0];
    if(g_watch_on || c.budget<0 || sp>kRamSize-2440 || (sp&15) || !span(unsigned(sp),2440) ||
       context!=c.r[23].d[0] || context>kRamSize-104 || (context&15) || !span(unsigned(context),104) ||
       sprite>kRamSize-20 || !span(unsigned(sprite),20) ||
       read<std::uint64_t>(unsigned(sp)+48)!=0x114a70 || read<std::uint64_t>(unsigned(sp)+80)!=0x118b90 ||
       read<std::uint32_t>(unsigned(context)+48)<5 || read<std::uint32_t>(unsigned(context)+48)>512)return false;
    const auto base=read<std::uint32_t>(unsigned(context)+4),end=read<std::uint32_t>(unsigned(context));
    // Only original scratchpad banks have complete write-generation tracking.
    // Keep RAM, aliases and other packet owners on compatibility. The selected
    // packet is the final producer output within the current accumulated bank.
    const auto used=read<std::uint32_t>(unsigned(context)+48);
    if((base!=kScratchpadBase && base!=kScratchpadBase+8192) || end!=base+used*16 ||
       c.r[13].d[0]!=end-80)return false;
    const auto packet_offset=end-80-kScratchpadBase;
    const auto *packet=PS2_SPR+packet_offset;
    const auto word=[&](unsigned offset){return ps2::load<std::uint64_t>(packet+offset);};
    if(word(0)!=0x8400000000008001ull || word(8)!=0xf5353160ull || word(16)!=0x156)return false;
    const auto widget=read<std::uint64_t>(unsigned(sp)+40);
    if(widget>kRamSize-48 || !span(unsigned(widget),48) ||
       read<std::uint16_t>(unsigned(widget)+10) || read<std::uint32_t>(unsigned(widget)+12)>1 ||
       read<std::int16_t>(unsigned(sprite)+16) || read<std::int16_t>(unsigned(sprite)+18))return false;
    const int index=read<std::int16_t>(unsigned(widget)+8);
    if(index<0 || std::uint64_t(read<std::uint32_t>(unsigned(widget)))+unsigned(index)*20!=sprite)return false;
    ui::TextureTail tail{word(24),word(32),word(40),word(56),word(48),word(64)};
    if((tail.tex0>>61) || tail.rgbaq!=read<std::uint64_t>(0xa7a778))return false;
    Cpu source=c;source.r[29].d[0]=sp+96;source.r[21].d[0]=widget;
    const unsigned seam=read<std::uint32_t>(unsigned(widget)+12) ? 0x116690 : 0x118b58;
    source.r[31].d[0]=seam;
    ui::Canvas prepared;
    if(draw_prepared(source,b,seam,tail,&prepared)!=2)return false;
    at1::native_packets::stage(packet_offset,std::span<const std::uint8_t,80>(packet,80),std::move(prepared));
    // Preparation is NOT a draw. Original count/pointer/bank/DMA always run;
    // only the actual immutable DMA message may later own these pixels.
    return false;
}
Counters counters() { return stats; }
}


