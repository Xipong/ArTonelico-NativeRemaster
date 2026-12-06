#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ps2::renderer::at1_fmv::subtitles {

inline constexpr std::size_t max_pack_size = 16u * 1024u * 1024u;
inline constexpr unsigned no_picture = 0xffffffffu;
using Hash = std::array<std::uint8_t,32>;
inline constexpr Hash retail_elf{
    0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,
    0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};

// CRI exports the original picture time locally to the current stream pass,
// in milliframes for the admitted 24/30 fps profiles. The game's +200 word
// counts draws, not pictures (the decoder can skip pictures or loop).
inline unsigned source_picture(std::uint32_t time, unsigned scale) {
    return (scale == 24000 || scale == 30000) && time <= 0x7fffffffu && time % 1000 == 0
        ? time / 1000 : no_picture;
}

struct Patch {
    unsigned first, end, x, y, w, h; // [first,end), decoded lattice coordinates
    std::span<const std::uint8_t> la; // V1 gray/coverage; V2 erase mask/target ink
    std::span<const std::uint8_t> opacity; // opacity at each decoded picture
    // V3 ticker only: one checked signed horizontal origin per CRI frame.
    std::vector<std::int16_t> origin;
    // V4 AVAN history only: coverage of the dark keyline, before white ink.
    std::span<const std::uint8_t> outline;
};
// The first authored credit group of exactly retail Movie/94. No generic
// vertical-video mode: these coordinates are the measured cast-roll lattice.
namespace ending94 {
inline constexpr unsigned end=487, width=640, height=448, x=280, w=344, h=468;
inline constexpr Hash sfd_sha{
    0xbe,0x22,0x76,0x4f,0x60,0x2a,0xb8,0xc5,0x85,0x30,0x27,0x98,0x81,0x51,0xf1,0x51,
    0xd4,0xbb,0x2d,0x79,0x75,0x1c,0xae,0x3c,0x97,0xd2,0xcc,0xf6,0x9c,0x02,0xd1,0xb4};
inline constexpr int row(int reference, unsigned picture) {
    const int n=reference*1000+(192-int(picture))*1855+500;
    return n>=0 ? n/1000 : (n-999)/1000;
}
struct Matte {
    std::uint16_t y{};
    // The owning Movie keeps the validated RLE packet alive.
    std::span<const std::uint8_t> runs;
};
inline bool read_matte(Matte &matte, std::size_t extent, std::span<const std::uint8_t> encoded) {
    auto rest = encoded;
    std::size_t cursor = 0;
    bool has_ink = false;
    while (!rest.empty()) {
        const auto code = rest.front();
        const unsigned count = (code & 127) + 1;
        rest = rest.subspan(1);
        if (count > extent - cursor) return false;
        if (!(code & 128)) {
            if (count > rest.size()) return false;
            const auto literal = rest.first(count);
            has_ink = has_ink || std::any_of(literal.begin(),literal.end(),[](auto value) { return value != 0; });
            rest = rest.subspan(count);
        }
        cursor += count;
    }
    if (cursor != extent || !has_ink) return false;
    matte.runs = encoded;
    return true;
}

// Walk only literal bytes. Long blank regions consume one control byte each
// and never need a materialized per-picture mask.
inline void erase_matte(const Matte &matte, unsigned left, unsigned columns, std::span<std::uint32_t> pixels, std::size_t pitch=width) {
    unsigned cursor = 0;
    auto runs = matte.runs;
    while (!runs.empty()) {
        const auto code = runs.front();
        const unsigned count = (code & 127) + 1;
        runs = runs.subspan(1);
        if (!(code & 128)) {
            for (unsigned n=0; n<count; ++n) {
                unsigned bits = runs[n];
                if (!bits) continue;
                const unsigned i = cursor+n;
                const auto base = (matte.y+i/columns)*pitch + left + 8*(i%columns);
                while (bits) {
                    pixels[base+std::countr_zero(bits)] &= 0xff000000u;
                    bits &= bits-1;
                }
            }
            runs = runs.subspan(count);
        }
        cursor += count;
    }
}
struct Cast {
    std::array<std::uint8_t,height> fade{};
    std::span<const std::uint8_t> ink;
    std::vector<Matte> mattes;
};
inline bool read(Cast &cast, std::span<const std::uint8_t> &in) {
    const auto word=[](const std::uint8_t *p) -> std::uint32_t {
        return p[0] | (unsigned(p[1])<<8) | (unsigned(p[2])<<16) | (unsigned(p[3])<<24);
    };
    constexpr unsigned table=8+height+w*h;
    constexpr unsigned data=table+4*(end+1);
    if (in.size()<data || word(in.data())!=0 || word(in.data()+4)!=end) return false;
    const auto *p=in.data();
    const auto offset=[&](unsigned i) { return word(p+table+i*4); };
    if (offset(0)!=0 || offset(end)>in.size()-data || !offset(end)) return false;
    std::copy_n(p+8,height,cast.fade.begin());
    if (std::any_of(cast.fade.begin(),cast.fade.begin()+8,[](unsigned i){return i!=0;}) ||
        std::any_of(cast.fade.begin()+440,cast.fade.end(),[](unsigned i){return i!=0;})) return false;
    cast.ink=in.subspan(8+height,w*h);
    // Preserve all inter-row gaps; the moving canvas has no background.
    constexpr std::array<unsigned,15> starts{0,38,89,115,141,192,218,243,269,294,320,345,371,397,449};
    for (unsigned y=0,j=0;y<h;++y) {
        if (j+1<starts.size() && y==starts[j+1]) ++j;
        if (y>=starts[j]+19 && std::any_of(cast.ink.begin()+y*w,cast.ink.begin()+(y+1)*w,
                                         [](unsigned a){return a!=0;})) return false;
    }
    cast.mattes.resize(end);
    for (unsigned i=0;i<end;++i) {
        const auto a=offset(i), b=offset(i+1);
        if (a>b || b>offset(end)) return false;
        if (a==b) continue;
        auto by=in.subspan(data+a,b-a);
        if (by.size()<5) return false;
        const unsigned y0=by[0] | (unsigned(by[1])<<8), y1=by[2] | (unsigned(by[3])<<8);
        // Follow the measured entry/exit and never erase into RPE underneath.
        const unsigned upper=std::clamp(row(66,i),0,int(height));
        const unsigned lower=std::clamp(row(546,i),0,int(height));
        if (y0<upper || y0>=y1 || y1>lower) return false;
        auto &m=cast.mattes[i];
        m.y=static_cast<std::uint16_t>(y0);
        const auto need=(y1-y0)*(w/8);
        if (!read_matte(m,need,by.subspan(4))) return false;
    }
    in=in.subspan(data+offset(end));
    return true;
}
}

