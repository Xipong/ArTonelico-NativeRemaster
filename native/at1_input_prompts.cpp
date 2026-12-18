#include "at1_input_prompts.hpp"
#include "at1_screen_source.hpp"
#include "ps2/memory.hpp"
#include "../upstream/runtime/host/desktop_pointer.hpp"
#include <algorithm>
#include <mutex>
#include <span>
#include <string_view>
#include <stdexcept>
#include <vector>

namespace ps2::at1_input_prompts {
namespace {
std::mutex lock;
Snapshot published;
Counters stats;
bool span(std::uint32_t p, std::size_t n) { return p >= 0x100000 && n <= kRamSize && p <= kRamSize-n; }
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
constexpr std::uint32_t source = 0xa368e0;
// NUL-inclusive retail string. Identity is pointer + exact bytes, never text search.
constexpr unsigned char original[] = {
0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x91,0x49,0x91,0xf0,0x49,0x4d,0x30,0x34,0x81,0x40,0x8c,0x88,0x92,0xe8,0x49,0x4d,0x30,0x30,0x81,0x40,0x96,0xdf,0x82,0xe9,0x49,0x4d,0x30,0x31,0x00};
// Exact NUL-inclusive retail witnesses; see the PT_LOAD/source/consumer receipt.
// Only these identities have certified confirm/back semantics. Other IMxx tokens
// remain native, even inside these layouts; no content-only source classification.
constexpr unsigned char help_pages[] = {
0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x91,0x49,0x91,0xf0,0x49,0x4d,0x30,0x34,0x81,0x40,0x83,0x79,0x81,0x5b,0x83,0x57,0x90,0xd8,0x91,0xd6,0x49,0x4d,0x30,0x35,0x81,0x40,0x96,0xdf,0x82,0xe9,0x49,0x4d,0x30,0x31,0x00};
constexpr unsigned char settings_exit[] = {
0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x91,0x49,0x91,0xf0,0x49,0x4d,0x30,0x34,0x81,0x40,0x95,0xcf,0x8d,0x58,0x49,0x4d,0x30,0x35,0x81,0x40,0x90,0xdd,0x92,0xe8,0x8f,0x49,0x97,0xb9,0x49,0x4d,0x30,0x31,0x00};
constexpr unsigned char shop_buy[] = {
0x8d,0x77,0x93,0xfc,0x82,0xb7,0x82,0xe9,0x83,0x41,0x83,0x43,0x83,0x65,0x83,0x80,0x82,0xf0,0x91,0x49,0x91,0xf0,0x82,0xb5,0x82,0xc4,0x82,0xad,0x82,0xbe,0x82,0xb3,0x82,0xa2,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x8c,0x88,0x92,0xe8,0x49,0x4d,0x30,0x30,0x81,0x40,0x96,0xdf,0x82,0xe9,0x49,0x4d,0x30,0x31,0x00};
constexpr unsigned char shop_sell[] = {
0x94,0x84,0x8b,0x70,0x82,0xb7,0x82,0xe9,0x83,0x41,0x83,0x43,0x83,0x65,0x83,0x80,0x82,0xf0,0x91,0x49,0x91,0xf0,0x82,0xb5,0x82,0xc4,0x82,0xad,0x82,0xbe,0x82,0xb3,0x82,0xa2,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x81,0x40,0x8c,0x88,0x92,0xe8,0x49,0x4d,0x30,0x30,0x81,0x40,0x96,0xdf,0x82,0xe9,0x49,0x4d,0x30,0x31,0x00};
constexpr unsigned char equipment_select[] = {
0x91,0x49,0x91,0xf0,0x49,0x4d,0x30,0x34,0x81,0x40,0x8c,0x88,0x92,0xe8,0x49,0x4d,0x30,0x30,0x81,0x40,0x96,0xdf,0x82,0xe9,0x49,0x4d,0x30,0x31,0x00};
constexpr unsigned char character_select[] =
    "\x83\x4c\x83\x83\x83\x89\x83\x4e\x83\x5e\x81\x5b\x91\x49\x91\xf0"
    "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char equipment_slot[] =
    "\x91\x95\x94\xf5\x95\x69\x91\x49\x91\xf0" "IM04\x81\x40\x83\x4c\x83\x83\x83\x89\x90\xd8\x91\xd6"
    "IM05\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char equipment_item[] =
    "\x91\x95\x94\xf5\x91\x49\x91\xf0" "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char formation_character[] =
    "\x83\x4c\x83\x83\x83\x89\x82\xf0\x91\x49\x91\xf0\x82\xb5\x82\xc4\x82\xad\x82\xbe\x82\xb3\x82\xa2"
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x91\x49\x91\xf0"
    "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char formation_reyvateil[] =
    "\x83\x8c\x81\x5b\x83\x94\x83\x40\x83\x65\x83\x43\x83\x8b\x82\xf0\x91\x49\x91\xf0\x82\xb5\x82\xc4\x82\xad\x82\xbe\x82\xb3\x82\xa2"
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x91\x49\x91\xf0"
    "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char formation_swap[] =
    "\x93\xfc\x82\xea\x91\xd6\x82\xa6\x82\xe9\x83\x4c\x83\x83\x83\x89\x82\xf0\x91\x49\x91\xf0\x82\xb5\x82\xc4\x82\xad\x82\xbe\x82\xb3\x82\xa2"
    "\x81\x40\x81\x40\x81\x40\x81\x40\x91\x49\x91\xf0" "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char album_music[] =
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40"
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40"
    "\x91\x49\x91\xf0" "IM04\x81\x40\x8b\xc8\x8d\xc4\x90\xb6" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char album_movie[] =
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40"
    "\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40\x81\x40"
    "\x91\x49\x91\xf0" "IM04\x81\x40\x83\x80\x81\x5b\x83\x72\x81\x5b\x8d\xc4\x90\xb6" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char craft_recipe[] =
    "\x83\x41\x83\x43\x83\x65\x83\x80\x91\x49\x91\xf0" "IM06\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
constexpr unsigned char craft_quantity[] =
    "\x90\x94\x97\xca\x91\x49\x91\xf0" "IM05\x81\x40\x8c\x88\x92\xe8" "IM00\x81\x40\x96\xdf\x82\xe9" "IM01";
struct Source {
    std::uint32_t pointer;
    std::span<const unsigned char> original;
    std::string_view controls;
    std::uint32_t producer, high, low; // original LUI / JAL 2c5554 / ADDIU
};
constexpr Source sources[] = {
    {source,original,"IM04IM00IM01",0x2cceb0,0x3c0500a3,0x24a568e0},
    {0xa36928,help_pages,"IM04IM05IM01",0x2cd138,0x3c0500a3,0x24a56928},
    {0xa36970,settings_exit,"IM04IM05IM01",0x2cd3f0,0x3c0500a3,0x24a56970},
    {0xa3c810,shop_buy,"IM00IM01",0x2dc15c,0x3c0500a4,0x24a5c810},
    {0xa3c868,shop_sell,"IM00IM01",0x2dcb0c,0x3c0500a4,0x24a5c868},
    {0xa41608,equipment_select,"IM04IM00IM01",0x30ead4,0x3c0500a4,0x24a51608},
    {0xa2d550,formation_swap,"IM06IM00IM01",0x2c8680,0x3c0500a3,0x24a5d550},
    {0xa3b620,album_music,"IM04IM00IM01",0x2d6b38,0x3c0500a4,0x24a5b620},
    {0xa3b8d0,album_movie,"IM04IM00IM01",0x2d6ef4,0x3c0500a4,0x24a5b8d0},
    {0xa5f980,craft_recipe,"IM06IM00IM01",0x312ef0,0x3c0500a6,0x24a5f980},
    {0xa5fa18,craft_quantity,"IM05IM00IM01",0x31438c,0x3c0500a6,0x24a5fa18},
    // JP needs these identities even when no translation package is loaded.
    {0xa41580,character_select,"IM06IM00IM01",0x30deb0,0x3c0500a4,0x24a51580},
    {0xa415b0,equipment_slot,"IM04IM05IM00IM01",0x30e644,0x3c0500a4,0x24a515b0},
    {0xa416d0,equipment_item,"IM06IM00IM01",0x30f2c0,0x3c0500a4,0x24a516d0},
    {0xa2d508,formation_character,"IM06IM00IM01",0x2c8440,0x3c0500a3,0x24a5d508},
    {0xa2d598,formation_reyvateil,"IM06IM00IM01",0x2c880c,0x3c0500a3,0x24a5d598},
    {0xa606b8,character_select,"IM06IM00IM01",0x328000,0x3c0500a6,0x24a506b8},
};
struct Scope {
    const Source *source;
    std::uint32_t sp, object, pointer, frame;
    Snapshot mode;
    std::vector<unsigned char> bytes;
    // Package-certified sources are independent of the older pinned producers.
    // Own the witness for the frame; never retain a package vector reference.
    std::uint32_t certified_pointer{};
    std::vector<unsigned char> certified_original;
    unsigned certified_actions{};
};
std::vector<Scope> scopes;
// 3x5 bitmap alphabet; exact labels only, no missing-glyph substitution.
std::uint16_t glyph(char c) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+./ *";
    constexpr std::uint16_t bits[] = {
      0x2bed,0x6bae,0x3923,0x6b6e,0x79a7,0x79a4,0x396b,0x5bed,0x7497,
      0x126a,0x5bad,0x4927,0x5fed,0x5ffd,0x2b6a,0x6ba4,0x2b7b,0x6bad,
      0x388e,0x7492,0x5b6f,0x5b6a,0x5bfd,0x5aad,0x5a92,0x72a7,0x7b6f,
      0x2c97,0x62a7,0x628e,0x5bc9,0x798e,0x39aa,0x7292,0x2aaa,0x2ace,
      0x1c0,0x5d0,0x2,0x12a4,0x0,0xaa8};
    static_assert(std::size(bits)==std::size(alphabet)-1);
    auto it=std::find(std::begin(alphabet),std::end(alphabet)-1,c);
    return it==std::end(alphabet)-1 ? 0xffff : bits[it-alphabet];
}
bool drawable(const Label &l) {
    if (l.mark==Mark::cross || l.mark==Mark::circle ||
        (l.mark>=Mark::enter && l.mark<=Mark::wheel_down)) return true;
    if (l.mark!=Mark::keycap && l.mark!=Mark::letter) return false;
    return !l.text.empty() && l.text.size()<=7 && std::all_of(l.text.begin(),l.text.end(),[](char c){return glyph(c)!=0xffff;});
}
// Resolve design strokes into the ORIGINAL 20x22 icon grid before emitting
// spans. Scaling 1px strokes directly from 32 to 20 dropped entire mouse edges
// and keycap strokes in the GS ceil(start)..ceil(end) rasterization rule.
constexpr int raster_width=20;
using Bitmap=std::array<std::array<bool,raster_width>,22>;
Bitmap raster(const Label &l) {
    Bitmap b{};
    auto dot=[&](int x,int y){if(x>=0&&x<32&&y>=0&&y<22)b[y][x*raster_width/32]=true;};
    const auto line=[&](int x0,int y0,int x1,int y1) {
        int dx=std::abs(x1-x0),sx=x0<x1?1:-1,dy=-std::abs(y1-y0),sy=y0<y1?1:-1,err=dx+dy;
        for(;;){dot(x0,y0);if(x0==x1&&y0==y1)break;int e=2*err;if(e>=dy){err+=dy;x0+=sx;}if(e<=dx){err+=dx;y0+=sy;}}
    };
    const auto box=[&](int x0,int y0,int x1,int y1) {
        line(x0,y0,x1,y0);line(x0,y1,x1,y1);line(x0,y0,x0,y1);line(x1,y0,x1,y1);
    };
    // Letters already occupy a very small grid. Projecting 32 design
    // columns onto 20 after layout erased their holes and separators.
    // Quantize each glyph in the final cells, not the whole inscription.
    const auto text=[&](std::string_view word,int left,int top,int width,int scale_y,int gap) {
        for(char ch:word) {
            const auto bits=glyph(ch);
            for(int y=0;y<5*scale_y;++y)for(int x=0;x<width;++x) {
                const int column=(x*3+1)/width;
                if(bits&(1u<<(14-y/scale_y*3-column)))b[top+y][left+x]=true;
            }
            left+=width+gap;
        }
    };
    const auto centered=[&](std::string_view word,int top,int scale_y) {
        const int n=int(word.size()), width=n==1?8:n==2?6:n==3?4:3;
        const int gap=n==4?1:2;
        text(word,(raster_width-n*width-(n-1)*gap)/2,top,width,scale_y,gap);
    };
    if(l.mark==Mark::cross) {
        for(int i=0;i<13;++i)for(int t=0;t<2;++t){dot(9+i,4+i+t);dot(21-i,4+i+t);}
    } else if(l.mark==Mark::circle) {
        for(int y=2;y<20;++y)for(int x=6;x<26;++x){int dx=2*x-31,dy=2*y-21;int d=dx*dx+dy*dy;if(d>=220&&d<=330)dot(x,y);}
    } else if(l.mark>=Mark::mouse_left && l.mark<=Mark::wheel_down) {
        // Original, hand-drawn mouse silhouette. Filled button/scroll arrow is
        // the configured control, never an invented generic click-to-confirm.
        line(11,1,20,1);line(8,4,11,1);line(20,1,23,4);
        line(8,4,8,17);line(23,4,23,17);line(8,17,11,20);line(23,17,20,20);line(11,20,20,20);
        line(8,9,23,9);line(15,2,15,8);line(16,2,16,8);
        if(l.mark==Mark::mouse_left||l.mark==Mark::mouse_right) {
            const int start=l.mark==Mark::mouse_left?10:18;
            for(int y=4;y<=7;++y)for(int x=start;x<start+4;++x)dot(x,y);
        } else if(l.mark==Mark::mouse_middle) box(14,3,17,7);
        else if(l.mark==Mark::mouse_x1||l.mark==Mark::mouse_x2) {
            box(5,11,8,15);text(l.mark==Mark::mouse_x1?"1":"2",9,12,3,1,0);
        } else {
            const bool up=l.mark==Mark::wheel_up;
            line(15,12,15,17);line(16,12,16,17);
            const int tip=up?11:18,base=up?14:15;
            line(12,base,15,tip);line(19,base,16,tip);
        }
    } else if(l.mark>=Mark::enter && l.mark<=Mark::shift) {
        box(1,3,31,18);
        switch(l.mark) {
        case Mark::enter:
            for(int t=0;t<2;++t){line(24+t,6,24+t,11);line(9,11+t,24,11+t);line(9,11+t,13,7+t);line(9,11+t,13,15+t);} break;
        case Mark::space:
            for(int t=0;t<2;++t){line(7,9,7,14);line(24,9,24,14);line(7,14+t,24,14+t);} break;
        case Mark::backspace:
            line(7,11,12,6);line(7,11,12,16);line(12,6,25,6);line(12,16,25,16);line(25,6,25,16);
            line(16,8,21,13);line(21,8,16,13);break;
        case Mark::tab:
            for(int t=0;t<2;++t){line(7,11+t,23,11+t);line(19,7+t,23,11+t);line(19,15+t,23,11+t);}line(25,6,25,16);break;
        case Mark::shift:
            line(15,6,9,11);line(15,6,21,11);line(9,11,12,11);line(21,11,18,11);box(12,11,18,16);
            text(l.text=="RSHIFT"?"R":"L",15,7,3,1,0);break;
        default:break;
        }
    } else {
        if(l.mark==Mark::keycap) box(1,3,31,18);
        if(l.mark==Mark::letter) {
            // Face-button outline distinguishes a controller A/B from PC keys.
            // Ellipse in 32x22 design space becomes a circle in the game's
            // original 20x22 footprint. No brand color overrides native tint.
            for(int y=1;y<21;++y)for(int x=2;x<30;++x){
                const int dx=2*x-31,dy=2*y-21,d=dx*dx*100+dy*dy*196;
                if(d>=62000&&d<=78400)dot(x,y);
            }
        }
        const std::string_view name=l.text;
        if(name.size()<=4)centered(name,6,2);
        else {
            // Keep the modifier side and keypad prefix meaningful. A cap
            // has room for two intact lines of four miniature letters.
            const auto split=name.size()==5 && name.ends_with("CTRL") ? 1u :
                             name.size()<=6 && name.starts_with("KP") ? 2u : 3u;
            centered(name.substr(0,split),5,1);
            centered(name.substr(split),12,1);
        }
    }
    return b;
}
bool common_binding() {
    return ld32(0x132af0)==0x27bdf780 && ld32(0x13233c)==0x27bdf790 &&
        ld32(0x133400)==0x3c0f0080 && ld32(0x58dfc8)==0x413430 && ld32(0x58dfcc)==0x413458 &&
        ld16(0x413430+10)==20 && ld16(0x413430+12)==22 && ld16(0x413458+10)==20 && ld16(0x413458+12)==22;
}
bool binding(const Source &s) {
    return span(s.pointer,s.original.size()) && std::equal(s.original.begin(),s.original.end(),ram_access_range(s.pointer,s.original.size())) &&
        ld32(s.producer)==s.high && ld32(s.producer+4)==0x0c0b1555 && ld32(s.producer+8)==s.low && common_binding();
}
bool certified_binding(std::uint32_t pointer,std::span<const unsigned char> original) {
    return !original.empty() && span(pointer,original.size()) &&
        std::equal(original.begin(),original.end(),ram_access_range(pointer,original.size())) && common_binding();
}
std::vector<unsigned char> read_string(std::uint32_t p) {
    std::vector<unsigned char> b;
    for(unsigned i=0;i<4096 && span(p+i,1);++i){auto v=ld8(p+i);b.push_back(v);if(!v)return b;}
    return {};
}
bool legal_layout(const std::vector<unsigned char> &b, std::string_view controls) {
    std::size_t control=0;
    for(std::size_t i=0;i+1<b.size();) {
        if(b[i]>=0x80){if(i+2>=b.size())return false;i+=2;continue;}
        if(i+4>=b.size() || control+4>controls.size() ||
            std::string_view(reinterpret_cast<const char*>(b.data()+i),4)!=controls.substr(control,4))return false;
        control+=4;i+=4;
    }
    return !b.empty() && control==controls.size();
}
// The same stock text/IM interpreter is shared by menus across the game.
// Certify only complete original UI C-strings with explicit Japanese action
// labels immediately before their face-button token. This is not a global
// icon-ID substitution; script tutorial glyphs and ambiguous labels stay native.
struct CertifiedActions { unsigned mask{};std::string controls; };
CertifiedActions certify_actions(std::span<const unsigned char> source) {
    CertifiedActions result;
    if(source.empty() || source.size()>4096 || source.back()!=0)return {};
    constexpr unsigned char confirm[]={0x8c,0x88,0x92,0xe8}; // 決定
    constexpr unsigned char back[]={0x96,0xdf,0x82,0xe9}; // 戻る
    constexpr unsigned char page[]={0x83,0x79,0x81,0x5b,0x83,0x57,0x90,0xd8,0x91,0xd6}; // ページ切替
    constexpr unsigned char hide[]={0x83,0x45,0x83,0x43,0x83,0x93,0x83,0x68,0x83,0x45,0x94,0xf1,0x95,0x5c,0x8e,0xa6}; // ウインドウ非表示
    constexpr unsigned char dismiss[]={0x91,0x8b,0x8f,0xc1,0x8b,0x8e}; // 窓消去
    unsigned refused=0;
    std::size_t start=0;
    for(std::size_t i=0;i+1<source.size();) {
        if(source[i]>=0x80) {
            if(i+2>=source.size())return {};
            i+=2;continue;
        }
        if(i+4>=source.size() || source[i]!='I' || source[i+1]!='M' ||
           source[i+2]!='0' || source[i+3]<'0' || source[i+3]>'9')return {};
        const unsigned id=source[i+3]-'0';
        const auto ends=[&](std::span<const unsigned char> suffix) {
            return i-start>=suffix.size() && std::equal(suffix.begin(),suffix.end(),source.begin()+i-suffix.size());
        };
        if((id==0 && ends(confirm)) || (id==1 && ends(back)) ||
           (id==2 && (ends(hide) || ends(dismiss))) || (id==3 && ends(page)))
            result.mask|=1u<<id;
        else refused|=1u<<id;
        result.controls.append(reinterpret_cast<const char *>(source.data()+i),4);
        i+=4;start=i;
    }
    result.mask&=~refused; // an ambiguous repeated action never gets replaced
    if(!(result.mask&2u))result.mask&=3u; // page/hide only on footers with a proven Back action
    return result;
}
void begin(Cpu &c,std::uint32_t pc,SourceIdentity identity) {
    const auto s=std::find_if(std::begin(sources),std::end(sources),[&](auto &s){return s.pointer==identity.pointer;});
    const bool pinned=s!=std::end(sources);
    if(!pinned && identity.original.empty())return;
    const auto object=c.r[pc==0x132af0?4:5].w[0];
    if(!span(object,180)||c.r[28].w[0]!=0xa7ea70||scopes.size()>=32 ||
       !(pinned?binding(*s):certified_binding(identity.pointer,identity.original))){++stats.refused;return;}
    const auto pointer=ld32(object);auto bytes=read_string(pointer);
    const auto certified=pinned?CertifiedActions{}:certify_actions(identity.original);
    if((!pinned&&!certified.mask) || !legal_layout(bytes,pinned?s->controls:std::string_view(certified.controls))){++stats.refused;return;}
    auto mode=snapshot();
    const auto source=::at1::hud_source::source_frame(); // one-based render source ID
    if(mode.device==Device::keyboard_mouse && source && desktop_input::keyboard_navigation().fresh(source-1))
        mode.keyboard[1]={Mark::keycap,"ESC"};
    Scope scope{pinned?s:nullptr,c.r[29].w[0],object,pointer,pc==0x132af0?2176u:2160u,std::move(mode),std::move(bytes),0,{},0};
    if(!pinned){scope.certified_pointer=identity.pointer;scope.certified_original.assign(identity.original.begin(),identity.original.end());scope.certified_actions=certified.mask;}
    scopes.push_back(std::move(scope));++stats.layouts;
}
void end(Cpu &c,std::uint32_t pc) {
    const auto frame=pc==0x132e34?2176u:2160u;
    for(std::size_t i=scopes.size();i-->0;)if(scopes[i].frame==frame && scopes[i].sp==c.r[29].w[0]+frame){
        require(scopes[i].object==c.r[16].w[0],"native prompt scope object drift");scopes.erase(scopes.begin()+i);return;
    }
}
}
void publish_bindings(const Bindings &keys) {
    std::lock_guard guard(lock);
    if(published.keyboard==keys)return;
    if(published.keyboard[3]!=keys[3]) {
        using Raster=::at1::native_ui::CaptionRaster;
        std::shared_ptr<const Raster> icon;
        if(drawable(keys[3])) {
            const auto ink=raster(keys[3]);
            // Page counters sit on light parchment, unlike the dark footer.
            // Keep the same strokes, with a dark key face for contrast.
            std::vector<std::uint32_t> pixels(raster_width*ink.size());
            for(unsigned y=0;y<ink.size();++y)for(int x=0;x<raster_width;++x)
                if(ink[y][x])pixels[y*raster_width+x]=0x80ffffffu;
                else if(y>=3 && y<=18)pixels[y*raster_width+x]=0x80463228u;
            icon=std::make_shared<const Raster>(std::move(pixels),raster_width,unsigned(ink.size()),
                                                 ::at1::image::ArtProfile::original_filter);
        }
        publish_keyboard_page_icon(std::move(icon));
    }
    published.keyboard=keys;
    ++published.revision;
}
void accepted_input(Device d) {
    std::lock_guard guard(lock);
    if(published.device!=d) {
        published.device=d;
        title_device.store(d,std::memory_order_relaxed);
        ++published.revision;
    }
}
Snapshot snapshot(){std::lock_guard guard(lock);return published;}
Label label(const Snapshot &s,unsigned id) {
    if(id>=s.keyboard.size() || (id>=2 && s.device!=Device::keyboard_mouse))return {};
    switch(s.device){
    case Device::keyboard_mouse:return s.keyboard[id];
    case Device::xbox:case Device::nintendo_labels:return {Mark::letter,id?"B":"A"};
    case Device::nintendo_position:return {Mark::letter,id?"A":"B"};
    case Device::playstation:return {id?Mark::circle:Mark::cross,{}};
    default:return {}; // unknown family is not a guessed Xbox/PS legend
    }
}
Counters counters(){return stats;}
bool observe(Cpu &c,std::uint32_t pc,SourceIdentity identity) {
    if(pc==0x132af0||pc==0x13233c){begin(c,pc,identity);return false;}
    if(pc==0x132e34||pc==0x1324fc){end(c,pc);return false;}
    if(pc!=0x133400)return false;
    auto it=std::find_if(scopes.rbegin(),scopes.rend(),[&](auto &s){return s.frame==2160 && s.object==c.r[20].w[0] && s.sp==c.r[29].w[0]+2160+336;});
    if(it==scopes.rend())return false;
    const auto context=c.r[17].w[0],object=c.r[20].w[0];
    if(!span(context,64)||!span(object,180))return false;
    auto token=ld32(context+36);
    require(ld32(object)==it->pointer && std::equal(it->bytes.begin(),it->bytes.end(),ram_access_range(it->pointer,it->bytes.size())),"native prompt immutable layout drift");
    if(token<it->pointer || token+4>it->pointer+it->bytes.size() || ld8(token)!='I'||ld8(token+1)!='M'||ld8(token+2)!='0')return false;
    const unsigned id=ld8(token+3)-'0';
    if(id>=it->mode.keyboard.size() || (it->source && id>=2))return false;
    const unsigned sprite=0x413430+40*id;
    if(c.r[23].w[0]!=sprite || ld32(0x58dfc8+4*id)!=sprite ||
       ld16(sprite+10)!=20 || ld16(sprite+12)!=22)return false;
    if(it->source ? !binding(*it->source) :
        (!(it->certified_actions&(1u<<id)) || !certified_binding(it->certified_pointer,it->certified_original)))return false;
    auto legend=label(it->mode,id);if(!drawable(legend)){++stats.refused;return false;}
    auto ink=raster(legend);
    const int x=ld32(context+16),y=c.r[19].w[0],w=c.r[21].w[0],h=c.r[18].w[0];
    require(w>0 && h>0 && w<=4096 && h<=4096,"Native prompt source dimensions changed");
    const auto depth=ld32(0xa7a798);
    const auto color=(c.r[2].w[0]&0xff000000u)|0xffffffu;
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    require(consume,"Native prompt consumer is not installed");
    screen_source::Draw draw;
    draw.count=2;draw.blend=true;draw.frame=::at1::hud_source::source_frame();
    draw.material.second_context=draw.context!=0;
    for(int row=0;row<22;++row)for(int column=0;column<raster_width;) {
        if(!ink[row][column]){++column;continue;}
        const auto first=column;
        while(column<raster_width && ink[row][column])++column;
        // Merge vertically covered spans while the entire interval is ink.
        // Consume those cells exactly once: alpha must not double at joins.
        int bottom=row+1;
        while(bottom<int(ink.size())) {
            auto &line=ink[bottom];
            if(std::find(line.begin()+first,line.begin()+column,false)!=line.begin()+column)break;
            std::fill(line.begin()+first,line.begin()+column,false);
            ++bottom;
        }
        draw.vertices[0]={std::uint16_t(x+first*w/raster_width),std::uint16_t(y+row*h/22),depth,color};
        draw.vertices[1]={std::uint16_t(x+column*w/raster_width),std::uint16_t(y+bottom*h/22),depth,color};
        require(consume(c,draw),"Native prompt draw publication failed");++stats.draws;
    }
    ++stats.replacements;
    // Continue ORIGINAL gap, count52, consumed-length, color restore and state
    // restoration. Width/height and count48 are never replaced with text metrics.
    c.pc=0x13342c;return true;
}
}

