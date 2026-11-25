#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ps2::gs::at1_fmv::subtitles {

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
};
struct Movie {
    unsigned record, rate, frames, bytes, width, height;
    Hash sha;
    std::vector<Patch> patches;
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
    const bool ticker_wire = header.back() == '3';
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
    bool found_ticker = false;
    for (unsigned i = 0; i < count; ++i) {
        Movie m{};
        unsigned patches{};
        if (!get(m.record,m.rate,m.frames,m.bytes,m.width,m.height) || !get_array(m.sha) || !get(patches)) return {};
        const bool ticker = ticker_wire && (patches & 0x80000000u);
        if (ticker) {
            patches &= 0x7fffffffu;
            // Narrow layout for the subtitled retail completion cards. Merely
            // parsing a record does not admit its SFD or its runtime profile.
            if (m.record < 42 || m.record > 62 || m.rate != 30000 || m.frames != 480 ||
                m.width != 640 || m.height != 448 || patches > 2) return {};
            found_ticker = true;
        }
        if (m.record >= 104 || m.record == 92 || (i && result.back().record >= m.record) ||
            (m.rate != 24000 && m.rate != 30000) || !m.frames || m.frames > 100000 ||
            !m.bytes || m.bytes > 128u*1024u*1024u || !patches || patches > 256 ||
            !((m.width == 640 && m.height == 448) || (m.width == 320 && m.height == 224))) return {};
        m.patches.reserve(patches);
        for (unsigned j = 0; j < patches; ++j) {
            Patch p{};
            if (!get(p.first,p.end,p.x,p.y,p.w,p.h) || p.first >= p.end || p.end > m.frames ||
                p.x >= m.width || p.y >= m.height || !p.w || !p.h || p.w > m.width-p.x || p.h > m.height-p.y ||
                (ticker && (p.x != 0 || p.y < 352 || p.y+p.h > 386 || p.end-p.first < 2)) ||
                p.h > m.height/4 || p.w*p.h > m.width*m.height/8 ||
                (j && m.patches.back().first > p.first)) return {};
            const auto size = p.w*p.h*2u;
            if (size > input.size()) return {};
            p.la.assign(input.begin(),input.begin()+size);
            input = input.subspan(size);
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
        result.push_back(std::move(m));
    }
    if (!input.empty() || (ticker_wire && !found_ticker)) return {};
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

// Visible columns in sprite space. Check signed placement before either
// translating coordinates to the decoded lattice or reading sprite bytes.
struct Placement { unsigned x, begin, end; };
inline Placement placement(const Patch &p, unsigned picture, unsigned width) {
    const auto x = p.origin.empty() ? int(p.x) : int(p.origin[picture-p.first]);
    if (x <= -int(p.w) || x >= int(width)) return {0,0,0};
    const auto first = std::max(0,-x);
    return {unsigned(std::max(0,x)), unsigned(first), unsigned(std::min(int(p.w),int(width)-x))};
}

// Called only on the owned whole-frame material after the raw CT32 data has
// passed the ordered GIF and draw-state checks. Never touches the DMA bytes,
// GS alpha, or any texel outside raster coverage.
inline bool apply(const Movie &movie, unsigned record, unsigned picture, unsigned rate,
                  unsigned width, unsigned height, std::span<std::uint32_t> pixels,
                  bool card_outline = false) try {
    if (movie.record != record || movie.rate != rate || picture >= movie.frames ||
        movie.width != width || movie.height != height || pixels.size() != width*height) return false;
    if (!movie.patches.empty() && !movie.patches.front().opacity.empty()) {
        // Location-card outlines are not a ticker rendering option.
        if (card_outline && !movie.patches.front().origin.empty()) return false;
        std::vector<std::uint8_t> mask;
        unsigned minx=width,miny=height,maxx=0,maxy=0;
        for (const auto &p : movie.patches) {
            if (p.first>picture) break;
            if (picture>=p.end || !p.opacity[picture-p.first]) continue;
            const auto at=placement(p,picture,width);
            if (at.begin==at.end) continue;
            const auto recovery=std::min(255u,4u*p.opacity[picture-p.first]);
            if (mask.empty()) mask.resize(pixels.size());
            minx=std::min(minx,at.x); miny=std::min(miny,p.y);
            maxx=std::max(maxx,at.x+at.end-at.begin); maxy=std::max(maxy,p.y+p.h);
            for (unsigned y=0;y<p.h;++y) for (unsigned x=at.begin;x<at.end;++x) {
                auto &m=mask[(p.y+y)*width+at.x+(x-at.begin)];
                const auto source=p.la[(y*p.w+x)*2];
                // Max coverage is certified hard replacement. Lesser coverage
                // is confidence-weighted and ramps with the measured fade.
                const auto a=std::uint8_t(source==255 ? 255 : (source*recovery+127)/255);
                m=std::max(m,a);
            }
        }
        if (mask.empty()) return false;
        // In a crossfade mask both glyph fields before recovering either.
        for (unsigned y=miny;y<maxy;++y) for (unsigned x=minx;x<maxx;++x)
            if (mask[y*width+x]) recover(pixels,mask,width,height,x,y);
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

} // namespace ps2::gs::at1_fmv::subtitles