// Contiguous, independently authored vocal group of retail Movie/94 only.
namespace ending94 {
namespace vocal {
inline constexpr unsigned begin=297, stop=602, x=304, w=216, h=134;
inline constexpr std::array<unsigned,5> starts{0,39,64,90,115};
struct Track {
    std::span<const std::uint8_t> ink;
    std::vector<Matte> mattes;
};
inline std::pair<unsigned,unsigned> lane(unsigned picture) {
    return {std::clamp(row(605,picture),0,int(height)),
            std::clamp(row(796,picture),0,int(height))};
}
inline bool read(Track &track, std::span<const std::uint8_t> &in) {
    constexpr std::array<std::uint8_t,8> magic{'A','1','V','O','C','A','L','1'};
    const auto word=[](const std::uint8_t *p) -> std::uint32_t {
        return p[0] | (unsigned(p[1])<<8) | (unsigned(p[2])<<16) | (unsigned(p[3])<<24);
    };
    constexpr unsigned header=16, table=header+w*h, n=stop-begin, data=table+4*(n+1);
    if (in.size()<data || !std::equal(magic.begin(),magic.end(),in.begin()) ||
        word(in.data()+8)!=begin || word(in.data()+12)!=stop) return false;
    const auto *p=in.data();
    const auto offset=[&](unsigned i) { return word(p+table+4*i); };
    if (offset(0) || !offset(n) || offset(n)>in.size()-data) return false;
    track.ink=in.subspan(header,w*h);
    for (unsigned y=0,j=0;y<h;++y) {
        if (j+1<starts.size() && y==starts[j+1]) ++j;
        if (y>=starts[j]+19 && std::any_of(track.ink.begin()+y*w,track.ink.begin()+(y+1)*w,
                                         [](unsigned a){return a!=0;})) return false;
    }
    track.mattes.resize(n);
    for (unsigned i=0;i<n;++i) {
        const auto a=offset(i), b=offset(i+1);
        if (a>=b || b>offset(n) || b-a<5) return false;
        auto bytes=in.subspan(data+a,b-a);
        const unsigned y0=bytes[0] | (unsigned(bytes[1])<<8), y1=bytes[2] | (unsigned(bytes[3])<<8);
        const auto [top,bottom]=lane(begin+i);
        if (y0<top || y1>bottom || y0>=y1) return false;
        auto &m=track.mattes[i];
        m.y=static_cast<std::uint16_t>(y0);
        const auto need=(y1-y0)*(w/8);
        if (!read_matte(m,need,bytes.subspan(4))) return false;
    }
    in=in.subspan(data+offset(n));
    return true;
}
}
}

// AVAN retouch is also bound to the exact retail stream, not just its ordinal.
namespace avan93 {
inline constexpr Hash sfd_sha{
    0x3b,0xdf,0xa9,0xbe,0x97,0x5f,0xe8,0xbd,0x6c,0x06,0xb8,0xb4,0x20,0xa2,0x61,0x2a,
    0xe9,0x2b,0xa0,0xf1,0x6e,0x11,0x7a,0x4d,0xa0,0x0b,0xca,0x8b,0xca,0x76,0xbe,0x6e};
}
// Compact per-scanline ink for a source-registered roll. This wire carries only
// coverage: it cannot choose the source, geometry, mask, clock, or color policy.
namespace scrolling_ink {
struct Line { unsigned x, offset, size; };
struct Atlas {
    std::vector<Line> lines;
    std::span<const std::uint8_t> ink;
};
inline bool read(Atlas &atlas, std::span<const std::uint8_t> body,
                 unsigned width, std::span<const std::uint8_t> owned) {
    atlas.ink=body;
    atlas.lines.reserve(owned.size());
    bool have_ink=false;
    for (auto use : owned) {
        if (body.size()<4) return false;
        const unsigned x=body[0] | (unsigned(body[1])<<8);
        const unsigned n=body[2] | (unsigned(body[3])<<8);
        body=body.subspan(4);
        if (x>width || n>width-x || n>body.size()) return false;
        if (n ? (!use || !body.front() || !body[n-1]) : x!=0) return false;
        atlas.lines.push_back({x,unsigned(atlas.ink.size()-body.size()),n});
        have_ink |= n!=0;
        body=body.subspan(n);
    }
    return body.empty() && have_ink;
}
inline constexpr int shift(unsigned reference, unsigned picture, int millipixels) {
    const int n=(int(reference)-int(picture))*millipixels+500;
    return n>=0 ? n/1000 : (n-999)/1000;
}
} // namespace scrolling_ink

