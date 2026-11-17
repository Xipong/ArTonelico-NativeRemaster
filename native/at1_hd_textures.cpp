#include "at1_hd_textures.hpp"
#include "replacement_stream.hpp"
#include "pcsx2_replacement_key.hpp"
#define XXH_INLINE_ALL
#include "at1_hd_xxhash.h"
#include <algorithm>
#include <charconv>
#include <bit>
static_assert(std::endian::native == std::endian::little, "native GS/BC payload stream requires little endian");
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace at1::hd {
namespace {
using ps2::gs::gpu::replacement::Region;
namespace stream = ps2::gs::gpu::replacement;
void require(bool yes, const char *what) { if (!yes) throw std::runtime_error(what); }
bool known_transfer_psm(std::uint32_t psm) {
    switch (psm) {
    case 0: case 1: case 2: case 10: case 0x13: case 0x14: case 0x1b:
    case 0x24: case 0x2c: case 0x30: case 0x31: case 0x32: case 0x3a: return true;
    default: return false;
    }
}
std::uint64_t number(std::string_view s, int base) {
    std::uint64_t n = 0;
    const auto r = std::from_chars(s.data(), s.data()+s.size(), n, base);
    require(!s.empty() && r.ec == std::errc{} && r.ptr == s.data()+s.size(), "invalid filename number");
    return n;
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    require(p + 4 <= b.size(), "truncated DDS");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
std::uint32_t rgb565(std::uint32_t v) {
    const auto r = (v>>11)&31u, g=(v>>5)&63u, b=v&31u;
    return ((r<<3)|(r>>2)) | (((g<<2)|(g>>4))<<8) | (((b<<3)|(b>>2))<<16);
}
std::uint32_t mix_rgb(std::uint32_t a, std::uint32_t b, unsigned wa, unsigned wb, unsigned d) {
    std::uint32_t c = 0;
    for (unsigned k=0;k<24;k+=8) c |= ((((a>>k)&255u)*wa+((b>>k)&255u)*wb)/d)<<k;
    return c;
}
}
std::string normalize_name(const std::string &name) {
    try {
        std::string n = name;
        for (char &c:n) if (c>='A' && c<='Z') c=char(c-'A'+'a');
        if (n.size()<5 || n.substr(n.size()-4)!=".dds") return {};
        n.resize(n.size()-4);
        if (n.starts_with("asset-")) {
            require(n.size()==70 && std::all_of(n.begin()+6,n.end(),[](char c){
                return (c>='0' && c<='9') || (c>='a' && c<='f');}),"invalid AssetId filename");
            return n;
        }
        std::vector<std::string> parts;
        std::size_t start=0;
        for (;;) { auto p=n.find('-',start); parts.push_back(n.substr(start,p-start)); if(p==n.npos)break; start=p+1; }
        require(parts.size()>=2 && parts.size()<=4 && parts.back().size()==8,"invalid name fields");
        artonelico::hd::ReplacementKey k;
        k.tex0_hash=number(parts[0],16); require(parts[0].size()<=16,"long hash");
        k.bits=std::uint32_t(number(parts.back(),16)) & ~(1u<<14);
        std::size_t i=1;
        if (artonelico::hd::ReplacementKey::has_palette(k.bits&63u)) {
            require(i<parts.size()-1 && parts[i].size()<=16,"missing palette");
            k.clut_hash=number(parts[i++],16);
        } else require((k.bits&63u)==0 || (k.bits&63u)==1 || (k.bits&63u)==2 || (k.bits&63u)==10 || ((k.bits&63u)>=48 && (k.bits&63u)<=58),"unsupported PSM");
        if (i<parts.size()-1) {
            auto r=parts[i++]; require(r.size()>1 && r[0]=='r',"invalid region"); r.erase(0,1);
            auto x=r.find('x');
            if (x!=r.npos) {
                const auto w=number(std::string_view(r).substr(0,x),10), h=number(std::string_view(r).substr(x+1),10);
                require(w<=65535 && h<=65535,"large region"); k.region_width=std::uint32_t(w); k.region_height=std::uint32_t(h);
            } else {
                require(r.size()<=16,"long region"); const auto v=number(r,16);
                const auto a=std::int16_t(v), b=std::int16_t(v>>16), c=std::int16_t(v>>32), d=std::int16_t(v>>48);
                require(b>=a && d>=c,"negative region"); k.region_width=unsigned(b-a); k.region_height=unsigned(d-c);
            }
            require(k.region_width || k.region_height,"empty region");
        }
        require(i==parts.size()-1,"extra fields");
        return k.lookup_name();
    } catch (const std::exception &) { return {}; }
}
namespace {
struct DdsLayout {
    std::uint32_t width=0, height=0, format=0;
    std::size_t offset=128, bytes=0;
};
// Both memory and file consumers admit the exact same envelope, including the
// declared mip chain. Only the base level is consumed by the current renderer.
DdsLayout dds_layout(std::span<const std::uint8_t> b,std::size_t file_bytes) {
    require(b.size()>=128 && u32(b,0)==0x20534444 && u32(b,4)==124 && u32(b,76)==32,"invalid DDS header");
    const auto flags=u32(b,8), h=u32(b,12), w=u32(b,16), mips=u32(b,28), caps=u32(b,108);
    require((flags&0x1007)==0x1007 && w && h && w<=8192 && h<=8192,"DDS dimensions/flags");
    // Legacy writers may add DDPF_ALPHAPIXELS to DDPF_FOURCC. It is an
    // alpha-presence hint, not a different encoding or premultiplication mode;
    // the BC payload still supplies the exact (raw GS) alpha. Reject other flags.
    require(u32(b,24)<=1 && u32(b,112)==0 && (caps&0x1000),"DDS must be single 2D");
    const bool compressed_flags=(u32(b,80)&~1u)==4;
    require(bool(flags&0x20000)==bool(mips) && mips<=unsigned(std::bit_width(std::max(w,h))),"DDS mip count");
    require(mips<=1 || (caps&0x400008)==0x400008,"DDS mip caps");
    DdsLayout layout; layout.width=w; layout.height=h;
    const auto fourcc=u32(b,84);
    if (compressed_flags && fourcc==0x31545844) layout.format=1;
    else if (compressed_flags && fourcc==0x33545844) layout.format=2;
    else if (compressed_flags && fourcc==0x35545844) layout.format=3;
    else if (compressed_flags && fourcc==0x30315844) {
        require(b.size()>=148 && u32(b,132)==3 && u32(b,136)==0 && u32(b,140)==1 && u32(b,144)<=1,"unsupported DX10 shape/alpha");
        const auto fmt=u32(b,128);
        // Explicit sRGB/premultiplied/typeless input is not silently converted.
        layout.format=fmt==71 ? 1 : fmt==74 ? 2 : fmt==77 ? 3 : fmt==28 ? 4 : fmt==87 ? 5 : 0; layout.offset=148;
    }
    else if (u32(b,80)==0x41 && fourcc==0 && u32(b,88)==32 &&
             u32(b,96)==0xff00 && u32(b,104)==0xff000000) {
        if (u32(b,92)==0xff && u32(b,100)==0xff0000) layout.format=4;
        else if (u32(b,92)==0xff0000 && u32(b,100)==0xff) layout.format=5;
    }
    require(layout.format!=0,"unsupported DDS compression/color space");
    const bool raw=layout.format>=4;
    // Only tightly packed, explicit 32-bit RGBA/BGRA UNORM. Do not guess row
    // padding, implicit alpha, typeless or sRGB interpretation.
    require(!raw || ((flags&8) && !(flags&0x80000) && u32(b,20)==w*4),"DDS raw row pitch");
    const auto stride=layout.format==1 ? 8u : 16u;
    std::size_t total=layout.offset;
    std::uint32_t mw=w,mh=h;
    for (std::uint32_t i=0;i<std::max(1u,mips);++i) {
        const auto n=raw ? std::size_t(mw)*mh*4 : std::size_t((mw+3)/4)*((mh+3)/4)*stride;
        if (!i) layout.bytes=n;
        require(i==0 || mw>1 || mh>1 || i+1==mips,"excess mip levels");
        total+=n; mw=std::max(1u,mw>>1); mh=std::max(1u,mh>>1);
    }
    require(total==file_bytes && (!(flags&0x80000) || u32(b,20)==layout.bytes),"DDS payload size");
    return layout;
}
}
Image parse_dds(std::span<const std::uint8_t> b) {
    const auto layout=dds_layout(b,b.size());
    Image im; im.width=layout.width; im.height=layout.height; im.format=layout.format;
    im.blocks.resize(layout.bytes/4);
    std::memcpy(im.blocks.data(),b.data()+layout.offset,layout.bytes);
    return im;
}
std::uint32_t decode_texel(const Image &im, std::uint32_t x, std::uint32_t y) {
    require(x<im.width && y<im.height && im.format>=1 && im.format<=5,"DDS texel bounds");
    if (im.format>=4) {
        const auto at=std::size_t(y)*im.width+x;
        require(at<im.blocks.size(),"DDS pixel bounds");
        const auto v=im.blocks[at];
        return im.format==4 ? v : (v&0xff00ff00u)|((v&255u)<<16)|((v>>16)&255u);
    }
    const auto words=im.format==1 ? 2u : 4u, p=(y&3u)*4+(x&3u);
    const auto at=((y/4)*((im.width+3)/4)+x/4)*words, c=at+(im.format==1?0u:2u);
    require(at+words<=im.blocks.size(),"DDS block bounds");
    const auto a=im.blocks[c]&65535, b=im.blocks[c]>>16, n=(im.blocks[c+1]>>(p*2))&3u;
    const auto ca=rgb565(a), cb=rgb565(b);
    std::uint32_t rgb=n==0?ca:n==1?cb:0, alpha=255;
    if (im.format==1 && a<=b) {
        if (n==2) rgb=mix_rgb(ca,cb,1,1,2);
        if (n==3) alpha=0;
    } else if (n>=2) rgb=mix_rgb(ca,cb,n==2?2:1,n==2?1:2,3);
    if (im.format==2) alpha=((im.blocks[at+p/8]>>((p%8)*4))&15u)*17u;
    if (im.format==3) {
        const auto a0=im.blocks[at]&255u,a1=(im.blocks[at]>>8)&255u;
        const std::uint64_t indices=(std::uint64_t(im.blocks[at+1])<<16)|(im.blocks[at]>>16);
        const auto ai=unsigned((indices>>(p*3))&7);
        alpha=ai==0?a0:ai==1?a1:0;
        if (ai>=2) alpha=a0>a1?((8-ai)*a0+(ai-1)*a1)/7:ai<6?((6-ai)*a0+(ai-1)*a1)/5:ai==6?0:255;
    }
    return rgb|(alpha<<24); // raw pack alpha, NOT 255->128 normalization
}

const char *override_layer_name(OverrideLayer layer) {
    switch (layer) {
    case OverrideLayer::user_hd: return "user-hd";
    case OverrideLayer::native_fix: return "native-fix";
    case OverrideLayer::localization: return "localization";
    default: return "unresolved";
    }
}
const OverrideSource *OverrideResolver::resolve(const std::string &key,const std::string &source_key) const {
    const auto it=paths_.find(key);
    const auto source=source_key.empty()?paths_.end():paths_.find(source_key);
    const auto *exact=it==paths_.end()?nullptr:&it->second;
    const auto *asset=source==paths_.end()?nullptr:&source->second;
    // Language/correction priority dominates naming style. Exact GS key wins
    // ties within a layer; a selected corrupt file still cannot fall through.
    return asset && (!exact || asset->layer>exact->layer)?asset:exact;
}
void OverrideResolver::configure(const std::string &root, const std::string &locale_root,
                                 const std::string &native_fixes_root) {
    paths_.clear(); counts_={}; source_keys_=false;
    // Publish the complete index only. A bad higher-priority root must never
    // leave a lower-priority language/artwork active after configure fails.
    std::unordered_map<std::string,OverrideSource> combined;
    Counts counts;
    auto index=[&](const std::string &value, OverrideLayer layer) {
        if (value.empty()) return std::size_t(0);
        auto p=std::filesystem::path(std::u8string(value.begin(),value.end()));
        require(p.is_absolute() && std::filesystem::is_directory(p) && !std::filesystem::is_symlink(p),
                layer==OverrideLayer::localization ? "PS2_AT1_TEXTURE_LOCALE_ROOT must be an absolute existing non-symlink DDS directory" :
                layer==OverrideLayer::native_fix ? "PS2_AT1_TEXTURE_FIXES_ROOT must be an absolute existing non-symlink DDS directory" :
                                                   "PS2_NATIVE_TEXTURES must be an absolute existing non-symlink directory");
        if (layer==OverrideLayer::user_hd && std::filesystem::is_directory(p/"replacements")) p/="replacements";
        require(!std::filesystem::is_symlink(p),"replacement root must not be a symlink");
        std::unordered_map<std::string,std::filesystem::path> lane;
        std::size_t files=0;
        for (const auto &e:std::filesystem::recursive_directory_iterator(p)) {
            require(++files<=100000 && !e.is_symlink(),"replacement root too large or contains symlinks");
            if (!e.is_regular_file()) continue;
            const auto n=e.path().filename().u8string();
            const auto key=normalize_name(std::string(n.begin(),n.end()));
            // Non-DDS provenance files are not replacements. No wildcard/TBP/name aliases.
            if (!key.empty()) require(lane.emplace(key,e.path()).second,"duplicate normalized replacement key within root");
        }
        require(!lane.empty(),layer==OverrideLayer::localization ? "PS2_AT1_TEXTURE_LOCALE_ROOT contains no supported DDS names" :
                             layer==OverrideLayer::native_fix ? "PS2_AT1_TEXTURE_FIXES_ROOT contains no supported DDS names" :
                                                                "PS2_NATIVE_TEXTURES contains no supported DDS names");
        for (const auto &[key,path]:lane) combined.insert_or_assign(key,OverrideSource{path,layer,key});
        return lane.size();
    };
    // Resolve by explicit policy, independent of directory traversal order.
    counts.user_hd=index(root,OverrideLayer::user_hd);
    counts.native_fix=index(native_fixes_root,OverrideLayer::native_fix);
    counts.localization=index(locale_root,OverrideLayer::localization);
    paths_=std::move(combined); counts_=counts;
    for (const auto &[key,path]:paths_) { (void)path; source_keys_|=key.starts_with("asset-"); }
}
void Consumer::configure(const std::string &root, const std::string &locale_root,
                         const std::string &native_fixes_root) {
    enabled_=false; ++generation_; overrides_={}; cache_.clear(); memo_.clear(); stats_={};
    memory_.clear(); valid_.clear(); known_words_.fill(0); known_bits_.fill(0); palettes_.clear();
    sources_.clear(); matches_.clear(); page_revisions_={};
    overrides_.configure(root,locale_root,native_fixes_root);
    if (!overrides_.indexed()) { if (source_catalog_) reset(); return; }
    enabled_=true; reset();
    const auto &n=overrides_.counts();
    std::fprintf(stderr,"[native-hd] indexed=%zu hd=%zu locale=%zu fixes=%zu budget=%zu bytes (no preload)\n",
                 overrides_.indexed(),n.user_hd,n.localization,n.native_fix,budget_);
}
void Consumer::reset() {
    matches_.clear();
    if (!enabled_ && !source_catalog_) return;
    memory_.assign(memory_words,0); valid_.assign(memory_words,0); known_words_.fill(0); known_bits_.fill(0); palettes_.assign(slots,{});
    ++revision_; memo_.clear(); sources_.clear(); page_revisions_={};
}
void Consumer::bind_sources(std::shared_ptr<const at1::resources::SourceCatalog> catalog) {
    if (source_catalog_==catalog) return;
    source_catalog_=std::move(catalog); matches_.clear();
    if (!source_catalog_ && !enabled_) { memory_.clear();valid_.clear();palettes_.clear();return; }
    if (!source_catalog_ || tracking()) return;
    try {
        // Commit the optional shadow only after every allocation succeeds.
        std::vector<std::uint32_t> memory(memory_words), valid(memory_words);
        std::vector<Palette> palettes(slots);
        memory_.swap(memory); valid_.swap(valid); palettes_.swap(palettes);
        known_words_.fill(0); known_bits_.fill(0); page_revisions_={};
        ++revision_;
    } catch (const std::bad_alloc &) { /* source_match remains unresolved */ }
}
void Consumer::touch_page(std::uint32_t page, std::uint32_t changed_bits) {
    auto &p=page_revisions_[page];
    if (changed_bits&0x00ffffffu) p[0]=revision_+1;
    if (changed_bits&0x0f000000u) p[1]=revision_+1;
    if (changed_bits&0xf0000000u) p[2]=revision_+1;
}
std::uint64_t Consumer::source_revision(std::uint32_t page, std::uint32_t mask) const {
    const auto &p=page_revisions_[page];
    return std::max({(mask&0x00ffffffu)?p[0]:0, (mask&0x0f000000u)?p[1]:0, (mask&0xf0000000u)?p[2]:0});
}
std::uint32_t Consumer::read(Location l, bool &ok) const {
    l.word&=memory_words-1;
    ok=ok && ((valid_[l.word]>>l.shift)&l.mask)==l.mask;
    return (memory_[l.word]>>l.shift)&l.mask;
}
void Consumer::upload(const std::uint32_t *r, std::span<const std::uint8_t> bytes) {
    if (!tracking() || !r[5]) return;
    // Unknown GS interpretations cannot establish asset evidence. Keep the real
    // transfer untouched; only abandon this optional shadow.
    if (source_catalog_ && !known_transfer_psm(r[2])) {
        invalidate(0,std::uint64_t(memory_words)*4); return;
    }
    const auto bpp=r[10]&255u;
    require(bpp && bpp<=32 && std::uint64_t(r[9])+std::uint64_t(r[7])*bpp<=bytes.size()*8,"HD upload input bounds");
    bool changed=false;
    for (std::uint32_t i=0;i<r[7];++i) {
        const auto bit=std::uint64_t(r[9])+std::uint64_t(i)*bpp;
        std::uint32_t value=0;
        for (unsigned k=0;k<bpp;++k) value|=((bytes[std::size_t((bit+k)/8)]>>((bit+k)%8))&1u)<<k;
        const auto p=r[6]+i;
        auto l=locate_(r[2],r[0],r[1],(r[3]+p%r[5])&2047u,(r[4]+p/r[5])&2047u);
        l.word&=memory_words-1; const auto mask=l.mask<<l.shift, v=(value&l.mask)<<l.shift;
        const auto delta=((memory_[l.word]^v)|~valid_[l.word])&mask;
        if (delta) { touch_page(l.word/page_words,delta); changed=true; }
        if (!valid_[l.word] && mask) ++known_words_[l.word/page_words];
        known_bits_[l.word/page_words]|=mask;
        memory_[l.word]=(memory_[l.word]&~mask)|v; valid_[l.word]|=mask;
    }
    if (changed) ++revision_;
}
void Consumer::invalidate(std::uint64_t lo, std::uint64_t hi, std::uint32_t mask) {
    if (!tracking() || hi<=lo || !mask) return;
    // Ranges conservatively cover words/pages; only possibly written bitplanes
    // lose validity. Skip already-unknown pages and keep full-word clears fast.
    // Divide before rounding so hi==UINT64_MAX cannot overflow into an empty range.
    const auto first=lo/4, end=hi/4+(hi%4!=0);
    auto left=std::min<std::uint64_t>(end-first,memory_words);
    auto at=std::uint32_t(first&(memory_words-1));
    bool changed=false;
    while (left) {
        const auto offset=at%page_words;
        const auto count=std::uint32_t(std::min<std::uint64_t>(left,page_words-offset));
        auto &known=known_words_[at/page_words];
        auto &bits=known_bits_[at/page_words];
        if (known && (bits&mask)) {
            if (mask==~0u && !offset && count==page_words) {
                std::fill_n(valid_.begin()+at,page_words,0u);
                touch_page(at/page_words,~0u);
                known=0; bits=0; changed=true;
            } else {
                std::uint32_t remaining=0;
                for (auto w=at;w<at+count;++w) {
                    if (const auto removed=valid_[w]&mask) {
                        touch_page(at/page_words,removed);
                        valid_[w]&=~mask;
                        if (!valid_[w]) --known;
                        changed=true;
                    }
                    remaining|=valid_[w];
                }
                if (!offset && count==page_words) bits=remaining;
                else if (!known) bits=0; // otherwise retain a safe overestimate
            }
        }
        left-=count; at=(at+count)&(memory_words-1);
    }
    if (changed) ++revision_;
}
void Consumer::local_copy(const std::uint32_t *from, const std::uint32_t *to) {
    if (!tracking() || !from[5] || !from[6]) return;
    if (source_catalog_ && (!known_transfer_psm(from[2]) || !known_transfer_psm(to[2]))) {
        invalidate(0,std::uint64_t(memory_words)*4); return;
    }
    // The native scratch buffer holds 2 Mi logical words (copy + two fields).
    // Read the whole source snapshot first, including overlap and TRXPOS DIR.
    const auto count=std::min<std::uint64_t>(std::uint64_t(from[5])*from[6],2u<<20);
    struct Pixel { std::uint32_t value; bool valid; };
    std::vector<Pixel> pixels(static_cast<std::size_t>(count));
    for (std::size_t i=0;i<count;++i) {
        bool ok=true; const auto l=locate_(from[2],from[0],from[1],(from[3]+unsigned(i%from[5]))&2047u,(from[4]+unsigned(i/from[5]))&2047u);
        pixels[i]={read(l,ok),ok};
    }
    bool changed=false;
    for (std::uint64_t i=0;i<std::uint64_t(to[5])*to[6];++i) {
        const auto x=unsigned(i%to[5]), y=unsigned(i/to[5]);
        const auto sx=(to[7]&1u)?to[5]-1-x:x, sy=(to[7]&2u)?to[6]-1-y:y;
        const auto at=std::uint64_t(sy)*to[5]+sx;
        if (at>=count) continue; // native copy_write also skips outside scratch
        const auto p=pixels[std::size_t(at)];
        auto l=locate_(to[2],to[0],to[1],(to[3]+x)&2047u,(to[4]+y)&2047u); l.word&=memory_words-1;
        const auto mask=l.mask<<l.shift,v=(p.value&l.mask)<<l.shift,valid=p.valid?mask:0u;
        const auto delta=((memory_[l.word]^v)|(valid_[l.word]^valid))&mask;
        if (delta) { touch_page(l.word/page_words,delta); changed=true; }
        const auto next_valid=(valid_[l.word]&~mask)|valid;
        auto &known=known_words_[l.word/page_words];
        if (!valid_[l.word] && next_valid) ++known;
        else if (valid_[l.word] && !next_valid) --known;
        auto &bits=known_bits_[l.word/page_words];
        if (!known) bits=0;
        else bits|=next_valid;
        memory_[l.word]=(memory_[l.word]&~mask)|v; valid_[l.word]=next_valid;
    }
    if (changed) ++revision_;
}
void Consumer::palette_load(const std::uint32_t *r) {
    if (!tracking()) return;
    if (source_catalog_ && r[3]!=0 && r[3]!=1 && r[3]!=2 && r[3]!=10) {
        palettes_[r[1]%slots]={}; ++revision_; return;
    }
    auto next=palettes_[r[0]%slots];
    const auto count=r[6]?256u:16u, start=r[4]?(r[5]*16u)&511u:r[6]?0u:(r[5]&15u)*16u;
    for (unsigned k=0;k<count;++k) {
        auto x=k&7u,y=k>>3;
        if (r[4]) x=r[8]*16+k,y=r[9];
        else if (r[6]) { const auto j=(k&~24u)|((k&8u)<<1)|((k&16u)>>1); x=j&15; y=j>>4; }
        const auto l=locate_(r[3],r[2],r[4]?r[7]:1u,x,y); bool ok=true;
        const auto j=(start+k)&511u; next.value[j]=read(l,ok); next.valid[j]=ok?1u:0u;
    }
    palettes_[r[1]%slots]=next; ++revision_;
}
std::size_t Consumer::RequestHash::operator()(const Request &r) const noexcept {
    // Hash named fields only: Request has padding, which is not part of its
    // identity. Equality still compares every field after a hash collision.
    const std::array<std::uint64_t,4> fields{
        r.tex0,r.texa,r.clamp,std::uint64_t(r.slot)|(std::uint64_t(r.mipmapped)<<32)};
    return static_cast<std::size_t>(XXH3_64bits(fields.data(),sizeof(fields)));
}
std::size_t Consumer::SourceHash::operator()(const SourceKey &s) const noexcept {
    const std::array<std::uint64_t,3> fields{s.layout,
        std::uint64_t(s.x)|(std::uint64_t(s.y)<<32),
        std::uint64_t(s.width)|(std::uint64_t(s.height)<<32)};
    return static_cast<std::size_t>(XXH3_64bits(fields.data(),sizeof(fields)));
}
std::string Consumer::hash(const Request &r) {
    const auto psm=std::uint32_t((r.tex0>>20)&63), tw=std::uint32_t((r.tex0>>26)&15), th=std::uint32_t((r.tex0>>30)&15);
    const auto count=stream::palette_entries(psm), cpsm=std::uint32_t((r.tex0>>51)&15);
    if ((!count && psm!=0) || tw>10 || th>10 || r.mipmapped ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10)) { ++stats_.unsupported; return {}; }
    const auto region=stream::source_region(r.tex0,r.clamp);
    const auto bp=std::uint32_t(r.tex0&16383), bw=std::uint32_t((r.tex0>>14)&63);
    // Only physical layout and the CURRENT source region own this digest.
    // Bind actual stream callback pages once, not an approximate page formula:
    // raw T4/T8 blocks consume all 64 words; CT32 regions use the pinned byte offset.
    const SourceKey source_desc{r.tex0&((1ull<<34)-1),
        region.x,region.y,region.width,region.height};
    auto found=sources_.find(source_desc);
    if (found==sources_.end()) {
        if (sources_.size()>=2048) sources_.clear();
        found=sources_.emplace(source_desc,SourceMemo{}).first;
    }
    auto &source=found->second;
    const auto mask=psm==0x1b?0xff000000u:psm==0x24?0x0f000000u:psm==0x2c?0xf0000000u:~0u;
    bool reusable=!source.pages.empty();
    for (const auto &p:source.pages)
        if (p.revision!=source_revision(p.page,mask)) { reusable=false; break; }
    bool ok=true;
    if (!reusable) {
        const bool bind=source.pages.empty();
        std::array<bool,memory_words/page_words> used{};
        XXH3_state_t tex; XXH3_64bits_reset(&tex);
        // Unwind only this hash's callbacks on unknown bits. Neither publish a
        // prefix nor swallow unrelated locator exceptions. Failed hashes never
        // refresh dependency stamps or certify an old digest as current.
        struct IncoherentSource {};
        stream::Result res;
        try {
            const auto pixel=[&](auto x,auto y){
                const auto l=locate_(psm,bp,bw,x,y);
                if (bind) used[(l.word&(memory_words-1))/page_words]=true;
                const auto value=read(l,ok);
                if (!ok) throw IncoherentSource{};
                return value;
            };
            const auto block=[&](auto x,auto y){
                const auto block=locate_(psm,bp,bw,x,y).word&~63u;
                if (bind) used[block/page_words]=true;
                for (unsigned i=0;i<64;++i)
                    if (valid_[block+i]!=0xffffffffu) throw IncoherentSource{};
                return std::span<const std::uint8_t,256>(reinterpret_cast<const std::uint8_t *>(memory_.data()+block),256);
            };
            const auto update=[&](auto b){ XXH3_64bits_update(&tex,b.data(),b.size()); };
            res=count ? stream::stream_indexed_level(psm,tw,th,region,pixel,block,update) :
                        stream::stream_color32_level(tw,th,region,pixel,block,update);
        } catch (const IncoherentSource &) { ++stats_.incoherent; return {}; }
        if (res!=stream::Result::ok) { ++stats_.unsupported; return {}; }
        if (bind) {
            std::vector<SourcePage> pages;
            pages.reserve(std::count(used.begin(),used.end(),true));
            for (std::uint32_t page=0;page<used.size();++page)
                if (used[page]) pages.push_back({page,source_revision(page,mask)});
            source.pages=std::move(pages); // publish only a complete binding
        } else {
            for (auto &p:source.pages) p.revision=source_revision(p.page,mask);
        }
        source.digest=XXH3_64bits_digest(&tex);
    }
    const auto texture_hash=source.digest;
    if (!count) {
        return artonelico::hd::ReplacementKey::from_compatible_hashes(texture_hash,0,r.tex0,r.texa,region.width,region.height).lookup_name();
    }
    std::array<std::uint32_t,256> pal{};
    const auto csa=std::uint32_t((r.tex0>>56)&31), ta0=std::uint32_t(r.texa&255),ta1=std::uint32_t((r.texa>>32)&255);
    const auto &slot=palettes_[r.slot%slots];
    for (unsigned i=0;i<count;++i) {
        const auto j=count==256?i:((csa&15)*16+i)&511u; ok=ok && slot.valid[j]; auto v=slot.value[j];
        if (cpsm==2 || cpsm==10) {
            const auto a=(v&0x8000)?ta1:((r.texa&0x8000) && !(v&0x7fff))?0:ta0;
            v=((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
        }
        pal[i]=v;
    }
    if (!ok) { ++stats_.incoherent; return {}; }
    XXH3_state_t palette; XXH3_64bits_reset(&palette);
    stream::stream_palette(psm,std::span<const std::uint32_t>(pal.data(),count),[&](auto b){XXH3_64bits_update(&palette,b.data(),b.size());});
    return artonelico::hd::ReplacementKey::from_compatible_hashes(texture_hash,XXH3_64bits_digest(&palette),r.tex0,r.texa,region.width,region.height).lookup_name();
}
std::shared_ptr<const Image> Consumer::lookup(const Request &r,std::string *computed_key) {
    if (computed_key) computed_key->clear();
    if (!enabled_) return {};
    ++stats_.lookup;
    auto found=memo_.find(r);
    if (found==memo_.end()) {
        // The bound limits insertions, not reuse: a full cache must keep an
        // existing hot descriptor until a genuinely new request needs space.
        if (memo_.size()>=2048) memo_.clear();
        found=memo_.emplace(r,Memo{}).first;
    }
    auto &m=found->second;
    if (m.revision!=revision_) { m.key=hash(r); m.revision=revision_; }
    if (computed_key) *computed_key=m.key;
    std::string source_key;
    if (overrides_.source_keys()) try {
        const auto source=source_match(r);
        if (source.status==SourceMatch::Status::unique_package_content)
            source_key="asset-"+source.asset->asset_id.substr(4);
    } catch (const std::bad_alloc &) {
        ++stats_.cache_pressure; ++stats_.reject; return {};
    }
    // The legacy GS key and exact source evidence are independent selectors.
    // In particular CT16/CT24 have no admitted PCSX2 hash implementation here;
    // do not invent a CT32 alias or block their proven source-named replacement.
    if (m.key.empty() && source_key.empty()) { ++stats_.reject; return {}; }
    const auto *file=overrides_.resolve(m.key,source_key); if (!file) return {};
    const auto &cache_key=file->key;
    ++stats_.hit;
    auto it=cache_.find(cache_key);
    if (it!=cache_.end() && it->second.waiting_for_bytes) {
        if (!can_fit(it->second.waiting_for_bytes)) {
            ++stats_.cache_pressure; ++stats_.reject;
            return {}; // no repeated disk read/decode while the same pins block admission
        }
        cache_.erase(it); it=cache_.end();
    }
    if (it==cache_.end()) {
        try {
            // Allocate the node/key/buckets before intake can evict residents
            // or account a new image. Null Cached entries are already supported
            // refusal states: can_fit and eviction ignore their absent payload.
            it=cache_.try_emplace(cache_key).first;
            auto &c=it->second;
            std::ifstream f(file->path,std::ios::binary|std::ios::ate); require(bool(f),"cannot open DDS");
            const auto end=f.tellg();
            require(end>=0 && end<=std::streamoff(128u<<20),"DDS file exceeds bounded intake");
            const auto size=static_cast<std::size_t>(end);
            require(size>=128,"invalid DDS header");
            f.seekg(0);
            const auto read_bytes=[&](void *destination,std::size_t n) {
                f.read(static_cast<char *>(destination),std::streamsize(n));
                stats_.dds_read_bytes+=static_cast<std::uint64_t>(f.gcount());
                require(bool(f),"cannot read DDS");
            };
            std::array<std::uint8_t,148> header{};
            read_bytes(header.data(),128);
            const auto header_size=u32(header,84)==0x30315844?148u:128u;
            if (header_size>128) read_bytes(header.data()+128,header_size-128);
            const auto layout=dds_layout(std::span(header).first(header_size),size);
            const auto n=layout.bytes;
            if (n>budget_) {
                ++stats_.over_budget; ++stats_.reject;
                if (stats_.over_budget<=8) std::fprintf(stderr,"[native-hd] budget refusal key=%s bytes=%zu budget=%zu\n",cache_key.c_str(),n,budget_);
            } else if (!can_fit(n)) {
                c.waiting_for_bytes=n; ++stats_.cache_pressure; ++stats_.reject;
            } else {
                // Admit only after header/budget checks. Read straight into the
                // retained base level: the renderer never consumes file mips,
                // and a second whole-file allocation serves no consumer.
                auto im=std::make_shared<Image>();
                im->width=layout.width; im->height=layout.height; im->format=layout.format;
                im->blocks.resize(n/4); im->key=cache_key; im->source=*file;
                read_bytes(im->blocks.data(),n);
                // The initial extent came from this opened file, not a separate
                // path stat. Detect truncation/growth of the discarded tail too.
                f.seekg(0,std::ios::end);
                require(bool(f) && f.tellg()==end,"DDS extent changed during read");
                while (stats_.cachebytes>budget_-n) {
                    auto victim=cache_.end();
                    for (auto v=cache_.begin();v!=cache_.end();++v)
                        if (v->second.image && v->second.image.use_count()==1 && (victim==cache_.end() || v->second.used<victim->second.used)) victim=v;
                    require(victim!=cache_.end(),"HD cache ownership changed during admission");
                    stats_.cachebytes-=victim->second.image->blocks.size()*4; cache_.erase(victim); ++stats_.evict;
                }
                stats_.cachebytes+=n; c.image=std::move(im); ++stats_.load;
                if (stats_.load<=16) std::fprintf(stderr,"[native-hd] load key=%s size=%ux%u format=%s layer=%s\n",cache_key.c_str(),c.image->width,c.image->height,(c.image->format==1 ? "BC1" : c.image->format==2 ? "BC2" : c.image->format==3 ? "BC3" : c.image->format==4 ? "RGBA8" : "BGRA8"),override_layer_name(c.image->source.layer));
            }
        } catch (const std::bad_alloc &) {
            // Resource pressure is not evidence that these bytes are corrupt.
            // Do not leave a permanent refusal after transient metadata/payload
            // allocation failure. All throwing allocations precede eviction.
            if (it!=cache_.end()) cache_.erase(it);
            ++stats_.cache_pressure; ++stats_.reject; return {};
        } catch (const std::exception &e) {
            ++stats_.bad_dds; ++stats_.reject;
            if (stats_.bad_dds<=8) std::fprintf(stderr,"[native-hd] reject key=%s layer=%s: %s\n",cache_key.c_str(),override_layer_name(file->layer),e.what());
        }
    }
    it->second.used=++clock_; return it->second.image;
}
SourceMatch Consumer::source_match(const Request &r) {
    if (!tracking() || !source_catalog_ || r.mipmapped) return {};
    const auto psm=std::uint32_t((r.tex0>>20)&63), tw=std::uint32_t((r.tex0>>26)&15), th=std::uint32_t((r.tex0>>30)&15);
    const bool four=psm==0x14 || psm==0x24 || psm==0x2c;
    const bool eight=psm==0x13 || psm==0x1b;
    const bool color16=psm==2 || psm==10;
    if ((!four && !eight && !color16 && psm!=0 && psm!=1) || tw>10 || th>10) return {};
    if ((four || eight) && ((r.tex0>>51)&31)) return {}; // CT32 CSM1 only
    const auto region=stream::source_region(r.tex0,r.clamp);
    if (region.x || region.y || region.width || region.height) return {}; // no inferred crop
    auto it=matches_.find(r);
    if (it!=matches_.end() && it->second.revision==revision_) return it->second.match;
    SourceMatch result;
    const auto width=1u<<tw, height=1u<<th, bits=four?4u:eight?8u:color16?16u:psm==1?24u:32u;
    const auto bp=std::uint32_t(r.tex0&16383), bw=std::uint32_t((r.tex0>>14)&63);
    // Compare all logical image bits and the latched (not current VRAM) CLUT.
    // A hash/key can shortlist candidates, but never establishes this evidence.
    for (const auto &asset:source_catalog_->assets) {
        const auto b=std::span<const std::uint8_t>(asset.tim2);
        if (asset.asset_id.empty() || b.size()<16 || std::memcmp(b.data(),"TIM2",4) ||
            (b[4]!=3 && b[4]!=4) || b[5]>1) continue;
        const auto short_at=[&](std::size_t p) { return std::uint32_t(b[p])|(std::uint32_t(b[p+1])<<8); };
        const auto alignment=b[5]?128u:16u;
        std::size_t cursor=alignment;
        const auto pictures=short_at(6);
        if (pictures!=1 || pictures>(b.size()-16)/48) continue; // no multi-picture aliases
        for (std::uint32_t picture=0;picture<pictures;++picture) {
            if (cursor>b.size() || b.size()-cursor<48) break;
            const auto total=u32(b,cursor), clut=u32(b,cursor+4), image=u32(b,cursor+8);
            const auto header=short_at(cursor+12), colors=short_at(cursor+14);
            if (header<48 || total>b.size()-cursor || total!=std::uint64_t(header)+image+clut) break;
            const auto next=(cursor+total+alignment-1)/alignment*alignment;
            const auto tex0=std::uint64_t(u32(b,cursor+24))|(std::uint64_t(u32(b,cursor+28))<<32);
            const auto original_psm=std::uint32_t((tex0>>20)&63);
            const bool layout=four?original_psm==0x14:eight?original_psm==0x13:
                color16?(original_psm==2 || original_psm==10):original_psm==psm;
            const auto count=four?16u:eight?256u:0u;
            const bool supported=b[cursor+16]==0 && b[cursor+17]==1 &&
                b[cursor+19]==(four?4u:eight?5u:color16?1u:psm==1?2u:3u) &&
                short_at(cursor+20)==width && short_at(cursor+22)==height &&
                layout && ((tex0>>26)&15)==tw && ((tex0>>30)&15)==th &&
                image==std::uint64_t(width)*height*bits/8 &&
                (count ? b[cursor+18]==3 && colors==count && clut==count*4 &&
                         ((tex0>>51)&0x3ff)==0 : !clut && !colors);
            bool same=supported;
            for (std::uint32_t y=0;same && y<height;++y) for (std::uint32_t x=0;same && x<width;++x) {
                const auto pixel=y*width+x;
                const auto at=cursor+header+std::size_t(pixel)*bits/8;
                // Compare native logical bits, not palette-expanded RGBA or
                // TEXA-dependent display colours. CT24 never owns high8 VRAM.
                std::uint32_t expected=four?(b[at]>>((pixel&1)*4))&15u:0u;
                if (!four) for (unsigned k=0;k<bits/8;++k) expected|=std::uint32_t(b[at+k])<<(k*8);
                bool known=true;
                same=read(locate_(psm,bp,bw,x,y),known)==expected && known;
            }
            const auto csa=std::uint32_t((r.tex0>>56)&15);
            const auto &palette=palettes_[r.slot%slots];
            for (std::uint32_t k=0;same && k<count;++k) {
                const auto logical=four?csa*16+k:k;
                const auto stored=eight?(k&~24u)|((k&8u)<<1)|((k&16u)>>1):k;
                same=palette.valid[logical] && palette.value[logical]==u32(b,cursor+header+image+stored*4);
            }
            if (same) {
                if (result.status!=SourceMatch::Status::unresolved) {
                    result={SourceMatch::Status::ambiguous,nullptr,0}; break;
                }
                result={SourceMatch::Status::unique_package_content,&asset,picture};
            }
            cursor=next;
        }
    }
    try {
        if (matches_.size()>=2048) matches_.clear();
        matches_.insert_or_assign(r,MatchMemo{revision_,result});
    } catch (const std::bad_alloc &) {} // diagnostic memo is never a draw requirement
    return result;
}
bool Consumer::can_fit(std::size_t bytes) const {
    if (bytes>budget_) return false;
    if (stats_.cachebytes<=budget_-bytes) return true;
    auto pinned=stats_.cachebytes;
    for (const auto &[key,c]:cache_) {
        (void)key;
        if (c.image && c.image.use_count()==1) pinned-=c.image->blocks.size()*4;
    }
    return pinned<=budget_-bytes;
}
void Consumer::report() const {
    if (!enabled_) return;
    const auto &s=stats_;
    std::fprintf(stderr,"[native-hd] lookup=%llu hit=%llu load=%llu draw=%llu reject=%llu cachebytes=%zu incoherent=%llu unsupported=%llu bad_dds=%llu evict=%llu cache_pressure=%llu over_budget=%llu dds_read_bytes=%llu\n",
        (unsigned long long)s.lookup,(unsigned long long)s.hit,(unsigned long long)s.load,(unsigned long long)s.draw,(unsigned long long)s.reject,s.cachebytes,
        (unsigned long long)s.incoherent,(unsigned long long)s.unsupported,(unsigned long long)s.bad_dds,(unsigned long long)s.evict,
        (unsigned long long)s.cache_pressure,(unsigned long long)s.over_budget,(unsigned long long)s.dds_read_bytes);
}
} // namespace at1::hd
