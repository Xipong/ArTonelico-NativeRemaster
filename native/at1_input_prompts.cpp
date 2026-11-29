#include "at1_input_prompts.hpp"
#include "at1_native_packets.hpp"
#include "at1_deferred_enter.hpp"
#include "ps2/memory.hpp"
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
struct Pending { Cpu cpu{}; std::uint32_t context{}; };
std::vector<Pending> pending;
// 3x5 bitmap alphabet; exact labels only, no missing-glyph substitution.
std::uint16_t glyph(char c) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+./ ";
    constexpr std::uint16_t bits[] = {
      0x2bed,0x6bae,0x3923,0x6b6e,0x79a7,0x79a4,0x396b,0x5bed,0x7497,
      0x126a,0x5bad,0x4927,0x5fed,0x5ffd,0x2b6a,0x6ba4,0x2b7b,0x6bad,
      0x388e,0x7492,0x5b6f,0x5b6a,0x5bfd,0x5aad,0x5a92,0x72a7,0x7b6f,
      0x2c97,0x62a7,0x628e,0x5bc9,0x798e,0x39aa,0x7292,0x2aaa,0x2ace,
      0x1c0,0x5d0,0x2,0x12a4,0x0};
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
    const auto text=[&](std::string_view value,int x0,int y0,int scale) {
        for(unsigned i=0;i<value.size();++i){auto bits=glyph(value[i]);for(int y=0;y<5;++y)for(int x=0;x<3;++x)
            if(bits&(1u<<(14-y*3-x)))for(int yy=0;yy<scale;++yy)for(int xx=0;xx<scale;++xx)dot(x0+(4*int(i)+x)*scale+xx,y0+y*scale+yy);}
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
            box(5,11,8,15);text(l.mark==Mark::mouse_x1?"1":"2",14,12,1);
        } else {
            const bool up=l.mark==Mark::wheel_up;
            line(15,12,15,17);line(16,12,16,17);
            const int tip=up?11:18,base=up?14:15;
            line(12,base,15,tip);line(19,base,16,tip);
        }
    } else if(l.mark>=Mark::enter && l.mark<=Mark::shift) {
        box(1,3,30,18);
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
            text(l.text=="RSHIFT"?"R":"L",24,7,1);break;
        default:break;
        }
    } else {
        if(l.mark==Mark::keycap) box(1,3,30,18);
        if(l.mark==Mark::letter) {
            // Face-button outline distinguishes a controller A/B from PC keys.
            // Ellipse in 32x22 design space becomes a circle in the game's
            // original 20x22 footprint. No brand color overrides native tint.
            for(int y=1;y<21;++y)for(int x=2;x<30;++x){
                const int dx=2*x-31,dy=2*y-21,d=dx*dx*100+dy*dy*196;
                if(d>=62000&&d<=78400)dot(x,y);
            }
        }
        const int n=int(l.text.size()),scale=n<=3?2:1,width=(4*n-1)*scale;
        text(l.text,(32-width)/2,(22-5*scale)/2,scale);
    }
    return b;
}
using Rect=::at1::deferred_enter::Rect;
std::vector<Rect> rectangles(const Label &l) {
    auto b=raster(l);std::vector<Rect> result;
    for(int y=0;y<22;++y)for(int x=0;x<raster_width;){if(!b[y][x]){++x;continue;}int start=x;while(x<raster_width&&b[y][x])++x;result.push_back({start,y,x,y+1});}
    return result;
}
// The current untextured GS sprite path covers ceil(start)..ceil(end)-1
// logical pixels at every upscale. Build those same disjoint white runs, not
// a resampled 32x22 icon or a guessed host-screen overlay.
bool native_canvas(std::span<const Rect> rects, int x, int y, int w, int h,
                   unsigned alpha, unsigned depth, at1::native_ui::Canvas &out) {
    constexpr int ox=1728*16, oy=1824*16;
    // Zero-alpha original sprites still write CT32 alpha; the generic canvas
    // treats them as no-ops. Keep the packet path for that case explicitly.
    if (rects.empty() || rects.size()>352 || !alpha || alpha>128 || w<=0 || h<=0 || w>4096 || h>4096 || x<ox || y<oy) return false;
    const auto ceil16=[](std::int64_t n){return (n+15)/16;};
    const auto left=ceil16(std::int64_t(x)-ox),top=ceil16(std::int64_t(y)-oy);
    const auto right=ceil16(std::int64_t(x)-ox+w),bottom=ceil16(std::int64_t(y)-oy+h);
    if (right>2048 || bottom>2048 || right<=left || bottom<=top) return false;
    at1::native_ui::Canvas canvas{int(left),int(top),unsigned(right-left),unsigned(bottom-top),
        std::vector<std::uint32_t>((right-left)*(bottom-top))};
    canvas.sprite_state=true;
    const auto &last=rects.back();
    canvas.sprite_tail={unsigned(x-ox+last.x0*w/raster_width),unsigned(y-oy+last.y0*h/22),
        unsigned(x-ox+last.x1*w/raster_width),unsigned(y-oy+last.y1*h/22),depth,unsigned(rects.size()),alpha};
    if (!at1::native_ui::valid(canvas)) return false;
    for (const auto &q:rects) {
        const auto x0=ceil16(std::int64_t(x)-ox+q.x0*w/raster_width)-left;
        const auto x1=ceil16(std::int64_t(x)-ox+q.x1*w/raster_width)-left;
        const auto y0=ceil16(std::int64_t(y)-oy+q.y0*h/22)-top;
        const auto y1=ceil16(std::int64_t(y)-oy+q.y1*h/22)-top;
        for(auto yy=y0;yy<y1;++yy) for(auto xx=x0;xx<x1;++xx)
            canvas.rgba[std::size_t(yy)*canvas.width+xx]=0xffffffu|(alpha<<24);
    }
    out=std::move(canvas); return true;
}
bool common_binding() {
    return ld32(0x132af0)==0x27bdf780 && ld32(0x13233c)==0x27bdf790 &&
        ld32(0x133400)==0x3c0f0080 && ld32(0x58dfc8)==0x413430 && ld32(0x58dfcc)==0x413458 &&
        ld16(0x413430+10)==20 && ld16(0x413430+12)==22 && ld16(0x413458+10)==20 && ld16(0x413458+12)==22;
}
bool binding(const Source &s) {
    return span(s.pointer,s.original.size()) && std::equal(s.original.begin(),s.original.end(),g_ram+s.pointer) &&
        ld32(s.producer)==s.high && ld32(s.producer+4)==0x0c0b1555 && ld32(s.producer+8)==s.low && common_binding();
}
bool certified_binding(std::uint32_t pointer,std::span<const unsigned char> original) {
    return !original.empty() && span(pointer,original.size()) &&
        std::equal(original.begin(),original.end(),g_ram+pointer) && common_binding();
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
// labels immediately before their native IM00/IM01. This is not a global
// icon-ID substitution; script tutorial glyphs and ambiguous labels stay native.
struct CertifiedActions { unsigned mask{};std::string controls; };
CertifiedActions certify_actions(std::span<const unsigned char> source) {
    CertifiedActions result;
    if(source.empty() || source.size()>4096 || source.back()!=0)return {};
    constexpr unsigned char confirm[]={0x8c,0x88,0x92,0xe8}; // 決定
    constexpr unsigned char back[]={0x96,0xdf,0x82,0xe9}; // 戻る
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
        if(id<2) {
            const auto &suffix=id?back:confirm;
            if(i-start>=sizeof suffix && std::equal(std::begin(suffix),std::end(suffix),source.begin()+i-sizeof suffix))
                result.mask|=1u<<id;
            else refused|=1u<<id;
        }
        result.controls.append(reinterpret_cast<const char *>(source.data()+i),4);
        i+=4;start=i;
    }
    result.mask&=~refused; // an ambiguous repeated action never gets replaced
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
    Scope scope{pinned?s:nullptr,c.r[29].w[0],object,pointer,pc==0x132af0?2176u:2160u,snapshot(),std::move(bytes),0,{},0};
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
void publish_bindings(const std::array<Label,2> &keys) {std::lock_guard guard(lock);if(published.keyboard!=keys){published.keyboard=keys;++published.revision;}}
void accepted_input(Device d) {std::lock_guard guard(lock);if(published.device!=d){published.device=d;++published.revision;}}
Snapshot snapshot(){std::lock_guard guard(lock);return published;}
Label label(const Snapshot &s,unsigned id) {
    if(id>1)return {};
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
    for(std::size_t i=pending.size();i-->0;)if(c.r[29].w[0]==pending[i].cpu.r[29].w[0] && c.r[22].w[0]==pending[i].context) {
        require(ld32(pending[i].context+48)==0 && ld32(pending[i].context)==ld32(pending[i].context+4),
            "native prompt flush continuation drift");
        auto budget=c.budget;c=pending[i].cpu;c.budget=budget;pending.erase(pending.begin()+i);break;
    }
    auto it=std::find_if(scopes.rbegin(),scopes.rend(),[&](auto &s){return s.frame==2160 && s.object==c.r[20].w[0] && s.sp==c.r[29].w[0]+2160+336;});
    if(it==scopes.rend())return false;
    const auto context=c.r[17].w[0],object=c.r[20].w[0];
    if(!span(context,64)||!span(object,180))return false;
    auto token=ld32(context+36);
    require(ld32(object)==it->pointer && std::equal(it->bytes.begin(),it->bytes.end(),g_ram+it->pointer),"native prompt immutable layout drift");
    if(token<it->pointer || token+4>it->pointer+it->bytes.size() || ld8(token)!='I'||ld8(token+1)!='M'||ld8(token+2)!='0')return false;
    unsigned id=ld8(token+3)-'0';if(id>1)return false;
    if(c.r[23].w[0]!=(id?0x413458u:0x413430u))return false;
    if(it->source ? !binding(*it->source) :
        (!(it->certified_actions&(1u<<id)) || !certified_binding(it->certified_pointer,it->certified_original)))return false;
    auto legend=label(it->mode,id);if(!drawable(legend)){++stats.refused;return false;}
    auto rects=rectangles(legend);
    // One REGLIST packet with explicit PRIM/RGBAQ/XYZ2/XYZ2 per span.
    // PRE is ignored for REGLIST; never inherit a previous textured primitive.
    const auto qwords=1u+unsigned(rects.size()*2),queue=c.r[22].w[0];
    if(!span(queue,64)||!qwords||qwords>=512)return false;
    auto packet=ld32(queue),used=ld32(queue+48);
    const int x=ld32(context+16),y=c.r[19].w[0],w=c.r[21].w[0],h=c.r[18].w[0];
    if(w<=0||h<=0||w>4096||h>4096||used>=512)return false;
    const auto bytes=qwords*16, offset=packet-kScratchpadBase;
    const auto bank_start=ld32(queue+4);
    const bool scratch=offset<kScratchpadSize && !(offset&15) &&
        bank_start==kScratchpadBase+(offset/at1::native_packets::kBankBytes)*at1::native_packets::kBankBytes &&
        packet-bank_start==used*16;
    if(!scratch && !span(packet,bytes))return false;
    if(used+qwords>=512){
        // Use the game's REAL packet-flush owner, not an unbounded host buffer.
        // Preserve caller-saved registers across this extra native call. The
        // normal AOT dispatch/scheduler resumes this same leaf afterwards.
        require(pending.size()<32,"native prompt pending flush capacity");
        pending.push_back({c,queue});c.r[4].w[0]=queue;c.r[31].w[0]=pc;c.pc=0x10694c;++stats.flushes;return true;
    }
    if(scratch && bytes>at1::native_packets::kBankBytes-offset%at1::native_packets::kBankBytes)return false;
    const auto depth=ld32(0xa7a798);
    // Only the original System footer's authenticated confirm action. The
    // exact same qualified scopes translated by the ELF UI owner may use it.
    if (scratch && !g_watch_on && id==0 && legend.mark==Mark::enter &&
        (it->source ? it->source->pointer : it->certified_pointer)==source &&
        ::at1::native_ui::packet_consumer::consume.load()) try {
        if (::at1::deferred_enter::reserve(offset,{x,y,w,h,depth,unsigned(c.r[2].d[0]>>24)&255,rects})) {
            st32(queue,packet+qwords*16);st32(queue+48,used+qwords);++stats.replacements;++stats.staged_draws;
            c.pc=0x13342c;return true;
        }
    } catch (const std::bad_alloc &) {} // no logical bytes reserved on failure
    const auto xy=[&](int xx,int yy){return std::uint64_t(std::uint16_t(xx))|
        (std::uint64_t(std::uint16_t(yy))<<16)|(std::uint64_t(depth)<<32);};
    const auto alpha=c.r[2].d[0]&0xff000000ull;
    st64(packet,rects.size()|(1ull<<15)|(1ull<<58)|(4ull<<60));
    st64(packet+8,0x5510); // REGLIST PRIM, RGBAQ, XYZ2, XYZ2
    auto at=packet+16;
    for(const auto &r:rects){
        st64(at,0x146);
        st64(at+8,alpha|0x00ffffffu);
        st64(at+16,xy(x+r.x0*w/raster_width,y+r.y0*h/22));
        st64(at+24,xy(x+r.x1*w/raster_width,y+r.y1*h/22));
        at+=32;
    }
    // Keep the exact packet and guest continuation. Only a sealed scratch DMA
    // can replace its rasterization, at the original PATH3 tag in draw order.
    if(scratch && at1::native_ui::packet_consumer::consume.load()) try {
        at1::native_ui::Canvas canvas;
        if(native_canvas(rects,x,y,w,h,unsigned(alpha>>24),depth,canvas) &&
           at1::native_packets::stage(offset,{scratch_bytes(offset,bytes),bytes},std::move(canvas)))
            ++stats.staged_draws;
    } catch(const std::bad_alloc &) {} // GS still receives the exact emitted packet
    st32(queue,packet+qwords*16);st32(queue+48,used+qwords);++stats.replacements;
    // Continue ORIGINAL gap, count52, consumed-length, color restore and state
    // restoration. Width/height and count48 are never replaced with text metrics.
    c.pc=0x13342c;return true;
}
}