namespace ending94::staff {
inline constexpr unsigned first=508, stop=1544, reference=600;
inline constexpr int slope=1855, y0=275, y1=1776, rim_end=318;
inline constexpr unsigned x0=224, x1=624, old_x0=289, old_x1=352;
inline constexpr std::array<std::pair<int,int>,3> companies{{{570,591},{1715,1733},{1751,1776}}};
inline constexpr std::array<std::pair<int,int>,48> ink_rows{{
    {279,298},{324,343},{349,368},{374,393},{400,419},{451,470},{477,496},{502,521},
    {528,547},{553,570},{595,614},{655,674},{680,699},{706,725},{731,750},{757,776},
    {808,827},{833,852},{859,878},{884,903},{910,929},{960,979},{989,1008},{1014,1033},
    {1040,1059},{1066,1085},{1091,1110},{1116,1135},{1162,1181},{1187,1206},{1238,1257},{1266,1285},
    {1291,1310},{1317,1336},{1342,1361},{1368,1387},{1393,1412},{1419,1438},{1465,1484},{1498,1517},
    {1523,1542},{1568,1587},{1595,1614},{1621,1640},{1646,1665},{1672,1691},{1698,1715},{1734,1751}}};
inline constexpr bool protected_row(int y) {
    for (const auto &[a,b] : companies) if (a<=y && y<b) return true;
    return false;
}
inline constexpr auto owned=[] {
    std::array<std::uint8_t,y1-y0> result{};
    for (const auto &[a,b] : ink_rows) for (int y=a;y<b;++y) if (!protected_row(y)) result[y-y0]=1;
    return result;
}();
inline constexpr int shift(unsigned picture) { return scrolling_ink::shift(reference,picture,slope); }
static_assert(first>=ending94::end);
static_assert([] {
    // Protect the complete vocal edit lane, not just a particular matte or ink.
    for (unsigned f=first;f<ending94::vocal::stop;++f)
        if (std::clamp(ending94::row(796,f),0,int(height))>std::clamp(y0+shift(f),0,int(height))) return false;
    return true;
}());
inline bool read(scrolling_ink::Atlas &atlas, std::span<const std::uint8_t> &input) {
    constexpr std::array<std::uint8_t,8> magic{'A','1','S','T','A','F','F','1'};
    constexpr unsigned header=12;
    if (input.size()<header || !std::equal(magic.begin(),magic.end(),input.begin())) return false;
    const auto *p=input.data()+8;
    const unsigned n=p[0] | (unsigned(p[1])<<8) | (unsigned(p[2])<<16) | (unsigned(p[3])<<24);
    if (n>input.size()-header || n>owned.size()*(4+x1-x0) ||
        !scrolling_ink::read(atlas,input.subspan(header,n),x1-x0,owned)) return false;
    for (const auto &[a,b] : ink_rows) {
        if (std::none_of(atlas.lines.begin()+a-y0,atlas.lines.begin()+b-y0,
                         [](const auto &line){return line.size!=0;})) return false;
    }
    input=input.subspan(header+n);
    return true;
}

// Validate the actual decoded RGB before changing even one texel. The only
// chroma exception is the measured MPEG rim from the preceding logo. Weak
// residue outside its narrow old label survives unless covered by new ink.
inline bool eligible_row(std::span<const std::uint32_t> pixels, bool rim) {
    for (unsigned x=0;x<pixels.size();++x) {
        const unsigned rgb=pixels[x]&0xffffffu;
        if (!rgb) continue;
        if (!rim) {
            if (x<x0 || x>=x1 || rgb!=(rgb&255)*0x010101u) return false;
        } else {
            const unsigned r=rgb&255, g=(rgb>>8)&255, b=rgb>>16;
            const unsigned hi=std::max({r,g,b});
            if (hi>16 && (x<old_x0 || x>=old_x1 || hi-std::min({r,g,b})>5)) return false;
        }
    }
    return true;
}
inline bool apply(const scrolling_ink::Atlas &atlas, const Cast &cast, unsigned picture,
                  std::span<std::uint32_t> pixels, std::size_t pitch) {
    if (picture<first || picture>=stop) return false;
    const int dy=shift(picture);
    const int top=std::max(0,y0+dy), bottom=std::min(int(height),y1+dy);
    for (int y=top;y<bottom;++y) {
        const int ref=y-dy;
        if (!protected_row(ref) && !eligible_row(pixels.subspan(y*pitch,width),ref<rim_end)) return false;
    }
    bool changed=false;
    for (int y=top;y<bottom;++y) {
        const int ref=y-dy;
        if (protected_row(ref)) continue;
        auto row=pixels.subspan(y*pitch,width);
        const bool rim=ref<rim_end;
        for (unsigned x=rim ? old_x0 : x0; x<(rim ? old_x1 : x1); ++x) {
            if (row[x]&0xffffffu) { row[x]&=0xff000000u; changed=true; }
        }
        const auto &line=atlas.lines[ref-y0];
        const unsigned fade=cast.fade[y];
        if (!fade) continue;
        for (unsigned i=0;i<line.size;++i) {
            const unsigned coverage=(unsigned(atlas.ink[line.offset+i])*fade+127)/255;
            if (!coverage) continue;
            auto &p=row[x0+line.x+i];
            // Exact proof operator: replace RGB with faded coverage, not an
            // over-blend onto the possible weak rim. Original GS alpha survives.
            p=(p&0xff000000u) | (coverage*0x010101u);
            changed=true;
        }
    }
    return changed;
}
} // namespace ending94::staff

