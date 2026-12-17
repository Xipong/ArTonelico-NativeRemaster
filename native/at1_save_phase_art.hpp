#pragma once
// Opt-in RGB edits to exactly three SLPS-25604 Save/Load backgrounds, before
// the original 134304 macroblock pack/strip setup. No new draw or motion path.
#include "ps2/crc32.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ps2::at1_save_phase_art {
inline constexpr unsigned width=640, height=448, bytes=width*height*4;
inline constexpr unsigned x0=57,y0=350,x1=254,y1=384, cw=x1-x0,ch=y1-y0;
inline constexpr unsigned max_package=110000;
inline constexpr auto guard=std::array{0xb3071d486a079dddull,0xfd8f2f026f4fa3e9ull,0x9e568b40456f91f7ull};
// Hash all decoded RGB in native macroblock order; the package's layout
// field separately pins the crop's row-major projection. Ignore only alpha,
// which the original subsequent CT24 packer discards.
inline constexpr auto frame_guard=std::array{0xfe0ce442f7341464ull,0x1bbcfb63e2e93f16ull,0x37ce7debac9a71b9ull};
// V1 only accepts the flat SETIQ fingerprint. Never transplant
// these absolute RGB writes onto the reset-default retail IDEC output.
// A V2 record names *both* retail identities; the file does not choose
// arbitrary trusted digests or request alternate decoder behavior.
inline constexpr auto retail_guard=std::array{0x784daee9c7597f42ull,0x60479c9bbbbd8959ull,0x9ecbf63669da26b2ull};
inline constexpr auto retail_frame_guard=std::array{0x4b88b7c721427051ull,0x4b469a7c44bff51cull,0xcec80489ee16994eull};
struct Pixel { unsigned xy; std::array<std::uint8_t,3> rgb; };
struct Package { std::array<std::vector<Pixel>,3> phases; bool valid{},retail{}; };
inline constexpr std::uint32_t u16(const std::uint8_t *b) { return b[0]|(std::uint32_t{b[1]}<<8); }
inline constexpr std::uint32_t u32(const std::uint8_t *b) { return u16(b)|(u16(b+2)<<16); }
inline constexpr std::uint64_t u64(const std::uint8_t *b) { return u32(b)|(std::uint64_t{u32(b+4)}<<32); }
inline Package parse(std::span<const std::uint8_t> data) {
    if (data.size()<84 || data.size()>max_package ||
        u32(data.data()+data.size()-4)!=ps2::crc32(data.first(data.size()-4))) return {};
    const bool retail=std::memcmp(data.data(),"AT1SAVB2",8)==0;
    if (!retail && std::memcmp(data.data(),"AT1SAVB1",8)!=0) return {};
    const auto *p=data.data()+8, *end=data.data()+data.size()-4;
    if (u16(p)!=width || u16(p+2)!=height || u16(p+4)!=x0 || u16(p+6)!=y0 ||
        u16(p+8)!=x1 || u16(p+10)!=y1) return {};
    p+=12;
    Package out;
    out.retail=retail;
    const int record=retail?28:20;
    for (unsigned i=0;i<3;++i) {
        if (end-p<record || u32(p)!=6+i || u64(p+12)!=(retail ? retail_guard : guard)[i] ||
            (retail && u64(p+20)!=retail_frame_guard[i])) return {};
        const auto count=u32(p+4), n=u32(p+8);
        p+=record;
        if (!count || count>cw*ch || n!=count*5 || std::size_t(end-p)<n) return {};
        auto &dst=out.phases[i]; dst.reserve(count);
        for (unsigned j=0;j<count;++j,p+=5) {
            const auto xy=u16(p);
            if (xy>=cw*ch || (j && xy<=dst.back().xy)) return {};
            dst.push_back({xy, {p[2],p[3],p[4]}});
        }
    }
    if (end!=p) return {};
    out.valid=true;
    return out;
}
inline Package load(const std::string &path) {
    if (path.empty()) return {};
    if (auto *f=os::open(path,"rb")) {
        // The configured pack is allowed one bounded startup read. EOF is
        // checked by reading max+1, not via a race-prone file-size query.
        std::array<std::uint8_t,max_package+1> input{};
        const auto count=std::fread(input.data(),1,input.size(),f);
        const bool ok=std::feof(f) && !std::ferror(f);
        std::fclose(f);
        if (ok) return parse(std::span(input).first(count));
    }
    return {};
}
inline constexpr unsigned offset(unsigned x,unsigned y) {
    return ((y/16)*40+x/16)*1024 + ((y%16)*16+x%16)*4;
}
namespace detail {
// Only an admitted frame and parsed pixel list reach this commit. RGB edits
// are authored EE writes; alpha and unchanged pixels retain their ownership.
inline void commit_pixels(unsigned rgb,std::span<const Pixel> pixels) {
    for (const auto &p:pixels) {
        const auto address=rgb+offset(x0+p.xy%cw,y0+p.xy/cw);
        const auto *before=ram_access_range(address,p.rgb.size());
        if (!std::equal(p.rgb.begin(),p.rgb.end(),before))
            copy_to_ram(address,p.rgb.data(),p.rgb.size());
    }
}
}
inline std::uint64_t decoded_hash(std::span<const std::uint8_t,bytes> frame) {
    std::uint64_t hash=0xcbf29ce484222325ull;
    for (std::size_t at=0;at<frame.size();at+=4) {
        for (unsigned k=0;k<3;++k) hash=(hash^frame[at+k])*0x100000001b3ull;
    }
    return hash;
}
inline bool apply(unsigned rgb, unsigned selector, const Package &pack) {
    if (selector<6 || selector>8 || rgb>kRamSize-bytes || !pack.valid) return false;
    const std::span<const std::uint8_t,bytes> frame(ram_access_range(rgb,bytes),bytes);
    if (decoded_hash(frame)!=(pack.retail ? retail_frame_guard : frame_guard)[selector-6]) return false;
    std::uint64_t hash=0xcbf29ce484222325ull;
    for (unsigned y=y0;y<y1;++y) for (unsigned x=x0;x<x1;++x) {
        const auto at=offset(x,y);
        for (unsigned k=0;k<3;++k) hash=(hash^frame[at+k])*0x100000001b3ull;
    }
    if (hash!=(pack.retail ? retail_guard : guard)[selector-6]) return false;
    detail::commit_pixels(rgb,pack.phases[selector-6]);
    return true;
}
inline bool decoded_frame(unsigned rgb) {
    const auto read=[](unsigned address) {return u32(ram_access_range(address,4));};
    if(read(0xa7d628)!=width || read(0xa7d62c)!=height || read(0xa7d630)!=1) return false;
    constexpr unsigned frame_offset=0x6b640;
    const auto backing=read(0x58e058);
    return backing && backing<=kRamSize-frame_offset-bytes && rgb==backing+frame_offset;
}
inline bool draw_source(unsigned sp,unsigned rgb,const Package &pack) {
    if (!pack.valid || sp>kRamSize-132 || (sp&15u)) return false;
    const auto read=[](unsigned address) {return u32(ram_access_range(address,4));};
    // Authenticate the saved return chain before observing resource fields.
    // In particular, a different packer caller need not join any GPU readback.
    if(read(sp+80)!=0x134b98 || read(sp+104)!=0x134c94 || read(sp+128)!=0x30bfcc) return false;
    const auto selector=read(0xc3ee20);
    if(selector<6 || selector>8 || read(0xc3ee24)!=selector) return false;
    if(!decoded_frame(rgb))return false;
    // The full decoded image participates in the original RGB fingerprint.
    return apply(rgb,selector,pack);
}
// Installed only by a translated Help catalogue; stock and Save-only
// products keep the existing single retail decode seam and no UI dependency.
inline void (*illustrated_help)(unsigned rgb){};
inline void before_pack(const Cpu &c) {
    if (c.r[31].w[0]!=0x134248) return;
    static const auto pack=load(os::env("PS2_AT1_SAVE_BG_LOCALE"));
    if (pack.valid && draw_source(c.r[29].w[0],c.r[23].w[0],pack))return;
    if (illustrated_help) illustrated_help(c.r[23].w[0]);
}
}
