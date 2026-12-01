#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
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
    std::vector<std::uint8_t> la; // V1 gray/coverage; V2 erase mask/target ink
    std::vector<std::uint8_t> opacity; // composed CRI picture curve; empty only for V1
    // V3 ticker only: one checked signed horizontal origin per CRI frame.
    std::vector<std::int16_t> origin;
    // V4 AVAN history only: coverage of the dark keyline, before white ink.
    std::vector<std::uint8_t> outline;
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
    std::vector<std::uint8_t> bits;
};
struct Cast {
    std::array<std::uint8_t,height> fade{};
    std::vector<std::uint8_t> ink;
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
    cast.ink.assign(p+8+height,p+table);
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
        by=by.subspan(4);
        m.bits.reserve(need);
        while (!by.empty()) {
            const unsigned code=by.front(), n=(code&127)+1;
            by=by.subspan(1);
            if (n>need-m.bits.size()) return false;
            if (code&128) m.bits.insert(m.bits.end(),n,0);
            else {
                if (n>by.size()) return false;
                m.bits.insert(m.bits.end(),by.begin(),by.begin()+n);
                by=by.subspan(n);
            }
        }
        if (m.bits.size()!=need || std::none_of(m.bits.begin(),m.bits.end(),[](unsigned v){return v!=0;})) return false;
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
    std::vector<std::uint8_t> ink;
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
    track.ink.assign(p+header,p+table);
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
        bytes=bytes.subspan(4);
        m.bits.reserve(need);
        while (!bytes.empty()) {
            const unsigned code=bytes.front(), count=(code&127)+1;
            bytes=bytes.subspan(1);
            if (count>need-m.bits.size()) return false;
            if (code&128) m.bits.insert(m.bits.end(),count,0);
            else {
                if (count>bytes.size()) return false;
                m.bits.insert(m.bits.end(),bytes.begin(),bytes.begin()+count);
                bytes=bytes.subspan(count);
            }
        }
        if (m.bits.size()!=need || std::none_of(m.bits.begin(),m.bits.end(),[](unsigned v){return v!=0;})) return false;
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
    std::vector<std::uint8_t> ink;
};
inline bool read(Atlas &atlas, std::span<const std::uint8_t> body,
                 unsigned width, std::span<const std::uint8_t> owned) {
    atlas.lines.reserve(owned.size());
    for (auto use : owned) {
        if (body.size()<4) return false;
        const unsigned x=body[0] | (unsigned(body[1])<<8);
        const unsigned n=body[2] | (unsigned(body[3])<<8);
        body=body.subspan(4);
        if (x>width || n>width-x || n>body.size()) return false;
        if (n ? (!use || !body.front() || !body[n-1]) : x!=0) return false;
        atlas.lines.push_back({x,unsigned(atlas.ink.size()),n});
        atlas.ink.insert(atlas.ink.end(),body.begin(),body.begin()+n);
        body=body.subspan(n);
    }
    return body.empty() && !atlas.ink.empty();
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
                  std::span<std::uint32_t> pixels) {
    if (picture<first || picture>=stop) return false;
    const int dy=shift(picture);
    const int top=std::max(0,y0+dy), bottom=std::min(int(height),y1+dy);
    for (int y=top;y<bottom;++y) {
        const int ref=y-dy;
        if (!protected_row(ref) && !eligible_row(pixels.subspan(y*width,width),ref<rim_end)) return false;
    }
    bool changed=false;
    for (int y=top;y<bottom;++y) {
        const int ref=y-dy;
        if (protected_row(ref)) continue;
        auto row=pixels.subspan(y*width,width);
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

struct Movie {
    unsigned record, rate, frames, bytes, width, height;
    Hash sha;
    std::vector<Patch> patches;
    std::optional<ending94::Cast> cast;
    std::optional<ending94::vocal::Track> vocal;
    std::optional<scrolling_ink::Atlas> staff;
};

inline std::optional<std::vector<Movie>> parse(std::span<const std::uint8_t> input) {
    if (input.size() > max_pack_size || input.size() < 44) return {};
    constexpr std::array<std::uint8_t,8> magic{'A','T','1','F','M','V','0','1'};
    const auto get_array = [&]<std::size_t N>(std::array<std::uint8_t,N> &out) {
        if (input.size() < N) return false;
        for (auto &byte : out) { byte = input.front(); input = input.subspan(1); }
        return true;
    };
    auto header = magic;
    Hash elf{};
    if (!get_array(header)) return {};
    const bool staff_wire = header.back() == '6';
    const bool mixed_wire = staff_wire || header.back() == '4';
    const bool ticker_wire = mixed_wire || header.back() == '3';
    const bool composed = ticker_wire || header.back() == '2';
    if (composed) header.back() = '1';
    if (header != magic || !get_array(elf) || elf != retail_elf) return {};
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
    bool found_ticker = false, found_extension = false, found_staff = false;
    constexpr unsigned cast_marker = 0x40000000u;
    constexpr unsigned high_bit = 0x80000000u;
    for (unsigned i = 0; i < count; ++i) {
        Movie m{};
        unsigned patches{};
        if (!get(m.record,m.rate,m.frames,m.bytes,m.width,m.height) || !get_array(m.sha) || !get(patches)) return {};
        if (i && result.back().record >= m.record) return {};
        // A V4 Movie/94 record has exactly the cast body followed by the
        // vocal body. V6 requires one STAFF body immediately after vocal.
        // Legacy and mixed V4 containers never admit that suffix.
        if (mixed_wire && m.record == 94) {
            if (patches != cast_marker || m.rate != 30000 || m.frames != 5760 ||
                m.bytes != 74960896 || m.sha != ending94::sfd_sha ||
                m.width != ending94::width || m.height != ending94::height ||
                !ending94::read(m.cast.emplace(),input) ||
                !ending94::vocal::read(m.vocal.emplace(),input) ||
                (staff_wire && !ending94::staff::read(m.staff.emplace(),input))) return {};
            found_staff=staff_wire;
            found_extension = true;
            result.push_back(std::move(m));
            continue;
        }
        if (patches & cast_marker) return {};
        const bool ticker = ticker_wire && (patches & high_bit);
        if (ticker) {
            patches &= 0x7fffffffu;
            // Narrow layout for the subtitled retail completion cards. Merely
            // parsing a record does not admit its SFD or its runtime profile.
            if (m.record < 42 || m.record > 62 || m.rate != 30000 || m.frames != 480 ||
                m.width != 640 || m.height != 448 || patches > 2) return {};
            found_ticker = true;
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
            if (light && (!mixed_wire || ticker || m.record != 93 || m.rate != 30000 ||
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
            p.la.assign(input.begin(),input.begin()+size);
            input = input.subspan(size);
            if (light) {
                if (input.size() < size/2) return {};
                const auto coverage=input.first(size/2);
                if (std::none_of(coverage.begin(),coverage.end(),[](std::uint8_t v){ return v != 0; })) return {};
                p.outline.assign(coverage.begin(),coverage.end());
                input = input.subspan(size/2);
            }
            if (composed) {
                const auto frames = p.end-p.first;
                if (input.size() < frames || !input.front() || !input[frames-1]) return {};
                p.opacity.assign(input.begin(),input.begin()+frames);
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
            }
            m.patches.push_back(std::move(p));
        }
        if (light_parts && light_parts != 7) return {};
        found_extension = found_extension || light_parts != 0;
        result.push_back(std::move(m));
    }
    if (!input.empty() || (staff_wire && !found_staff) || (mixed_wire && !found_extension) ||
        (!mixed_wire && ticker_wire && !found_ticker)) return {};
    return result;
}

inline std::uint32_t blend(std::uint32_t pixel, unsigned gray, unsigned a) {
    std::uint32_t out = pixel & 0xff000000u;
    for (unsigned s : {0u,8u,16u})
        out |= ((gray*a + ((pixel>>s)&255u)*(255-a) + 127) / 255) << s;
    return out;
}

// Recover only missing glyph pixels, using the surround from THIS source
// frame. Use the endpoint pair with the gentlest local color gradient.
inline void recover(std::span<std::uint32_t> pixels, std::span<const std::uint8_t> mask,
                    unsigned width, unsigned height, unsigned x, unsigned y) {
    constexpr unsigned distance = 48; // two-line crossfade / dilated shadow can exceed 12px
    const auto axis = [&](unsigned back, unsigned forward, unsigned stride) {
        std::array<unsigned,3> value{};
        const auto i = y*width+x;
        unsigned l=1,r=1;
        while (l<=back && mask[i-l*stride]) ++l;
        while (r<=forward && mask[i+r*stride]) ++r;
        if (l>back || r>forward) return value;
        const auto left=pixels[i-l*stride], right=pixels[i+r*stride];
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
    const auto h=axis(std::min(distance,x),std::min(distance,width-1-x),1);
    const auto v=axis(std::min(distance,y),std::min(distance,height-1-y),width);
    if (!h[2] && !v[2]) return;
    auto &p=pixels[y*width+x];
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
                          int width, int height, int x, int y) {
    struct Pair { unsigned score, rgb; };
    constexpr int directions[][2]={{1,0},{0,1},{1,1},{1,-1},{1,2},{1,-2},{2,1},{2,-1}};
    constexpr unsigned cost_per_step[]={3,3,4,4,7,7,7,7};
    std::array<Pair,8> pairs{};
    unsigned best=0xffffu;
    const auto index=y*width+x;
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
        const auto left=pixels[index-l*step], right=pixels[index+r*step];
        unsigned score=cost_per_step[d]*unsigned(l+r), rgb=0;
        for (unsigned s : {0u,8u,16u}) {
            const unsigned a=(left>>s)&255u, b=(right>>s)&255u;
            score+=std::max(a,b)-std::min(a,b);
            rgb|=((a*r+b*l+(l+r)/2)/(l+r))<<s;
        }
        best=std::min(best,score);
        pairs[d]={score,rgb};
    }
    if (best==0xffffu) { recover(pixels,mask,width,height,x,y); return; }
    unsigned total=0, channels[3]{};
    for (const auto &p : pairs) {
        if (p.score>=best+64) continue;
        auto weight=best+64-p.score;
        weight*=weight;
        total+=weight;
        for (unsigned k=0; k<3; ++k) channels[k]+=weight*((p.rgb>>(8*k))&255u);
    }
    const auto a=mask[index];
    const auto old=pixels[index];
    auto out=old&0xff000000u;
    for (unsigned k=0; k<3; ++k) {
        const auto estimate=(channels[k]+total/2)/total;
        out|=((estimate*a+((old>>(8*k))&255u)*(255-a)+127)/255)<<(8*k);
    }
    pixels[index]=out;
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
inline bool apply(const Cast &cast, unsigned picture, std::span<std::uint32_t> pixels) {
    if (picture>=end) return false;
    const auto &matte=cast.mattes[picture];
    // Only the already neutral plate is eligible. Refuse, before editing any
    // texel, if the expected black/gray lane instead contains chromatic art.
    const auto top=std::clamp(row(66,picture),0,int(height));
    const auto bottom=std::clamp(row(546,picture),0,int(height));
    for (int y=top;y<bottom;++y) for (unsigned i=0;i<w;++i) {
        const auto rgb=pixels[y*width+x+i]&0xffffffu;
        if (rgb!=(rgb&255)*0x010101u) return false;
    }
    for (unsigned i=0;i<matte.bits.size();++i) {
        auto b=unsigned(matte.bits[i]);
        const auto base=(matte.y+i/(w/8))*width+x+8*(i%(w/8));
        while (b) {
            pixels[base+std::countr_zero(b)] &= 0xff000000u;
            b &= b-1;
        }
    }
    const int origin=row(75,picture)-1;
    bool changed=!matte.bits.empty();
    for (int y=std::max(0,origin); y<std::min(int(height),origin+int(h)); ++y) {
        if (!cast.fade[y]) continue;
        for (unsigned i=0;i<w;++i) {
            const unsigned a=(cast.ink[(y-origin)*w+i]*cast.fade[y]+127)/255;
            if (a) {
                auto &dst=pixels[y*width+x+i];
                dst=blend(dst,255,a);
                changed=true;
            }
        }
    }
    return changed;
}
}

namespace ending94::vocal {
inline bool apply(const Track &track, const Cast &cast, unsigned picture, std::span<std::uint32_t> pixels) {
    if (picture<begin || picture>=stop) return false;
    const auto [top,bottom]=lane(picture);
    for (unsigned y=top;y<bottom;++y) for (unsigned i=0;i<w;++i) {
        const auto rgb=pixels[y*width+x+i]&0xffffffu;
        if (rgb!=(rgb&255)*0x010101u) return false;
    }
    const auto &m=track.mattes[picture-begin];
    for (unsigned i=0;i<m.bits.size();++i) {
        auto b=unsigned(m.bits[i]);
        const auto address=(m.y+i/(w/8))*width+x+8*(i%(w/8));
        while (b) {
            pixels[address+std::countr_zero(b)] &= 0xff000000u;
            b &= b-1;
        }
    }
    const int origin=row(635,picture)-1;
    for (int y=std::max(int(top),origin); y<std::min(int(bottom),origin+int(h)); ++y) {
        if (!cast.fade[y]) continue;
        for (unsigned i=0;i<w;++i) {
            const unsigned a=(track.ink[(y-origin)*w+i]*cast.fade[y]+127)/255;
            if (a) {
                auto &dst=pixels[y*width+x+i];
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
                  bool card_outline = false) try {
    if (movie.record != record || movie.rate != rate || picture >= movie.frames ||
        movie.width != width || movie.height != height || pixels.size() != width*height) return false;
    if (movie.cast) {
        if (card_outline) return false;
        // STAFF scans unmodified decoded source RGB; its owned lane is
        // disjoint from both earlier layers even during the vocal overlap.
        const bool staff=movie.staff && ending94::staff::apply(*movie.staff,*movie.cast,picture,pixels);
        const bool cast=ending94::apply(*movie.cast,picture,pixels);
        const bool vocal=movie.vocal && ending94::vocal::apply(*movie.vocal,*movie.cast,picture,pixels);
        return cast || vocal || staff;
    }
    if (!movie.patches.empty() && !movie.patches.front().opacity.empty()) {
        // Location-card outlines are not a ticker rendering option.
        if (card_outline && !movie.patches.front().origin.empty()) return false;
        std::vector<std::uint8_t> mask, light_mask;
        unsigned minx=width,miny=height,maxx=0,maxy=0;
        for (const auto &p : movie.patches) {
            if (p.first>picture) break;
            if (picture>=p.end || !p.opacity[picture-p.first]) continue;
            const auto at=placement(p,picture,width);
            if (at.begin==at.end) continue;
            const auto recovery=std::min(255u,4u*p.opacity[picture-p.first]);
            if (mask.empty()) mask.resize(pixels.size());
            if (!p.outline.empty() && light_mask.empty()) light_mask.resize(pixels.size());
            minx=std::min(minx,at.x); miny=std::min(miny,p.y);
            maxx=std::max(maxx,at.x+at.end-at.begin); maxy=std::max(maxy,p.y+p.h);
            for (unsigned y=0;y<p.h;++y) for (unsigned x=at.begin;x<at.end;++x) {
                const auto i=(p.y+y)*width+at.x+(x-at.begin);
                auto &m=mask[i];
                const auto source=p.la[(y*p.w+x)*2];
                // Max coverage is certified hard replacement. Lesser coverage
                // is confidence-weighted and ramps with the measured fade.
                const auto a=std::uint8_t(source==255 ? 255 : (source*recovery+127)/255);
                m=std::max(m,a);
                if (a && !p.outline.empty()) light_mask[i]=1;
            }
        }
        if (mask.empty()) return false;
        // In a crossfade mask both glyph fields before recovering either.
        for (unsigned y=miny;y<maxy;++y) for (unsigned x=minx;x<maxx;++x) {
            const auto i=y*width+x;
            if (!mask[i]) continue;
            if (!light_mask.empty() && light_mask[i]) recover_light(pixels,mask,width,height,x,y);
            else recover(pixels,mask,width,height,x,y);
        }
        for (const auto &p : movie.patches) {
            if (p.first>picture) break;
            if (picture>=p.end) continue;
            const unsigned opacity=p.opacity[picture-p.first];
            if (!opacity) continue;
            const auto at=placement(p,picture,width);
            for (unsigned y=0;y<p.h;++y) for (unsigned x=at.begin;x<at.end;++x) {
                const unsigned a=(p.la[(y*p.w+x)*2+1]*opacity+127)/255;
                auto &pixel=pixels[(p.y+y)*width+at.x+(x-at.begin)];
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
    }
    bool changed = false;
    for (const auto &p : movie.patches) {
        if (p.first > picture) break;
        if (picture >= p.end) continue;
        for (unsigned y = 0; y < p.h; ++y) for (unsigned x = 0; x < p.w; ++x) {
            const auto i = (y*p.w+x)*2;
            const unsigned gray = p.la[i], a = p.la[i+1];
            if (!a) continue;
            auto &pixel = pixels[(p.y+y)*width+p.x+x];
            const auto out = blend(pixel,gray,a);
            changed |= pixel != out;
            pixel = out;
        }
    }
    return changed;
} catch (const std::bad_alloc &) { return false; } // allocation precedes pixel edits

} // namespace ps2::renderer::at1_fmv::subtitles