// Grayscale credit bands of the exact retail Movie/95.
namespace ending95 {
inline constexpr unsigned width=640,height=448,stop=661,reference=192;
inline constexpr unsigned rate=30000,frames=6420,bytes=78653440;
inline constexpr unsigned x0=280,x1=624;
inline constexpr int y0=103,y1=798,slope=1728;
inline constexpr Hash sfd_sha{
    0x02,0x59,0x07,0x76,0xd4,0x99,0x3d,0x85,0x05,0x21,0xf8,0x8d,0x87,0x49,0x01,0x1b,
    0xfd,0xd4,0x4b,0x1e,0x37,0x2f,0xe3,0xe4,0x44,0xce,0xff,0x81,0xcd,0x24,0x83,0x3a};
inline constexpr std::array<std::pair<int,int>,2> bands{{{97,573},{657,801}}};
inline constexpr std::array<int,20> starts{
    103,141,192,218,243,294,320,346,371,397,423,448,474,499,552,664,703,728,754,779};
inline constexpr unsigned cell_height=19;
inline constexpr auto owned=[] {
    std::array<std::uint8_t,y1-y0> out{};
    for (const int a:starts) for (int y=a;y<a+int(cell_height);++y) out[y-y0]=1;
    return out;
}();
static_assert([] {
    for (const int a:starts)
        if (!((bands[0].first<=a && a+int(cell_height)<=bands[0].second) ||
              (bands[1].first<=a && a+int(cell_height)<=bands[1].second))) return false;
    return true;
}());
struct Track {
    std::array<std::uint8_t,height> fade{};
    scrolling_ink::Atlas atlas;
};
inline bool read(Track &track, std::span<const std::uint8_t> &input) {
    constexpr std::array<std::uint8_t,8> magic{'A','1','E','N','D','9','5','1'};
    constexpr unsigned header=12;
    if (input.size()<header || !std::equal(magic.begin(),magic.end(),input.begin())) return false;
    const auto *p=input.data()+8;
    const unsigned n=p[0] | (unsigned(p[1])<<8) | (unsigned(p[2])<<16) | (unsigned(p[3])<<24);
    if (n<height || n>input.size()-header || n>height+owned.size()*(4+x1-x0)) return false;
    std::copy_n(input.begin()+header,height,track.fade.begin());
    if (std::any_of(track.fade.begin()+85,track.fade.begin()+364,[](auto v){return v!=255;}) ||
        !scrolling_ink::read(track.atlas,input.subspan(header+height,n-height),x1-x0,owned)) return false;
    for (const int a:starts) {
        const auto first_line=track.atlas.lines.begin()+a-y0;
        if (std::none_of(first_line,first_line+cell_height,[](const auto &line){return line.size!=0;})) return false;
    }
    input=input.subspan(header+n);
    return true;
}
inline bool apply(const Track &track, unsigned picture, std::span<std::uint32_t> pixels, std::size_t pitch) {
    if (picture>=stop) return false;
    const int dy=scrolling_ink::shift(reference,picture,slope);
    const auto clip=[](int y){ return std::clamp(y,0,int(height)); };
    // Inspect both complete visible bands before modifying either. RGB in the
    // RPE gap and around the logo is not sampled or written at all.
    for (const auto &[a,b]:bands) for (int y=clip(a+dy);y<clip(b+dy);++y) {
        const auto row=pixels.subspan(y*pitch,width);
        for (unsigned x=0;x<width;++x) {
            const unsigned rgb=row[x]&0xffffffu;
            if (rgb && (x<x0 || x>=x1 || rgb!=(rgb&255)*0x010101u)) return false;
        }
    }
    bool changed=false;
    for (const auto &[a,b]:bands) for (int y=clip(a+dy);y<clip(b+dy);++y) {
        auto row=pixels.subspan(y*pitch,width);
        for (unsigned x=x0;x<x1;++x) {
            if (row[x]&0xffffffu) { row[x]&=0xff000000u; changed=true; }
        }
        const int ref=y-dy;
        if (ref<y0 || ref>=y1 || !track.fade[y]) continue;
        const auto &line=track.atlas.lines[ref-y0];
        for (unsigned i=0;i<line.size;++i) {
            const unsigned fade=(unsigned(track.atlas.ink[line.offset+i])*track.fade[y]+127)/255;
            if (!fade) continue;
            auto &pixel=row[x0+line.x+i];
            pixel=(pixel&0xff000000u) | (fade*0x010101u);
            changed=true;
        }
    }
    return changed;
}
} // namespace ending95

namespace ending99 {
inline constexpr unsigned width=640,height=448,frames=2698,stop=900,reference=460;
inline constexpr int x0=226,x1=574,y0=27,y1=383;
inline constexpr int plate_x0=282,plate_x1=420,plate_y0=184;
inline constexpr std::array<unsigned,2> plate_bottom{448,321};
inline constexpr unsigned corridor_first=539, white=254;
inline constexpr Hash sfd_sha{
    0x40,0xd3,0x6e,0x3d,0x16,0xa7,0x6a,0x1e,0xf1,0xbd,0x7f,0x91,0x23,0xa9,0x25,0x45,
    0x8b,0xdb,0x13,0x81,0x35,0xe3,0x85,0x1a,0x2f,0x4a,0xb4,0x92,0x6c,0x6f,0xf0,0xe8};
struct Track {
    scrolling_ink::Atlas matte,ink,keyline;
    std::array<std::span<const std::uint8_t>,2> plates;
    std::array<std::uint8_t,height> edge_fade{};
    std::array<std::uint8_t,stop> scene_fade{};
};

inline bool read(Track &track,std::span<const std::uint8_t> &input) {
    constexpr std::array<std::uint8_t,8> magic{'A','1','E','N','D','9','9','1'};
    if(input.size()<magic.size()||!std::equal(magic.begin(),magic.end(),input.begin()))return false;
    input=input.subspan(magic.size());
    const auto take=[&](auto &value) {
        if(input.size()<value.size())return false;
        std::copy_n(input.begin(),value.size(),value.begin());
        input=input.subspan(value.size());
        return true;
    };
    if(!take(track.edge_fade)||!take(track.scene_fade))return false;
    for(unsigned i=0;i<track.plates.size();++i) {
        const auto bytes=(plate_x1-plate_x0)*(plate_bottom[i]-plate_y0)*3;
        if (input.size()<bytes) return false;
        track.plates[i]=input.first(bytes);
        input=input.subspan(bytes);
    }
    std::array<std::uint8_t,y1-y0> rows{};
    rows.fill(1);
    for(auto *atlas:{&track.matte,&track.ink,&track.keyline}) {
        if(input.size()<4)return false;
        const auto size=unsigned(input[0])|(unsigned(input[1])<<8)|
            (unsigned(input[2])<<16)|(unsigned(input[3])<<24);
        input=input.subspan(4);
        if(size>input.size()||!scrolling_ink::read(*atlas,input.first(size),x1-x0,rows))return false;
        input=input.subspan(size);
    }
    return true;
}

inline bool apply(const Track &,unsigned picture,std::span<std::uint32_t> pixels, std::size_t pitch);
} // namespace ending99

struct Movie {
    // Uncompressed sprites, opacities, credits lines and background plates
    // live in this immutable wire allocation for the lifetime of every copy.
    std::shared_ptr<const std::uint8_t[]> wire;
    unsigned record, rate, frames, bytes, width, height;
    Hash sha;
    std::vector<Patch> patches;
    std::optional<ending94::Cast> cast;
    std::optional<ending94::vocal::Track> vocal;
    std::optional<scrolling_ink::Atlas> staff;
    std::optional<ending95::Track> ending31;
    std::optional<ending99::Track> shurelia;
};

