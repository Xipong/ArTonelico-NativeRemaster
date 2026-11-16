#include "at1_input_prompts.hpp"
#include "at1_native_ui.hpp"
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
};
struct Scope {
    const Source *source;
    std::uint32_t sp, object, pointer, frame;
    Snapshot mode;
    std::vector<unsigned char> bytes;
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
    if (l.mark==Mark::cross || l.mark==Mark::circle) return true;
    if (l.mark!=Mark::keycap && l.mark!=Mark::letter) return false;
    return !l.text.empty() && l.text.size()<=7 && std::all_of(l.text.begin(),l.text.end(),[](char c){return glyph(c)!=0xffff;});
}
using Bitmap=std::array<std::array<bool,32>,22>;
Bitmap raster(const Label &l) {
    Bitmap b{};
    auto dot=[&](int x,int y){if(x>=0&&x<32&&y>=0&&y<22)b[y][x]=true;};
    if(l.mark==Mark::cross) {
        for(int i=0;i<13;++i)for(int t=0;t<2;++t){dot(9+i,4+i+t);dot(21-i,4+i+t);}
    } else if(l.mark==Mark::circle) {
        for(int y=2;y<20;++y)for(int x=6;x<26;++x){int dx=2*x-31,dy=2*y-21;int d=dx*dx+dy*dy;if(d>=220&&d<=330)dot(x,y);}
    } else {
        if(l.mark==Mark::keycap) {
            for(int x=1;x<31;++x){dot(x,3);dot(x,18);}
            for(int y=3;y<19;++y){dot(1,y);dot(30,y);}
        }
        const int n=int(l.text.size()),scale=n<=3?2:1,width=(4*n-1)*scale;
        int x0=(32-width)/2,y0=(22-5*scale)/2;
        for(int i=0;i<n;++i){auto bits=glyph(l.text[i]);for(int y=0;y<5;++y)for(int x=0;x<3;++x)
            if(bits&(1u<<(14-y*3-x)))for(int yy=0;yy<scale;++yy)for(int xx=0;xx<scale;++xx)dot(x0+(4*i+x)*scale+xx,y0+y*scale+yy);}
    }
    return b;
}
struct Rect {int x0,y0,x1,y1;};
std::vector<Rect> rectangles(const Label &l) {
    auto b=raster(l);std::vector<Rect> result;
    for(int y=0;y<22;++y)for(int x=0;x<32;){if(!b[y][x]){++x;continue;}int start=x;while(x<32&&b[y][x])++x;result.push_back({start,y,x,y+1});}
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
    canvas.sprite_tail={unsigned(x-ox+last.x0*w/32),unsigned(y-oy+last.y0*h/22),
        unsigned(x-ox+last.x1*w/32),unsigned(y-oy+last.y1*h/22),depth,unsigned(rects.size()),alpha};
    if (!at1::native_ui::valid(canvas)) return false;
    for (const auto &q:rects) {
        const auto x0=ceil16(std::int64_t(x)-ox+q.x0*w/32)-left;
        const auto x1=ceil16(std::int64_t(x)-ox+q.x1*w/32)-left;
        const auto y0=ceil16(std::int64_t(y)-oy+q.y0*h/22)-top;
        const auto y1=ceil16(std::int64_t(y)-oy+q.y1*h/22)-top;
        for(auto yy=y0;yy<y1;++yy) for(auto xx=x0;xx<x1;++xx)
            canvas.rgba[std::size_t(yy)*canvas.width+xx]=0xffffffu|(alpha<<24);
    }
    out=std::move(canvas); return true;
}
bool binding(const Source &s) {
    return span(s.pointer,s.original.size()) && std::equal(s.original.begin(),s.original.end(),g_ram+s.pointer) &&
        ld32(s.producer)==s.high && ld32(s.producer+4)==0x0c0b1555 && ld32(s.producer+8)==s.low &&
        ld32(0x132af0)==0x27bdf780 && ld32(0x13233c)==0x27bdf790 &&
        ld32(0x133400)==0x3c0f0080 && ld32(0x58dfc8)==0x413430 && ld32(0x58dfcc)==0x413458 &&
        ld16(0x413430+10)==20 && ld16(0x413430+12)==22 && ld16(0x413458+10)==20 && ld16(0x413458+12)==22;
}
std::vector<unsigned char> read_string(std::uint32_t p) {
    std::vector<unsigned char> b;
    for(unsigned i=0;i<4096 && span(p+i,1);++i){auto v=ld8(p+i);b.push_back(v);if(!v)return b;}
    return {};
}
bool legal_layout(const std::vector<unsigned char> &b, const Source &s) {
    std::size_t control=0;
    for(std::size_t i=0;i+1<b.size();) {
        if(b[i]>=0x80){if(i+2>=b.size())return false;i+=2;continue;}
        if(i+4>=b.size() || control+4>s.controls.size() ||
            std::string_view(reinterpret_cast<const char*>(b.data()+i),4)!=s.controls.substr(control,4))return false;
        control+=4;i+=4;
    }
    return !b.empty() && control==s.controls.size();
}
void begin(Cpu &c,std::uint32_t pc,std::uint32_t identity) {
    const auto s=std::find_if(std::begin(sources),std::end(sources),[&](auto &s){return s.pointer==identity;});
    if(s==std::end(sources))return;
    const auto object=c.r[pc==0x132af0?4:5].w[0];
    if(!span(object,180)||c.r[28].w[0]!=0xa7ea70||!binding(*s)||scopes.size()>=32){++stats.refused;return;}
    const auto pointer=ld32(object);auto bytes=read_string(pointer);
    if(!legal_layout(bytes,*s)){++stats.refused;return;}
    // Copied/translated bytes require the source owner's explicit identity.
    scopes.push_back({s,c.r[29].w[0],object,pointer,pc==0x132af0?2176u:2160u,snapshot(),std::move(bytes)});++stats.layouts;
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
bool observe(Cpu &c,std::uint32_t pc,std::uint32_t identity) {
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
    if(c.r[23].w[0]!=(id?0x413458u:0x413430u)||!binding(*it->source))return false;
    auto legend=label(it->mode,id);if(!drawable(legend)){++stats.refused;return false;}
    auto rects=rectangles(legend);
    // One REGLIST packet with explicit PRIM/RGBAQ/XYZ2/XYZ2 per span.
    // PRE is ignored for REGLIST; never inherit a previous textured primitive.
    const auto qwords=1u+unsigned(rects.size()*2),queue=c.r[22].w[0];
    if(!span(queue,64)||!qwords||qwords>=512)return false;
    auto packet=ld32(queue),used=ld32(queue+48);
    const int x=ld32(context+16),y=c.r[19].w[0],w=c.r[21].w[0],h=c.r[18].w[0];
    if(w<=0||h<=0||w>4096||h>4096||!span(packet,qwords*16))return false;
    const auto submit=at1::native_ui::submitter.load();
    at1::native_ui::Canvas canvas;
    bool direct=false;
    // Do not add a new guest flush/yield boundary: the existing prompt scopes
    // and overflow continuation are host-owned, not a new savestate protocol.
    // An empty batch alone does NOT prove later DMA/bank equivalence.
    // Fail closed until the downstream transport contract is verified.
    if(direct_contract_verified && submit && !used) try { direct=native_canvas(rects,x,y,w,h,unsigned(c.r[2].d[0]>>24)&255,ld32(0xa7a798),canvas); }
    catch(const std::bad_alloc &) {} // no state changed; original packet remains available
    if(used+qwords>=512){
        // Use the game's REAL packet-flush owner, not an unbounded host buffer.
        // Preserve caller-saved registers across this extra native call. The
        // normal AOT dispatch/scheduler resumes this same leaf afterwards.
        require(pending.size()<32,"native prompt pending flush capacity");
        pending.push_back({c,queue});c.r[4].w[0]=queue;c.r[31].w[0]=pc;c.pc=0x10694c;++stats.flushes;return true;
    }
    if(direct && submit(canvas)) {
        ++stats.native_draws; ++stats.replacements;
        c.pc=0x13342c;return true;
    }
    auto xy=[&](int xx,int yy){return std::uint64_t(std::uint16_t(xx))|(std::uint64_t(std::uint16_t(yy))<<16)|(std::uint64_t(ld32(0xa7a798))<<32);};
    std::vector<std::uint64_t> words;
    words.push_back(rects.size()|(1ull<<15)|(1ull<<58)|(4ull<<60));
    words.push_back(0x5510); // REGLIST PRIM, RGBAQ, XYZ2, XYZ2
    const auto alpha=c.r[2].d[0]&0xff000000ull;
    for(auto r:rects){words.push_back(0x146);words.push_back(alpha|0x00ffffffu);words.push_back(xy(x+r.x0*w/32,y+r.y0*h/22));words.push_back(xy(x+r.x1*w/32,y+r.y1*h/22));}
    if(words.size()%2)words.push_back(0);
    for(unsigned i=0;i<words.size();++i)st64(packet+8*i,words[i]);
    st32(queue,packet+qwords*16);st32(queue+48,used+qwords);++stats.replacements;
    // Continue ORIGINAL gap, count52, consumed-length, color restore and state
    // restoration. Width/height and count48 are never replaced with text metrics.
    c.pc=0x13342c;return true;
}
}