inline bool read_ending(Movie &m, unsigned marker, std::span<const std::uint8_t> &input) {
    if (m.record == 94)
        return marker == 0x40000000u && m.rate == 30000 && m.frames == 5760 &&
               m.bytes == 74960896 && m.sha == ending94::sfd_sha &&
               m.width == ending94::width && m.height == ending94::height &&
               ending94::read(m.cast.emplace(),input) &&
               ending94::vocal::read(m.vocal.emplace(),input) &&
               ending94::staff::read(m.staff.emplace(),input);
    if (m.record == 95)
        return marker == 0x20000000u && m.rate == ending95::rate && m.frames == ending95::frames &&
               m.bytes == ending95::bytes && m.sha == ending95::sfd_sha &&
               m.width == ending95::width && m.height == ending95::height &&
               ending95::read(m.ending31.emplace(),input);
    return m.record == 99 && marker == 0x10000000u && m.rate == 30000 && m.frames == ending99::frames &&
           m.bytes == 34545664 && m.sha == ending99::sfd_sha &&
           m.width == ending99::width && m.height == ending99::height &&
           ending99::read(m.shurelia.emplace(),input);
}

inline constexpr auto ignore_ending_cost=[] { return [](const Movie &,std::size_t,bool) {}; };

template <class ObserveEnding = decltype(ignore_ending_cost)>
inline std::optional<std::vector<Movie>> parse(
        std::shared_ptr<const std::uint8_t[]> wire, std::size_t size, ObserveEnding observe_ending = ignore_ending_cost) {
    if (!wire || size > max_pack_size || size < 44) return {};
    std::span<const std::uint8_t> input(wire.get(),size);
    constexpr std::array<std::uint8_t,8> magic{'A','T','1','F','M','V','0','9'};
    const auto get_array = [&]<std::size_t N>(std::array<std::uint8_t,N> &out) {
        if (input.size() < N) return false;
        for (auto &byte : out) { byte = input.front(); input = input.subspan(1); }
        return true;
    };
    auto header = magic;
    Hash elf{};
    if (!get_array(header) || header != magic || !get_array(elf) || elf != retail_elf) return {};
    const auto get = [&]<class... Words>(Words &...value) {
        if (input.size() < sizeof...(Words)*4) return false;
        for (auto p : {&value...}) {
            *p = input[0] | (std::uint32_t(input[1])<<8) | (std::uint32_t(input[2])<<16) | (std::uint32_t(input[3])<<24);
            input = input.subspan(4);
        }
        return true;
    };
    unsigned count{};
    if (!get(count) || !count || count > 104) return {};
    std::vector<Movie> result;
    result.reserve(count);
    constexpr unsigned cast_marker = 0x40000000u;
    constexpr unsigned high_bit = 0x80000000u;
    for (unsigned i = 0; i < count; ++i) {
        Movie m{};
        m.wire=wire;
        unsigned patches{};
        if (!get(m.record,m.rate,m.frames,m.bytes,m.width,m.height) || !get_array(m.sha) || !get(patches)) return {};
        if (i && result.back().record >= m.record) return {};
        if (m.record == 94 || m.record == 95 || m.record == 99) {
            const auto report=observe_ending();
            const auto available=input.size();
            const bool valid=read_ending(m,patches,input);
            report(m,available-input.size(),valid);
            if (!valid) return {};
            result.push_back(std::move(m));
            continue;
        }
        if (patches & cast_marker) return {};
        const bool ticker = (patches & high_bit) != 0;
        if (ticker) {
            patches &= 0x7fffffffu;
            // Narrow layout for the subtitled retail completion cards. Merely
            // parsing a record does not admit its SFD or its runtime profile.
            if (m.record < 42 || m.record > 62 || m.rate != 30000 || m.frames != 480 ||
                m.width != 640 || m.height != 448 || patches > 2) return {};
        }
        if (m.record >= 104 || m.record == 92 ||
            (m.rate != 24000 && m.rate != 30000) || !m.frames || m.frames > 100000 ||
            !m.bytes || m.bytes > 128u*1024u*1024u || !patches || patches > 256 ||
            !((m.width == 640 && m.height == 448) || (m.width == 320 && m.height == 224))) return {};
        unsigned light_parts = 0;
        m.patches.reserve(patches);
        for (unsigned j = 0; j < patches; ++j) {
            Patch p{};
            if (!get(p.first,p.end,p.x,p.y,p.w,p.h)) return {};
            const bool light = (p.first & high_bit) != 0;
            if (light && (ticker || m.record != 93 || m.rate != 30000 ||
                          m.frames != 4110 || m.bytes != 69478400 || m.sha != avan93::sfd_sha ||
                          m.width != 640 || m.height != 448)) return {};
            if (light) p.first &= 0x7fffffffu;
            if (p.first >= p.end || p.end > m.frames ||
                p.x >= m.width || p.y >= m.height || !p.w || !p.h || p.w > m.width-p.x || p.h > m.height-p.y ||
                (ticker && (p.x != 0 || p.y < 352 || p.y+p.h > 386 || p.end-p.first < 2)) ||
                p.h > m.height/4 || p.w*p.h > m.width*m.height/8 ||
                (j && m.patches.back().first > p.first)) return {};
            if (light) {
                unsigned part = 0;
                if (p.first==637 && p.end==1044 && p.y>=170 && p.y+p.h<=214) part=1;
                if (p.first==828 && p.end==1044 && p.y>=232 && p.y+p.h<=284) part=2;
                if (p.first==1008 && p.end==1246 && p.y>=205 && p.y+p.h<=246) part=4;
                if (!part || (light_parts & part)) return {};
                light_parts |= part;
            }
            const auto size = p.w*p.h*2u;
            if (size > input.size()) return {};
            p.la=input.first(size);
            input = input.subspan(size);
            if (light) {
                if (input.size() < size/2) return {};
                const auto coverage=input.first(size/2);
                if (std::none_of(coverage.begin(),coverage.end(),[](std::uint8_t v){ return v != 0; })) return {};
                p.outline=coverage;
                input = input.subspan(size/2);
            }
            const auto frames = p.end-p.first;
            if (input.size() < frames || !input.front() || !input[frames-1]) return {};
            p.opacity=input.first(frames);
            input = input.subspan(frames);
            if (ticker) {
                if (input.size() < frames*2 ||
                    std::none_of(p.la.begin(),p.la.end(),[](std::uint8_t v) { return v != 0; })) return {};
                p.origin.reserve(frames);
                for (unsigned n=0;n<frames;++n) {
                    const unsigned bits = input[0] | (unsigned(input[1])<<8);
                    const auto x = bits < 0x8000u ? int(bits) : int(bits)-0x10000;
                    if (x <= -int(p.w) || x >= int(m.width) ||
                        (n && (x > p.origin.back() || p.origin.back()-x > 16))) return {};
                    p.origin.push_back(static_cast<std::int16_t>(x));
                    input = input.subspan(2);
                }
                if (p.origin.front() == p.origin.back()) return {};
            }
            m.patches.push_back(std::move(p));
        }
        if (light_parts && light_parts != 7) return {};
        result.push_back(std::move(m));
    }
    if (!input.empty()) return {};
    return result;
}

inline std::uint32_t blend(std::uint32_t pixel, unsigned gray, unsigned a) {
    std::uint32_t out = pixel & 0xff000000u;
    for (unsigned s : {0u,8u,16u})
        out |= ((gray*a + ((pixel>>s)&255u)*(255-a) + 127) / 255) << s;
    return out;
}

namespace ending99 {
inline bool apply(const Track &track,unsigned picture,std::span<std::uint32_t> pixels, std::size_t pitch) {
    if(picture>=stop)return false;
    // The independently registered slope is 0.86878 decoded rows per source
    // picture. Interpolate coverage vertically, including clipped edge rows.
    const int shift=(int(reference)-int(picture))*86878;
    constexpr int unit=100000;
    const int origin=shift>=0?shift/unit:(shift-(unit-1))/unit;
    const unsigned fraction=unsigned(shift-origin*unit);
    const unsigned plate=picture>=corridor_first;
    const unsigned scene_alpha=track.scene_fade[picture];
    const auto line_at=[](const scrolling_ink::Atlas &atlas,int y) {
        return y<y0||y>=y1?scrolling_ink::Line{}:atlas.lines[y-y0];
    };
    const auto pixel_at=[](const scrolling_ink::Atlas &atlas,scrolling_ink::Line line,unsigned x) {
        return x>=line.x&&x-line.x<line.size?unsigned(atlas.ink[line.offset+x-line.x]):0u;
    };
    bool changed=false;
    for(int y=std::max(0,y0+origin);y<std::min(int(height),y1+origin+1);++y) {
        const unsigned fade=track.edge_fade[y];
        if(!fade)continue;
        const int row=y-origin;
        const auto matte=line_at(track.matte,row),matte_above=line_at(track.matte,row-1);
        const auto ink=line_at(track.ink,row),ink_above=line_at(track.ink,row-1);
        const auto key=line_at(track.keyline,row),key_above=line_at(track.keyline,row-1);
        unsigned left=x1-x0,right=0;
        for(auto line:{matte,matte_above,ink,ink_above,key,key_above}) {
            if(line.size) {
                left=std::min(left,line.x);
                right=std::max(right,line.x+line.size);
            }
        }
        for(unsigned x=left;x<right;++x) {
            const auto coverage=[&](const scrolling_ink::Atlas &atlas,scrolling_ink::Line a,scrolling_ink::Line b) {
                const auto value=(pixel_at(atlas,a,x)*(unit-fraction)+pixel_at(atlas,b,x)*fraction+unit/2)/unit;
                return (value*fade+127)/255;
            };
            const auto text=coverage(track.ink,ink,ink_above);
            const auto edge=coverage(track.keyline,key,key_above);
            const bool replace=pixel_at(track.matte,matte,x)||(fraction&&pixel_at(track.matte,matte_above,x));
            if(!replace&&!text&&!edge)continue;
            auto &dst=pixels[y*pitch+x0+x];
            auto rgb=dst;
            if(replace) {
                rgb=dst&0xff000000u;
                const int px=x0+int(x);
                const bool on_plate=px>=plate_x0&&px<plate_x1&&y>=plate_y0&&y<int(plate_bottom[plate]);
                for(unsigned channel=0;channel<3;++channel) {
                    const unsigned full=on_plate
                        ? track.plates[plate][((y-plate_y0)*(plate_x1-plate_x0)+px-plate_x0)*3+channel]
                        : white;
                    const unsigned background=(full*scene_alpha+white*(255-scene_alpha)+127)/255;
                    rgb|=background<<(8*channel);
                }
            }
            if(edge)rgb=blend(rgb,252,edge);
            if(text)rgb=blend(rgb,22,text);
            changed|=dst!=rgb;
            dst=rgb;
        }
    }
    return changed;
}
} // namespace ending99

// Recover only missing glyph pixels, using the surround from THIS source
// frame. Use the endpoint pair with the gentlest local color gradient.
inline void recover(std::span<std::uint32_t> pixels, std::span<const std::uint8_t> mask,
                    unsigned width, unsigned height, unsigned x, unsigned y, std::size_t pitch) {
    constexpr unsigned distance = 48; // two-line crossfade / dilated shadow can exceed 12px
    const auto axis = [&](unsigned back, unsigned forward, unsigned stride, std::size_t pixel_step) {
        std::array<unsigned,3> value{};
        const auto i = y*width+x;
        unsigned l=1,r=1;
        while (l<=back && mask[i-l*stride]) ++l;
        while (r<=forward && mask[i+r*stride]) ++r;
        if (l>back || r>forward) return value;
        const auto at=y*pitch+x;
        const auto left=pixels[at-l*pixel_step], right=pixels[at+r*pixel_step];
        unsigned diff=0;
        for (unsigned s : {0u,8u,16u}) {
            const unsigned a=(left>>s)&255u,b=(right>>s)&255u;
            diff+=std::max(a,b)-std::min(a,b);
            value[0] |= ((a*r+b*l+(l+r)/2)/(l+r))<<s;
        }
        value[1]=diff+2*(l+r);
        value[2]=1;
        return value;
    };
    const auto h=axis(std::min(distance,x),std::min(distance,width-1-x),1,1);
    const auto v=axis(std::min(distance,y),std::min(distance,height-1-y),width,pitch);
    if (!h[2] && !v[2]) return;
    auto &p=pixels[y*pitch+x];
    const auto estimate=!v[2] || (h[2] && h[1]<=v[1]) ? h[0] : v[0];
    const auto opacity=mask[y*width+x];
    std::uint32_t result=p&0xff000000u;
    for (unsigned s : {0u,8u,16u})
        result |= ((((estimate>>s)&255u)*opacity+((p>>s)&255u)*(255-opacity)+127)/255)<<s;
    p=result;
}

// 93 light-layer only. Blend nearby mutually consistent directions instead of
// switching between H/V winners: winner switches laid visible rectangular
// shards across the blown-out core. Read endpoints in the CURRENT frame and
// only outside the union of active glyph masks, never across time.
inline void recover_light(std::span<std::uint32_t> pixels, std::span<const std::uint8_t> mask,
                          int width, int height, int x, int y, std::ptrdiff_t pitch) {
    struct Pair { unsigned score, rgb; };
    constexpr int directions[][2]={{1,0},{0,1},{1,1},{1,-1},{1,2},{1,-2},{2,1},{2,-1}};
    constexpr unsigned cost_per_step[]={3,3,4,4,7,7,7,7};
    std::array<Pair,8> pairs{};
    unsigned best=0xffffu;
    const auto index=y*width+x;
    const auto at=y*pitch+x;
    for (unsigned d=0; d<pairs.size(); ++d) {
        const auto dx=directions[d][0], dy=directions[d][1];
        const auto step=dx+dy*width;
        const auto seek=[&](int side) {
            for (int n=1; n<=18; ++n) {
                const auto a=x+side*n*dx, b=y+side*n*dy;
                if (a<0 || b<0 || a>=width || b>=height) break;
                if (!mask[index+side*n*step]) return n;
            }
            return 0;
        };
        const auto l=seek(-1), r=seek(1);
        if (!l || !r) { pairs[d].score=0xffffu; continue; }
        const auto pixel_step=dx+dy*pitch;
        const auto left=pixels[at-l*pixel_step], right=pixels[at+r*pixel_step];
        unsigned score=cost_per_step[d]*unsigned(l+r), rgb=0;
        for (unsigned s : {0u,8u,16u}) {
            const unsigned a=(left>>s)&255u, b=(right>>s)&255u;
            score+=std::max(a,b)-std::min(a,b);
            rgb|=((a*r+b*l+(l+r)/2)/(l+r))<<s;
        }
        best=std::min(best,score);
        pairs[d]={score,rgb};
    }
    if (best==0xffffu) { recover(pixels,mask,width,height,x,y,pitch); return; }
    unsigned total=0, channels[3]{};
    for (const auto &p : pairs) {
        if (p.score>=best+64) continue;
        auto weight=best+64-p.score;
        weight*=weight;
        total+=weight;
        for (unsigned k=0; k<3; ++k) channels[k]+=weight*((p.rgb>>(8*k))&255u);
    }
    const auto a=mask[index];
    const auto old=pixels[at];
    auto out=old&0xff000000u;
    for (unsigned k=0; k<3; ++k) {
        const auto estimate=(channels[k]+total/2)/total;
        out|=((estimate*a+((old>>(8*k))&255u)*(255-a)+127)/255)<<(8*k);
    }
    pixels[at]=out;
}

// Visible columns in sprite space. Check signed placement before either
// translating coordinates to the decoded lattice or reading sprite bytes.
struct Placement { unsigned x, begin, end; };
inline Placement placement(const Patch &p, unsigned picture, unsigned width) {
    const auto x = p.origin.empty() ? int(p.x) : int(p.origin[picture-p.first]);
    if (x <= -int(p.w) || x >= int(width)) return {0,0,0};
    const auto first = std::max(0,-x);
    return {unsigned(std::max(0,x)), unsigned(first), unsigned(std::min(int(p.w),int(width)-x))};
}

namespace ending94 {
inline bool apply(const Cast &cast, unsigned picture, std::span<std::uint32_t> pixels, std::size_t pitch) {
    if (picture>=end) return false;
    const auto &matte=cast.mattes[picture];
    // Only the already neutral plate is eligible. Refuse, before editing any
    // texel, if the expected black/gray lane instead contains chromatic art.
    const auto top=std::clamp(row(66,picture),0,int(height));
    const auto bottom=std::clamp(row(546,picture),0,int(height));
    for (int y=top;y<bottom;++y) for (unsigned i=0;i<w;++i) {
        const auto rgb=pixels[y*pitch+x+i]&0xffffffu;
        if (rgb!=(rgb&255)*0x010101u) return false;
    }
    erase_matte(matte,x,w/8,pixels,pitch);
    const int origin=row(75,picture)-1;
    bool changed=!matte.runs.empty();
    for (int y=std::max(0,origin); y<std::min(int(height),origin+int(h)); ++y) {
        if (!cast.fade[y]) continue;
        for (unsigned i=0;i<w;++i) {
            const unsigned a=(cast.ink[(y-origin)*w+i]*cast.fade[y]+127)/255;
            if (a) {
                auto &dst=pixels[y*pitch+x+i];
                dst=blend(dst,255,a);
                changed=true;
            }
        }
    }
    return changed;
}
}

namespace ending94::vocal {
inline bool apply(const Track &track, const Cast &cast, unsigned picture, std::span<std::uint32_t> pixels, std::size_t pitch) {
    if (picture<begin || picture>=stop) return false;
    const auto [top,bottom]=lane(picture);
    for (unsigned y=top;y<bottom;++y) for (unsigned i=0;i<w;++i) {
        const auto rgb=pixels[y*pitch+x+i]&0xffffffu;
        if (rgb!=(rgb&255)*0x010101u) return false;
    }
    const auto &m=track.mattes[picture-begin];
    erase_matte(m,x,w/8,pixels,pitch);
    const int origin=row(635,picture)-1;
    for (int y=std::max(int(top),origin); y<std::min(int(bottom),origin+int(h)); ++y) {
        if (!cast.fade[y]) continue;
        for (unsigned i=0;i<w;++i) {
            const unsigned a=(track.ink[(y-origin)*w+i]*cast.fade[y]+127)/255;
            if (a) {
                auto &dst=pixels[y*pitch+x+i];
                dst=blend(dst,255,a);
            }
        }
    }
    return true;
}
}

// Called only on the owned whole-frame material after the raw CT32 data has
// passed the ordered GIF and draw-state checks. Never touches the DMA bytes,
// GS alpha, or any texel outside raster coverage.
inline bool apply(const Movie &movie, unsigned record, unsigned picture, unsigned rate,
                  unsigned width, unsigned height, std::span<std::uint32_t> pixels,
                  bool card_outline = false, unsigned row_pitch=0) try {
    const std::size_t pitch=row_pitch ? row_pitch : width;
    if (movie.record != record || movie.rate != rate || picture >= movie.frames ||
        movie.width != width || movie.height != height || pitch<width || pixels.size()!=std::uint64_t(pitch)*height) return false;
    if (movie.ending31) return !card_outline && ending95::apply(*movie.ending31,picture,pixels,pitch);
    if (movie.shurelia) return !card_outline && ending99::apply(*movie.shurelia,picture,pixels,pitch);
    if (movie.cast) {
        if (card_outline) return false;
        // STAFF scans unmodified decoded source RGB; its owned lane is
        // disjoint from both earlier layers even during the vocal overlap.
        const bool staff=movie.staff && ending94::staff::apply(*movie.staff,*movie.cast,picture,pixels,pitch);
        const bool cast=ending94::apply(*movie.cast,picture,pixels,pitch);
        const bool vocal=movie.vocal && ending94::vocal::apply(*movie.vocal,*movie.cast,picture,pixels,pitch);
        return cast || vocal || staff;
    }
    if (movie.patches.empty()) return false;
    // Location-card outlines are not a ticker rendering option.
    if (card_outline && !movie.patches.front().origin.empty()) return false;
    unsigned minx=width,miny=height,maxx=0,maxy=0;
    bool light=false;
    for (const auto &p : movie.patches) {
        if (p.first>picture) break;
        if (picture>=p.end || !p.opacity[picture-p.first]) continue;
        const auto at=placement(p,picture,width);
        if (at.begin==at.end) continue;
        minx=std::min(minx,at.x); miny=std::min(miny,p.y);
        maxx=std::max(maxx,at.x+at.end-at.begin); maxy=std::max(maxy,p.y+p.h);
        light |= !p.outline.empty();
    }
    if (miny==height) return false;
    // Recovery stops at the first unmasked pixel in each direction. The longest
    // vertical step in recover_light is two rows, so both ends of the search
    // remain visible at the edges of the active subtitle band.
    const auto top=miny-std::min(miny,2u), bottom=std::min(height,maxy+2u);
    const auto band=pixels.subspan(top*pitch,(bottom-top)*pitch);
    const auto mask_size=(bottom-top)*width;
    std::vector<std::uint8_t> mask(mask_size), light_mask(light ? mask_size : 0);
    for (const auto &p : movie.patches) {
        if (p.first>picture) break;
        if (picture>=p.end || !p.opacity[picture-p.first]) continue;
        const auto at=placement(p,picture,width);
        const auto recovery=std::min(255u,4u*p.opacity[picture-p.first]);
        for (unsigned y=0;y<p.h;++y) for (unsigned x=at.begin;x<at.end;++x) {
            const auto i=(p.y+y-top)*width+at.x+(x-at.begin);
            auto &m=mask[i];
            const auto source=p.la[(y*p.w+x)*2];
            // Max coverage is certified hard replacement. Lesser coverage
            // is confidence-weighted and ramps with the measured fade.
            const auto a=std::uint8_t(source==255 ? 255 : (source*recovery+127)/255);
            m=std::max(m,a);
            if (a && !p.outline.empty()) light_mask[i]=1;
        }
    }
    // In a crossfade mask both glyph fields before recovering either.
    for (unsigned y=miny-top;y<maxy-top;++y) for (unsigned x=minx;x<maxx;++x) {
        const auto i=y*width+x;
        if (!mask[i]) continue;
        if (!light_mask.empty() && light_mask[i]) recover_light(band,mask,width,bottom-top,x,y,pitch);
        else recover(band,mask,width,bottom-top,x,y,pitch);
    }
    for (const auto &p : movie.patches) {
        if (p.first>picture) break;
        if (picture>=p.end) continue;
        const unsigned opacity=p.opacity[picture-p.first];
        if (!opacity) continue;
        const auto at=placement(p,picture,width);
        for (unsigned y=0;y<p.h;++y) for (unsigned x=at.begin;x<at.end;++x) {
            const unsigned a=(p.la[(y*p.w+x)*2+1]*opacity+127)/255;
            auto &pixel=pixels[(p.y+y)*pitch+at.x+(x-at.begin)];
            // 320x224 location cards have compact native letterforms and
            // high-contrast outlines. Derive a one-source-pixel outline
            // from the existing ink channel, clipped to the authored cell.
            if (card_outline && a<opacity) {
                unsigned border=0;
                for (unsigned j=y-(y>0);j<=std::min(y+1,p.h-1);++j)
                    for (unsigned i=x-(x>0);i<=std::min(x+1,p.w-1);++i)
                        border=std::max(border,unsigned(p.la[(j*p.w+i)*2+1]));
                const auto dark=(border*opacity+127)/255;
                if (dark) pixel=blend(pixel,36,dark);
            }
            if (!p.outline.empty()) {
                const unsigned dark=(p.outline[y*p.w+x]*opacity+127)/255;
                if (dark) pixel=blend(pixel,24,dark);
            }
            if (a) pixel=blend(pixel,255,a);
        }
    }
    return true;
} catch (const std::bad_alloc &) { return false; } // allocation precedes pixel edits

} // namespace ps2::renderer::at1_fmv::subtitles
