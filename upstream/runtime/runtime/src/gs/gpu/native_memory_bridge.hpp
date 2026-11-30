#pragma once

#include "native_parameter_arena.hpp"
#include "native_texture_versions.hpp"
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_set>
#include <vector>

namespace ps2::gs::gpu::hw::native_memory {

// The native attachments are authoritative. This adapter exists only at the
// source-memory ABI: DMA/local transfers, palette acquisition and CPU reads.
// It does not rasterize, blend, test depth, or maintain a second picture.
struct Layout {
    std::uint32_t fbp{}, fbw{}, fpsm{}, zbp{}, zpsm{};
    std::uint32_t logical_w{}, logical_h{}, width{}, height{}, scale{1};
    std::uint32_t x_projection{}; // legacy 0=classic, 1=16:9; otherwise f32 bits
    bool color{}, depth{};
    std::uint32_t first_byte{}, last_byte{};
    bool partial{};
    bool valid() const noexcept {
        return fbw && logical_w && logical_h && width && height && scale &&
            logical_w <= 2048 && logical_h <= 2048 &&
            (fpsm == 0 || fpsm == 1 || fpsm == 2 || fpsm == 0x0a ||
             fpsm == 0x30 || fpsm == 0x31 || fpsm == 0x32 || fpsm == 0x3a);
    }
    auto key() const noexcept { return std::array{fbp,fbw,fpsm,zbp,zpsm}; }
};

struct ImportRect {
    std::uint32_t x{}, y{}, width{}, height{};
};

// Exact source bits changed by one ordered DMA/local-transfer batch. A page
// directory keeps small edits small, while a whole-frame tile producer shares
// one coverage buffer and one import per native target. Each directory word
// is zero, a payload offset, or an inline mask for a uniform page. Offsets
// are at most 512 + 511*2048, smaller than every uniform transfer-format mask.
class Coverage {
    static constexpr std::uint32_t inline_mask_min=0x00800000u;
    std::vector<std::uint32_t> words_=std::vector<std::uint32_t>(512,0);
    mutable At1HalBuffer buffer_{};
    std::bitset<512> pages_;
    bool partial_words_{}; // conservative across overlapping writes

    std::uint32_t *page_words(unsigned page) {
        const auto old=words_[page];
        if(!old || old>=inline_mask_min) {
            const auto offset=static_cast<std::uint32_t>(words_.size());
            words_.resize(words_.size()+2048,old);
            words_[page]=offset;
            pages_.set(page);
        }
        return words_.data()+words_[page];
    }
    void mark_word(unsigned word,std::uint32_t bits) {
        const auto page=(word>>11)&511u;
        const auto entry=words_[page];
        // Existing sparse pages are the hot path for a fragmented upload.
        if(entry-512u<inline_mask_min-512u) words_[entry+(word&2047u)]|=bits;
        else if(bits&~entry) page_words(page)[word&2047u]|=bits;
    }
    void cover_page(unsigned page,std::uint32_t bits) {
        const auto entry=words_[page];
        if(bits>=inline_mask_min && (!entry || entry>=inline_mask_min)) {
            words_[page]=entry|bits;
            pages_.set(page);
            return;
        }
        auto *dst=page_words(page);
        if(bits==~0u) std::fill_n(dst,2048,bits);
        else for(unsigned i=0;i<2048;++i) dst[i]|=bits;
    }
    void discard_buffer() {
        if(buffer_) {at1HalBufferRelease(buffer_);buffer_=nullptr;}
    }
public:
    Coverage()=default;
    Coverage(const Coverage &)=delete;
    Coverage &operator=(const Coverage &)=delete;
    ~Coverage() {if(buffer_) at1HalBufferRelease(buffer_);}
    bool empty() const noexcept {return pages_.none();}
    const std::bitset<512> &pages() const noexcept {return pages_;}
    bool partial_words() const noexcept {return partial_words_;}
    bool page(unsigned page) const noexcept {return page<512 && pages_[page];}
    std::uint64_t bytes() const { return words_.size()*sizeof(std::uint32_t); }
    bool covers(const std::bitset<512> &pages,std::uint32_t bits) const {
        if ((pages & ~pages_).any()) return false;
        bool covered=true;
        texture_import::visit_page_blocks(pages,[&](unsigned block,std::uint64_t selected) {
            while (selected && covered) {
                const auto entry=words_[block*64+std::countr_zero(selected)];
                // Only an inline whole-page mask proves all contributing
                // bits gone. Never scan a sparse page on a texture lookup.
                covered=entry>=inline_mask_min && (entry&bits)==bits;
                selected&=selected-1;
            }
        },std::make_index_sequence<8>{});
        return covered;
    }
    bool merge(const Coverage &other,const std::bitset<512> &pages) {
        if(&other==this) return false;
        bool added=false;
        partial_words_|=other.partial_words_;
        const auto shared=pages & other.pages_;
        for(unsigned page=0;page<512;++page) if(shared[page]) {
            const auto entry=other.words_[page];
            const auto current=words_[page];
            if(current==~0u) continue;
            if(entry==~0u) {
                // A whole-page write supersedes even a fragmented exclusion.
                // Keep the proof inline instead of walking 2048 stale words.
                discard_buffer();words_[page]=~0u;pages_.set(page);added=true;
                continue;
            }
            if(!current || current>=inline_mask_min) {
                if(entry>=inline_mask_min) {
                    if(entry&~current) {discard_buffer();cover_page(page,entry);added=true;}
                    continue;
                }
                const auto *src=other.words_.data()+entry;
                // An existing uniform exclusion need not become an 8 KiB
                // payload when a narrower repeated write changes no bits.
                if(current && std::none_of(src,src+2048,[current](auto mask) {return (mask&~current)!=0;})) continue;
                discard_buffer(); // invalidate before an allocating mutation
                auto *dst=page_words(page);
                for(unsigned i=0;i<2048;++i) dst[i]|=src[i];
                added=true;
            } else {
                auto *dst=words_.data()+current;
                const auto *src=entry<inline_mask_min ? other.words_.data()+entry : nullptr;
                std::uint32_t changed=0;
                for(unsigned i=0;i<2048;++i) {
                    const auto mask=src ? src[i] : entry;
                    changed|=mask&~dst[i];
                    dst[i]|=mask;
                }
                // A previous encoded draw owns its old bound copy. Retain
                // its immutable GPU buffer if the exclusion did not change.
                if(changed) {discard_buffer();added=true;}
            }
        }
        return added;
    }
    void mark(std::uint32_t word,std::uint32_t bits) {
        if(!bits) return;
        discard_buffer();
        partial_words_|=bits!=~0u;
        mark_word(word,bits);
    }
    // Bound the inverse mapping used by import_surface. An unaligned GS
    // base can straddle two physical pages, including page 511 -> 0.
    // The shader still resolves every lane and untouched hole exactly.
    ImportRect import_rect(const Layout &l) const {
        const ImportRect full{0,0,l.width,l.height};
        const float xs=l.x_projection==0 ? 1.f : l.x_projection==1 ? .75f : std::bit_cast<float>(l.x_projection);
        if(!l.valid() || !(xs>0 && xs<=1) || pages_.all()) return full;
        unsigned left=l.logical_w,right=0,top=l.logical_h,bottom=0;
        const auto include=[&](unsigned bp,unsigned psm) {
            const unsigned ph=(psm&15u)==2 || (psm&15u)==10 ? 64u : 32u;
            for(unsigned y=0;y<l.logical_h;y+=ph) {
                const auto row=bp/32+(y/ph)*l.fbw;
                for(unsigned x=0;x<l.logical_w;x+=64) {
                    const auto p=(row+x/64)&511u;
                    if(!pages_[p] && (!(bp&31u) || !pages_[(p+1)&511u])) continue;
                    left=std::min(left,x);right=std::max(right,std::min(x+64,l.logical_w));
                    top=std::min(top,y);bottom=std::max(bottom,std::min(y+ph,l.logical_h));
                }
            }
        };
        if(l.color) include(l.fbp,l.fpsm);
        if(l.depth) include(l.zbp,l.zpsm);
        if(left>=right || top>=bottom) return {};
        const auto x_edge=[&](unsigned x) {return ((double(x)/l.logical_w-.5)*xs+.5)*l.width;};
        const auto y_edge=[&](unsigned y) {return double(y)*l.height/l.logical_h;};
        // Round outward by one extra sample for the shader's f32 transform.
        const auto lo=[](double edge) {return static_cast<unsigned>(std::max(0.,std::floor(edge)-1));};
        const auto hi=[](double edge,unsigned max) {return static_cast<unsigned>(std::min(double(max),std::ceil(edge)+1));};
        const auto x=lo(x_edge(left)),y=lo(y_edge(top));
        return {x,y,hi(x_edge(right),l.width)-x,hi(y_edge(bottom),l.height)-y};
    }
    void upload(const std::uint32_t *u,std::span<const std::uint32_t> tables) {
        if(!u || !u[5] || !u[7]) return;
        discard_buffer();
        unsigned pw=64,ph=32,table=0,mask=~0u,high=0;
        bool nibble=false;
        switch(u[2]) {
        case 1:mask=0xffffff;break;
        case 2:ph=64;table=4096;mask=65535;break;
        case 10:ph=64;table=8192;mask=65535;break;
        case 19:pw=128;ph=64;table=20480;mask=255;break;
        case 20:pw=ph=128;table=28672;mask=15;nibble=true;break;
        case 27:mask=255;high=24;break;
        case 36:mask=15;high=24;break;
        case 44:mask=15;high=28;break;
        case 48:table=2048;break;
        case 49:table=2048;mask=0xffffff;break;
        case 50:ph=64;table=12288;mask=65535;break;
        case 58:ph=64;table=16384;mask=65535;break;
        default:break;
        }
        const auto pitch=std::max(1u,u[1]*64u/pw);
        // Split at row and swizzle-page boundaries. All texels in a run
        // share one base address and a contiguous run of table entries.
        auto pos=u[6],remaining=u[7];
        while(remaining) {
            const auto col=pos%u[5],y=(u[4]+pos/u[5])&2047u;
            auto x=(u[3]+col)&2047u;
            // The GS swizzle permutes all lanes of a complete logical page
            // into 8192 contiguous bytes. CT24 and high index formats still
            // touch only their channel bits. Group adjacent physical pages.
            if(!col && !(y%ph) && !(x%pw) && u[5]<=2048u-x && !(u[5]%pw) && remaining>=u[5]*ph) {
                const auto byte=(u[0]*256u+(x/pw+(y/ph)*pitch)*8192u)&0x3fffffu;
                const auto texels_per_strip=u[5]*ph; // texels in one page-high strip
                const auto strips=u[5]/pw==pitch ? std::min(remaining/texels_per_strip,(2048u-y)/ph) : 1u;
                const auto size=u[5]/pw*8192u*strips;
                const auto first=std::min(size,0x400000u-byte);
                if(size>=0x400000u) range(0,0x400000u,u[2]);
                else {
                    range(byte,byte+first,u[2]);
                    if(first<size) range(0,size-first,u[2]);
                }
                pos+=texels_per_strip*strips;remaining-=texels_per_strip*strips;
                continue;
            }
            partial_words_|=mask!=~0u;
            const auto row_count=std::min(remaining,u[5]-col);
            for(auto left=row_count;left;) {
                const auto count=std::min(left,pw-x%pw);
                const auto base=u[0]*256u+(x/pw+(y/ph)*pitch)*8192u;
                const auto *indices=tables.data()+table+(y%ph)*pw+x%pw;
                for(unsigned i=0;i<count;++i) {
                    const auto n=indices[i],a=base+(n>>unsigned(nibble));
                    const auto shift=high ? high : mask==65535u ? (a&2u)*8u :
                        mask==255u ? (a&3u)*8u : nibble ? (a&3u)*8u+(n&1u)*4u : 0u;
                    const auto word=(a&0x3fffffu)/4u;
                    mark_word(word,mask<<shift);
                }
                x=(x+count)&2047u;left-=count;
            }
            pos+=row_count;remaining-=row_count;
        }
    }
    void range(std::uint64_t first,std::uint64_t last,std::uint32_t psm) {
        last=std::min(last,std::uint64_t(4u<<20));
        if(first>=last) return;
        discard_buffer();
        const std::uint32_t bits=psm==1 || psm==49 ? 0xffffffu : psm==27 ? 0xff000000u :
            psm==36 ? 0x0f000000u : psm==44 ? 0xf0000000u : ~0u;
        while(first<last && (first&3u)) {
            mark(first/4,bits&(255u<<((first&3u)*8)));++first;
        }
        auto word=static_cast<std::uint32_t>(first/4);
        const auto end=static_cast<std::uint32_t>(last/4);
        if(word<end) partial_words_|=bits!=~0u;
        while(word<end) {
            const auto offset=word&2047u,count=std::min(end-word,2048u-offset);
            const auto page=word/2048u,entry=words_[page];
            if(count==2048u) cover_page(page,bits);
            else if(entry<inline_mask_min || (bits&~entry)) {
                auto *dst=page_words(page)+offset;
                if(bits==~0u) std::fill_n(dst,count,bits);
                else for(unsigned i=0;i<count;++i) dst[i]|=bits;
            }
            word+=count;
        }
        if(first<last && (last&3u)) mark(end,bits&((1u<<((last&3u)*8))-1u));
    }
    At1HalBuffer buffer(At1HalDevice device,At1HalQueue queue) const {
        if(!buffer_) {
            auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
            d.size=words_.size()*sizeof(std::uint32_t);d.usage=At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst;
            buffer_=at1HalDeviceCreateBuffer(device,&d);
            at1HalQueueWriteBuffer(queue,buffer_,0,words_.data(),d.size);
        }
        return buffer_;
    }
};

// Shared by both import passes and by the aliased texture reader. Keep the
// directory contract identical across the three independent pipelines.
inline constexpr char coverage_lookup[]=R"WGSL(
fn covered_word(word:u32)->u32 {
    let entry=coverage[word/2048u];
    if(entry==0u || entry>=0x00800000u) {return entry;}
    return coverage[entry+word%2048u];
}
)WGSL";

struct NativePlane {
    Layout layout{};
    At1HalTextureView color_view{},depth_view{};
    bool depth{};
    std::uint64_t revision{};
    std::shared_ptr<const Coverage> excluded;
    std::uint64_t order{};
};

inline constexpr char attachment_raster[]=R"WGSL(
fn hardware_depth(z:u32)->f32 { return f32(min(z,0xffffffu))/16777216.0; }
@vertex fn vertex(@builtin(vertex_index) i:u32)->@builtin(position) vec4<f32> {
    let x=f32((i<<1u)&2u);let y=f32(i&2u);return vec4<f32>(x*2.0-1.0,1.0-y*2.0,0.0,1.0);
}
)WGSL";

inline constexpr char source_projection[] = R"WGSL(
fn projected_source(pixel:vec2<f32>)->vec2<f32> {
    let chart=vec2<f32>(f32(p(5u)),f32(p(6u)));
    var source=pixel*chart/vec2<f32>(f32(p(7u)),f32(p(8u)));
    let projection=p(10u);
    if(projection!=0u) {
        let xs=select(bitcast<f32>(projection),0.75,projection==1u);
        source.x=(source.x-0.5*(1.0-xs)*chart.x)/xs;
    }
    return source;
}
)WGSL";

inline constexpr char shader[] = R"WGSL(
struct Params { a: array<vec4<u32>, 4>, }
@group(0) @binding(0) var<storage,read_write> memory: array<atomic<u32>>;
@group(0) @binding(1) var<storage,read> tables: array<u32>;
@group(0) @binding(2) var color: texture_2d<f32>;
@group(0) @binding(3) var depth: texture_2d<u32>;
@group(0) @binding(4) var<uniform> params: Params;
fn p(i:u32)->u32 { return params.a[i/4u][i%4u]; }
struct Address { word:u32, shift:u32, mask:u32, }
fn address(psm:u32,bp:u32,bw:u32,x:u32,y:u32)->Address {
    var table=0u; var page_y_bits=5u; var shift=0u; var mask=0xffffffffu;
    switch psm {
        case 1u { mask=0xffffffu; }
        case 2u { table=4096u;page_y_bits=6u;mask=65535u; }
        case 10u { table=8192u;page_y_bits=6u;mask=65535u; }
        case 48u { table=2048u; }
        case 49u { table=2048u;mask=0xffffffu; }
        case 50u { table=12288u;page_y_bits=6u;mask=65535u; }
        case 58u { table=16384u;page_y_bits=6u;mask=65535u; }
        default {}
    }
    let byte=bp*256u+((x/64u)+(y>>page_y_bits)*max(1u,bw))*8192u+
        tables[table+(y&((1u<<page_y_bits)-1u))*64u+(x%64u)];
    if(mask==65535u) { shift=(byte&2u)*8u; }
    return Address((byte&0x3fffffu)/4u,shift,mask);
}
fn store(a:Address,sample:u32,value:u32) {
    let at=a.word*p(9u)*p(9u)+sample;
    let bits=a.mask<<a.shift;
    let wanted=(value&a.mask)<<a.shift;
    if(bits==0xffffffffu) { atomicStore(&memory[at],wanted);return; }
    // Halfwords can share a physical word. CAS preserves the other lane,
    // including CT24's high byte and simultaneous adjacent CT16 exports.
    var old=atomicLoad(&memory[at]);
    loop {
        let next=(old&~bits)|wanted;
        let result=atomicCompareExchangeWeak(&memory[at],old,next);
        if(result.exchanged) { break; }
        old=result.old_value;
    }
}
fn export_pixel(sample_xy:vec2<u32>)->vec2<i32> {
    let scale=p(9u); let logical=vec2<u32>(p(5u),p(6u));
    var position=(vec2<f32>(sample_xy)+vec2<f32>(0.5))/f32(scale);
    let projection=p(10u);
    if(projection!=0u) {
        let xs=select(bitcast<f32>(projection),0.75,projection==1u);
        position.x=xs*position.x+0.5*(1.0-xs)*f32(logical.x);
    }
    let size=vec2<u32>(p(7u),p(8u));
    return vec2<i32>(min(vec2<u32>(position*vec2<f32>(size)/vec2<f32>(logical)),size-vec2<u32>(1u)));
}
fn color_bytes(pixel:vec2<i32>)->vec4<u32> {
    return vec4<u32>(round(textureLoad(color,pixel,0)*255.0));
}
fn halfword(psm:u32)->bool { return (psm&15u)==2u || (psm&15u)==10u; }
fn color_word(rgba:vec4<u32>,psm:u32)->u32 {
    if(halfword(psm)) {
        return (rgba.x>>3u)|((rgba.y>>3u)<<5u)|((rgba.z>>3u)<<10u)|((rgba.w>>7u)<<15u);
    }
    return rgba.x|(rgba.y<<8u)|(rgba.z<<16u)|(rgba.w<<24u);
}
@compute @workgroup_size(8,8)
fn export_surface(@builtin(global_invocation_id) id:vec3<u32>) {
    let scale=p(9u); let logical=vec2<u32>(p(5u),p(6u));
    if(any(id.xy>=logical*scale)) { return; }
    let cell=id.xy/scale;
    let sample=(id.y%scale)*scale+(id.x%scale);
    let pixel=export_pixel(id.xy);
    if(p(11u)!=0u) {
        store(address(p(2u),p(0u),p(1u),cell.x,cell.y),sample,color_word(color_bytes(pixel),p(2u)));
    }
    if(p(12u)!=0u) {
        store(address(p(4u),p(3u),p(1u),cell.x,cell.y),sample,textureLoad(depth,pixel,0).x);
    }
}
// Entry point binds the transfer's linear scratch at memory (binding 0).
@compute @workgroup_size(8,8)
fn copy_native_plane(@builtin(global_invocation_id) id:vec3<u32>) {
    let scale=p(9u);
    let extent=vec2<u32>(p(2u),p(3u));
    if(any(id.xy>=extent*scale)) { return; }
    let cell=id.xy/scale;
    let sample=(id.y%scale)*scale+id.x%scale;
    let offset=(cell.y*extent.x+cell.x)*scale*scale+sample;
    if(offset>=arrayLength(&memory)) { return; }
    let xy=id.xy+vec2<u32>(p(0u),p(1u))*scale;
    let pixel=export_pixel(xy);
    let psm=p(11u);
    var word=0u;
    if((psm&48u)==48u) {
        word=textureLoad(depth,pixel,0).x;
    } else {
        word=color_word(color_bytes(pixel),psm);
    }
    let mask=select(select(0xffffffffu,0xffffffu,(psm&15u)==1u),65535u,halfword(psm));
    atomicStore(&memory[offset],word & mask);
}
)WGSL";

class Bridge {
    struct Surface {
        Layout layout;
        std::bitset<512> color_pages,depth_pages;
        At1HalTexture color{}, depth{};
        At1HalTextureView color_view{}, depth_view{};
        bool color_dirty{},depth_dirty{};
        std::uint64_t color_revision{},depth_revision{};
        std::uint64_t color_order{},depth_order{};
        std::shared_ptr<Coverage> color_excluded,depth_excluded;
        Surface() = default;
        Surface(const Surface &) = delete;
        Surface &operator=(const Surface &) = delete;
        ~Surface() { release(); }
        static void set_plane(At1HalTexture &owned,At1HalTextureView &owned_view,
                              At1HalTexture texture,At1HalTextureView view) {
            if(owned==texture && owned_view==view) return;
            if(texture) at1HalTextureAddRef(texture);
            if(view) at1HalTextureViewAddRef(view);
            if(owned_view) at1HalTextureViewRelease(owned_view);
            if(owned) at1HalTextureRelease(owned);
            owned=texture;owned_view=view;
        }
        void set_color(At1HalTexture texture=nullptr,At1HalTextureView view=nullptr) {
            set_plane(color,color_view,texture,view);
        }
        void set_depth(At1HalTexture texture=nullptr,At1HalTextureView view=nullptr) {
            set_plane(depth,depth_view,texture,view);
        }
        void release() { set_color();set_depth(); }
    };
    static std::bitset<512> plane_pages(const Layout &l,bool depth) {
        const auto bp=depth ? l.zbp : l.fbp, format=(depth ? l.zpsm : l.fpsm)&15u;
        const unsigned ph=format==2 || format==10 ? 64u : 32u;
        std::bitset<512> pages;
        for(unsigned y=0;y<(l.logical_h+ph-1)/ph;++y)
            for(unsigned x=0;x<(l.logical_w+63)/64;++x) {
                const auto page=bp/32+x+y*l.fbw;
                pages.set(page&511u);
                if(bp%32) pages.set((page+1)&511u);
            }
        return pages;
    }
    At1HalDevice device_{};
    At1HalBindGroupLayout layout_{};
    At1HalBindGroupLayout import_layout_{}, depth_import_layout_{};
    At1HalBindGroupLayout depth_sync_layout_[2]{}; // snapshot, in-place
    At1HalComputePipeline pipeline_{}, import_pipeline_{}, copy_plane_pipeline_{};
    At1HalComputePipeline depth_sync_pipeline_[2]{};
    At1HalRenderPipeline depth_import_pipeline_{},complete_import_pipeline_{};
    At1HalBindGroupLayout complete_import_layout_{};
    At1HalBuffer empty_coverage_{};
    // Fixed compute layouts still declare both bindings for single-plane work.
    At1HalTextureView empty_color_{},empty_depth_{};
    NativeParameterArena<16,At1HalBufferUsage_Uniform> params_;
    std::map<std::array<std::uint32_t,5>,Surface> surfaces_;
    At1HalRenderPipeline copy_color_pipeline_[6]{},copy_sampled_depth_pipeline_[6]{};
    std::uint64_t serial_{};
    std::size_t dirty_planes_{};
    void set_dirty(bool &slot,bool value) {
        if(slot==value)return;
        if(value)++dirty_planes_;else --dirty_planes_;
        slot=value;
    }
public:
    Bridge() = default;
    Bridge(const Bridge &) = delete;
    Bridge &operator=(const Bridge &) = delete;
    ~Bridge() { reset(); }
    void reset() {
        forget_sources();
        params_.reset();
        for (auto &p:copy_color_pipeline_) {
            if(p) at1HalRenderPipelineRelease(p);
            p=nullptr;
        }
        for(auto &p:copy_sampled_depth_pipeline_) {
            if(p) at1HalRenderPipelineRelease(p);
            p=nullptr;
        }
        if(pipeline_) at1HalComputePipelineRelease(pipeline_);
        if(copy_plane_pipeline_) at1HalComputePipelineRelease(copy_plane_pipeline_);
        if(import_pipeline_) at1HalComputePipelineRelease(import_pipeline_);
        discard_depth_sync(false);
        discard_depth_sync(true);
        if(depth_import_pipeline_) at1HalRenderPipelineRelease(depth_import_pipeline_);
        if(complete_import_pipeline_) at1HalRenderPipelineRelease(complete_import_pipeline_);
        if(complete_import_layout_) at1HalBindGroupLayoutRelease(complete_import_layout_);
        complete_import_pipeline_=nullptr;complete_import_layout_=nullptr;
        if(empty_coverage_) at1HalBufferRelease(empty_coverage_);
        if(empty_color_) at1HalTextureViewRelease(std::exchange(empty_color_,nullptr));
        if(empty_depth_) at1HalTextureViewRelease(std::exchange(empty_depth_,nullptr));
        if(layout_) at1HalBindGroupLayoutRelease(layout_);
        if(import_layout_) at1HalBindGroupLayoutRelease(import_layout_);
        if(depth_import_layout_) at1HalBindGroupLayoutRelease(depth_import_layout_);
        pipeline_=nullptr;copy_plane_pipeline_=nullptr;import_pipeline_=nullptr;depth_import_pipeline_=nullptr;
        layout_=nullptr;import_layout_=nullptr;depth_import_layout_=nullptr;device_=nullptr;empty_coverage_=nullptr;
    }
    bool initialize(At1HalDevice device) {
        if(device_==device && pipeline_ && import_pipeline_ && complete_import_layout_ &&
           empty_coverage_ && empty_color_ && empty_depth_) return true;
        reset(); device_=device;
        At1HalBindGroupLayoutEntry entries[5];
        for(unsigned i=0;i<5;++i) {
            entries[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entries[i].binding=i;entries[i].visibility=At1HalShaderStage_Compute;
        }
        entries[0].buffer.type=At1HalBufferBindingType_Storage;
        entries[1].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
        entries[2].texture.sampleType=At1HalTextureSampleType_UnfilterableFloat;
        entries[2].texture.viewDimension=At1HalTextureViewDimension_2D;
        entries[3].texture.sampleType=At1HalTextureSampleType_Uint;
        entries[3].texture.viewDimension=At1HalTextureViewDimension_2D;
        entries[4].buffer.type=At1HalBufferBindingType_Uniform;
        auto ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entryCount=5;ld.entries=entries;
        layout_=at1HalDeviceCreateBindGroupLayout(device,&ld);
        auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&layout_;
        const auto pl=at1HalDeviceCreatePipelineLayout(device,&pd);
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {shader,sizeof(shader)-1};
        const auto module=at1HalCompileShader(device,&md);
        auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout=pl;cd.compute.module=module;
        cd.compute.entryPoint={"export_surface",14};
        pipeline_=at1HalDeviceCreateComputePipeline(device,&cd);
        cd.compute.entryPoint={"copy_native_plane",17};
        copy_plane_pipeline_=at1HalDeviceCreateComputePipeline(device,&cd);
        at1HalShaderModuleRelease(module);at1HalPipelineLayoutRelease(pl);
        std::string import_code=shader;
        import_code.erase(import_code.find("fn store("));
        const auto replace=[&](const char *from,const char *to) {
            const auto at=import_code.find(from);import_code.replace(at,std::char_traits<char>::length(from),to);
        };
        replace("var<storage,read_write> memory: array<atomic<u32>>","var<storage,read> memory: array<u32>");
        replace("var color: texture_2d<f32>","var color: texture_storage_2d<rgba8unorm,write>");
        replace("var depth: texture_2d<u32>","var depth: texture_storage_2d<r32uint,write>");
        import_code+=source_projection;
        import_code+=attachment_raster;
        import_code+=coverage_lookup;
        import_code+=R"WGSL(
@group(0) @binding(5) var<storage,read> coverage:array<u32>;
@group(0) @binding(6) var before_color:texture_2d<f32>;
@group(0) @binding(7) var before_depth:texture_2d<u32>;
fn load_source(a:Address,sample:u32)->u32 { return (memory[a.word*p(9u)*p(9u)+sample]>>a.shift)&a.mask; }
fn coverage_bits(a:Address)->u32 {
    if(p(15u)!=2u) {return a.mask;}
    return (covered_word(a.word)>>a.shift)&a.mask;
}
fn packed_color(rgba:vec4<u32>)->u32 {
    if((p(2u)&15u)==2u || (p(2u)&15u)==10u) {
        return (rgba.x>>3u)|((rgba.y>>3u)<<5u)|((rgba.z>>3u)<<10u)|((rgba.w>>7u)<<15u);
    }
    return rgba.x|(rgba.y<<8u)|(rgba.z<<16u)|(rgba.w<<24u);
}
fn source_sample(source:vec2<f32>)->vec3<u32> {
    let scale=p(9u);
    var cell=vec2<u32>(source);
    var sample=0u;
    if(scale!=1u) {
        let scaled=vec2<u32>(source*f32(scale));
        cell=scaled/scale;
        let sub=scaled-cell*scale;
        sample=sub.y*scale+sub.x;
    }
    return vec3<u32>(cell,sample);
}
fn source_color_address(cell:vec2<u32>)->Address {
    let format=select(p(2u),p(2u)&~1u,(p(2u)&15u)==1u);
    return address(format,p(0u),p(1u),cell.x,cell.y);
}
fn source_depth_address(cell:vec2<u32>)->Address { return address(p(4u),p(3u),p(1u),cell.x,cell.y); }
fn unpack_color(value:u32)->vec4<u32> {
    if((p(2u)&15u)==2u || (p(2u)&15u)==10u) {
        return vec4<u32>((value&31u)<<3u,((value>>5u)&31u)<<3u,((value>>10u)&31u)<<3u,(value>>15u)<<7u);
    }
    return (vec4<u32>(value)>>vec4<u32>(0u,8u,16u,24u))&vec4<u32>(255u);
}
struct Attachments {
    @location(0) color:vec4<f32>,
    @location(1) exact_z:u32,
    @builtin(frag_depth) hardware_z:f32,
}
@fragment fn import_complete(@builtin(position) pixel:vec4<f32>)->Attachments {
    let source=projected_source(pixel.xy);
    let logical=vec2<f32>(f32(p(5u)),f32(p(6u)));
    var out:Attachments;
    if(all(source>=vec2<f32>(0.0)) && all(source<logical)) {
        let point=source_sample(source);
        out.color=vec4<f32>(unpack_color(load_source(source_color_address(point.xy),point.z)))/255.0;
        out.exact_z=load_source(source_depth_address(point.xy),point.z);
        out.hardware_z=hardware_depth(out.exact_z);
    }
    return out;
}
@compute @workgroup_size(8,8)
fn import_surface(@builtin(global_invocation_id) local:vec3<u32>) {
    let origin=select(vec2<u32>(0u),vec2<u32>(p(13u),p(14u)),p(15u)==2u);
    let id=local+vec3<u32>(origin,0u);
    let size=vec2<u32>(p(7u),p(8u));if(any(id.xy>=size)) {return;}
    let logical=vec2<f32>(f32(p(5u)),f32(p(6u)));
    let source=projected_source(vec2<f32>(id.xy)+vec2<f32>(0.5));
    var rgba=vec4<u32>(0u);var z=0u;
    var write_color=p(11u)!=0u;var write_depth=p(12u)!=0u;
    if(all(source>=vec2<f32>(0.0)) && all(source<logical)) {
        let point=source_sample(source);
        let sample=point.z;
        let color_address=source_color_address(point.xy);
        let depth_address=source_depth_address(point.xy);
        if(p(15u)==1u) {
            let ca=color_address.word*4u+color_address.shift/8u;
            let za=depth_address.word*4u+depth_address.shift/8u;
            let cb=select(4u,2u,color_address.mask==65535u);
            let zb=select(4u,2u,depth_address.mask==65535u);
            write_color=write_color && ca<p(14u) && ca+cb>p(13u);
            write_depth=write_depth && za<p(14u) && za+zb>p(13u);
        }
        if(write_color) {
            let bits=coverage_bits(color_address);
            write_color=bits!=0u;
            if(write_color) {
                var value=load_source(color_address,sample);
                if(p(15u)==2u && bits!=color_address.mask) {
                    let old=packed_color(vec4<u32>(round(textureLoad(before_color,vec2<i32>(id.xy),0)*255.0)));
                    value=(old&~bits)|(value&bits);
                }
                rgba=unpack_color(value);
            }
        }
        if(write_depth) {
            let bits=coverage_bits(depth_address);
            write_depth=bits!=0u;
            if(write_depth) {
                z=load_source(depth_address,sample);
                if(p(15u)==2u && bits!=0xffffffffu) {
                    let old=textureLoad(before_depth,vec2<i32>(id.xy),0).x;
                    z=(old&~bits)|(z&bits);
                }
            }
        }
    } else if(p(15u)!=0u) {
        return;
    }
    if(write_color) {textureStore(color,vec2<i32>(id.xy),vec4<f32>(rgba)/255.0);}
    if(write_depth) {textureStore(depth,vec2<i32>(id.xy),vec4<u32>(z,0u,0u,0u));}
}
)WGSL";
        At1HalBindGroupLayoutEntry imports[8];
        std::copy(std::begin(entries),std::end(entries),imports);
        imports[0].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
        for(unsigned i=5;i<8;++i) {imports[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;imports[i].binding=i;imports[i].visibility=At1HalShaderStage_Compute;}
        imports[2].texture={};imports[3].texture={};
        imports[2].storageTexture.access=imports[3].storageTexture.access=At1HalStorageTextureAccess_WriteOnly;
        imports[2].storageTexture.viewDimension=imports[3].storageTexture.viewDimension=At1HalTextureViewDimension_2D;
        imports[2].storageTexture.format=At1HalTextureFormat_RGBA8Unorm;
        imports[3].storageTexture.format=At1HalTextureFormat_R32Uint;
        imports[5].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
        imports[6].texture.sampleType=At1HalTextureSampleType_UnfilterableFloat;
        imports[7].texture.sampleType=At1HalTextureSampleType_Uint;
        imports[6].texture.viewDimension=imports[7].texture.viewDimension=At1HalTextureViewDimension_2D;
        ld.entries=imports;ld.entryCount=8;
        import_layout_=at1HalDeviceCreateBindGroupLayout(device,&ld);
        pd.bindGroupLayouts=&import_layout_;
        const auto import_pl=at1HalDeviceCreatePipelineLayout(device,&pd);
        md.code={import_code.data(),import_code.size()};
        const auto import_module=at1HalCompileShader(device,&md);
        cd.layout=import_pl;cd.compute.module=import_module;cd.compute.entryPoint={"import_surface",14};
        import_pipeline_=at1HalDeviceCreateComputePipeline(device,&cd);
        // Full initialization has no old lanes to preserve. All three native
        // attachments can be produced by the same fragment invocation.
        auto rd=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        rd.vertex.module=import_module;rd.vertex.entryPoint={"vertex",6};
        At1HalColorTargetState targets[]{AT1_HAL_COLOR_TARGET_STATE_INIT,AT1_HAL_COLOR_TARGET_STATE_INIT};
        targets[0].format=At1HalTextureFormat_RGBA8Unorm;targets[1].format=At1HalTextureFormat_R32Uint;
        auto fs=AT1_HAL_FRAGMENT_STATE_INIT;fs.module=import_module;fs.entryPoint={"import_complete",15};
        fs.targetCount=2;fs.targets=targets;rd.fragment=&fs;
        auto ds=AT1_HAL_DEPTH_STENCIL_STATE_INIT;ds.format=At1HalTextureFormat_Depth32Float;
        ds.depthWriteEnabled=At1HalOptionalBool_True;ds.depthCompare=At1HalCompareFunction_Always;rd.depthStencil=&ds;
        complete_import_pipeline_=at1HalDeviceCreateRenderPipeline(device,&rd);
        if(complete_import_pipeline_) complete_import_layout_=at1HalRenderPipelineGetBindGroupLayout(complete_import_pipeline_,0);
        at1HalShaderModuleRelease(import_module);at1HalPipelineLayoutRelease(import_pl);
        auto empty=AT1_HAL_BUFFER_DESCRIPTOR_INIT;empty.size=4;empty.usage=At1HalBufferUsage_Storage;
        empty_coverage_=at1HalDeviceCreateBuffer(device,&empty);
        auto texture=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        texture.size={1,1,1};texture.mipLevelCount=texture.sampleCount=1;
        texture.usage=At1HalTextureUsage_TextureBinding;
        const auto empty_view=[&](At1HalTextureFormat format) {
            texture.format=format;
            const auto plane=at1HalDeviceCreateTexture(device,&texture);
            if(!plane) return At1HalTextureView{};
            const auto view=at1HalTextureCreateView(plane,nullptr);
            at1HalTextureRelease(plane);
            return view;
        };
        empty_color_=empty_view(At1HalTextureFormat_RGBA8Unorm);
        empty_depth_=empty_view(At1HalTextureFormat_R32Uint);
        return pipeline_ && layout_ && import_pipeline_ && import_layout_ && complete_import_layout_ &&
            empty_coverage_ && empty_color_ && empty_depth_;
    }
    void record(Layout layout,At1HalTexture color,At1HalTextureView color_view,
                At1HalTexture depth,At1HalTextureView depth_view,bool written=true) {
        if(!layout.valid() || !color || !color_view || !depth || !depth_view) return;
        // A masked refresh updates the render attachment, not packed-memory
        // ownership. source_write() already made the transferred bits come
        // from packed memory. Promoting the refreshed view would let its
        // untouched lanes shadow a newer aliased native plane.
        if(!written && layout.partial) return;
        auto &s=surfaces_[layout.key()];
        // Refresh the existing views after a fork, retaining only the
        // planes this key continues to publish.
        if(layout.color || s.layout.color) s.set_color(color,color_view);
        if(layout.depth || s.layout.depth) s.set_depth(depth,depth_view);
        if(layout.color) {if(written)set_dirty(s.color_dirty,true);s.color_revision=s.color_order=++serial_;s.color_excluded.reset();}
        if(layout.depth) {if(written)set_dirty(s.depth_dirty,true);s.depth_revision=s.depth_order=++serial_;s.depth_excluded.reset();}
        if(s.layout.logical_w!=layout.logical_w || s.layout.logical_h!=layout.logical_h) {
            s.color_pages=plane_pages(layout,false);
            s.depth_pages=plane_pages(layout,true);
        }
        layout.color|=s.layout.color;layout.depth|=s.layout.depth;s.layout=layout;
        // A new exact native view supersedes the old view of that same plane,
        // including a target whose Z binding changed while RGB stayed live.
        for(auto &[key,old]:surfaces_) if(&old!=&s) {
            const auto &a=old.layout;
            if(layout.logical_w<a.logical_w || layout.logical_h<a.logical_h) continue;
            if(layout.color && a.color && layout.fbp==a.fbp && layout.fbw==a.fbw && layout.fpsm==a.fpsm) {
                if(old.color_dirty)set_dirty(s.color_dirty,true);
                set_dirty(old.color_dirty,false);old.layout.color=false;
                old.color_excluded.reset();
                old.set_color();
            }
            if(layout.depth && a.depth && layout.zbp==a.zbp && layout.fbw==a.fbw && layout.zpsm==a.zpsm) {
                if(old.depth_dirty)set_dirty(s.depth_dirty,true);
                set_dirty(old.depth_dirty,false);old.layout.depth=false;
                old.depth_excluded.reset();
                old.set_depth();
            }
        }
        std::erase_if(surfaces_,[](const auto &entry){return !entry.second.layout.color && !entry.second.layout.depth;});
    }
    bool empty() const noexcept {return surfaces_.empty();}
    bool has_dirty_planes() const noexcept {return dirty_planes_!=0;}
    bool dirty_planes_touch(const std::bitset<512> &pages) const noexcept {
        for (const auto &[key,s] : surfaces_)
            if ((s.color_dirty && (s.color_pages & pages).any()) ||
                (s.depth_dirty && (s.depth_pages & pages).any())) return true;
        return false;
    }
    std::size_t dirty_plane_count() const noexcept { return dirty_planes_; }
    void forget_sources() {surfaces_.clear();dirty_planes_=0;}
    std::uint64_t retained_bytes() const {
        std::unordered_set<At1HalTexture> unique;
        std::uint64_t bytes=0;
        for(const auto &[key,s]:surfaces_) {
            const auto plane_bytes=std::uint64_t(s.layout.width)*s.layout.height*4;
            if(s.color && unique.insert(s.color).second) bytes+=plane_bytes;
            if(s.depth && unique.insert(s.depth).second) bytes+=plane_bytes;
            if(s.color_excluded) bytes+=s.color_excluded->bytes();
            if(s.depth_excluded) bytes+=s.depth_excluded->bytes();
        }
        return bytes;
    }
    void source_write(const Coverage &coverage) {
        for(auto &[key,s]:surfaces_) {
            if(s.layout.color && (coverage.pages() & s.color_pages).any()) {
                if(!s.color_excluded)s.color_excluded=std::make_shared<Coverage>();
                if(s.color_excluded->merge(coverage,s.color_pages)) s.color_revision=++serial_;
            }
            if(s.layout.depth && (coverage.pages() & s.depth_pages).any()) {
                if(!s.depth_excluded)s.depth_excluded=std::make_shared<Coverage>();
                if(s.depth_excluded->merge(coverage,s.depth_pages)) s.depth_revision=++serial_;
            }
        }
    }
    // replace_native() cannot contribute CT24/Z24 bits to T8H/T4HL/T4HH.
    // An unlatched palette reads full words as well, so never filter it here.
    static constexpr bool high_lane_only(unsigned psm,bool direct_palette) {
        return !direct_palette && (psm==0x1bu || psm==0x24u || psm==0x2cu);
    }
    void collect_sources(std::vector<NativePlane> &result,const std::bitset<512> *reads=nullptr,bool high_lane=false) const {
        result.clear();
        for(const auto &[key,s]:surfaces_) {
            for(unsigned depth=0;depth<2;++depth) {
                if(!(depth?s.layout.depth:s.layout.color)) continue;
                auto layout=s.layout;layout.color=!depth;layout.depth=depth;
                const auto &pages=depth?s.depth_pages:s.color_pages;
                const auto selected=reads ? *reads & pages : pages;
                if(selected.none()) continue;
                const auto bits=((depth ? layout.zpsm : layout.fpsm)&15u)==1u ? 0x00ffffffu : 0xffffffffu;
                if(high_lane && !(bits&0xff000000u)) continue;
                const auto &excluded=depth?s.depth_excluded:s.color_excluded;
                if(excluded && excluded->covers(selected,high_lane ? bits&0xff000000u : bits)) continue;
                result.push_back({layout,depth ? empty_color_ : s.color_view,
                    depth ? s.depth_view : empty_depth_,bool(depth),
                    depth?s.depth_revision:s.color_revision,excluded,
                    depth?s.depth_order:s.color_order});
            }
        }
        if(result.size()>1)
            std::sort(result.begin(),result.end(),[](const NativePlane &a,const NativePlane &b){return a.order<b.order;});
    }
    // A palette latch reads the first sample of the packed ABI. Select
    // precisely its pending native producers, in the same order as export.
    // A chart with aliased cells or excluded lanes cannot be substituted
    // for the existing packed publication without a stronger proof.
    bool collect_dirty_palette_sources(std::vector<NativePlane> &result,
                                       const std::bitset<512> &reads,unsigned scale) const {
        result.clear();
        for(const auto &[key,s]:surfaces_) for(unsigned depth=0;depth<2;++depth) {
            if(!(depth?s.depth_dirty:s.color_dirty) ||
               (reads&(depth?s.depth_pages:s.color_pages)).none()) continue;
            auto layout=s.layout;layout.color=!depth;layout.depth=depth;
            const auto bp=depth?layout.zbp:layout.fbp;
            const auto format=(depth?layout.zpsm:layout.fpsm)&15u;
            const auto ph=(format==2u || format==10u)?64u:32u;
            if(!layout.valid() || layout.scale!=scale ||
               (depth?s.depth_excluded:s.color_excluded) ||
               layout.logical_w>layout.fbw*64u ||
               (layout.logical_h-1)/ph*layout.fbw+(layout.logical_w-1)/64+unsigned(bp%32!=0)>=512u)
                return false;
            result.push_back({layout,depth ? empty_color_ : s.color_view,
                    depth ? s.depth_view : empty_depth_,bool(depth),
                depth?s.depth_revision:s.color_revision,{},
                depth?s.depth_order:s.color_order});
        }
        std::sort(result.begin(),result.end(),[](const NativePlane &a,const NativePlane &b){return a.order<b.order;});
        return !result.empty();
    }
    std::vector<NativePlane> sources(const std::bitset<512> *reads=nullptr,bool high_lane=false) const {
        std::vector<NativePlane> result;
        collect_sources(result,reads,high_lane);
        return result;
    }
    static bool bounds_copy_plane(const Layout &l,unsigned bp,const unsigned *copy,unsigned scale) {
        const auto mode=copy[2]&15u;
        const auto page_height=mode==2u || mode==10u ? 64u : 32u;
        return bp==copy[0] && l.fbw==copy[1] && l.scale==scale && l.fbw &&
               l.logical_w<=l.fbw*64 &&
               copy[3]+copy[5]<=std::min(l.logical_w,2048u) &&
               copy[4]+copy[6]<=std::min(l.logical_h,2048u) &&
               bp/32+(l.logical_h-1)/page_height*l.fbw+(l.logical_w-1)/64+unsigned(bp%32!=0)<512;
    }
private:
    static bool transfer_color(unsigned psm) { return psm<=2u || psm==10u; }
    static unsigned transfer_depth_mask(unsigned psm) {
        switch(psm) {
        case 0x30u: return 0xffffffffu;
        case 0x31u: return 0xffffffu;
        case 0x32u: case 0x3au: return 0xffffu;
        default: return 0;
        }
    }
    static constexpr char encode_copy_color[]=R"WGSL(
fn is_half(psm:u32)->bool { return psm==2u || psm==10u; }
fn packed_color(rgba:vec4u,psm:u32)->u32 {
    if(is_half(psm)) {
        return (rgba.x>>3u)|((rgba.y>>3u)<<5u)|((rgba.z>>3u)<<10u)|((rgba.w>>7u)<<15u);
    }
    return rgba.x|(rgba.y<<8u)|(rgba.z<<16u)|select(rgba.w<<24u,0u,psm==1u);
}
)WGSL";
    const Surface *exact_copy_source(const unsigned *read,unsigned scale,const std::bitset<512> &pages) const {
        const auto psm=read[2];
        const bool depth=transfer_depth_mask(psm)!=0;
        if((!transfer_color(psm) && !depth) || !read[5] || !read[6]) return nullptr;
        const Surface *source=nullptr;
        for(const auto &[key,s]:surfaces_) {
            const bool color_hit=s.color_dirty && (s.color_pages&pages).any();
            const bool depth_hit=s.depth_dirty && (s.depth_pages&pages).any();
            if(depth ? color_hit : depth_hit) return nullptr;
            if(!(depth?depth_hit:color_hit)) continue;
            if(source) return nullptr;
            const auto &l=s.layout;
            const auto bp=depth ? l.zbp : l.fbp;
            if((depth ? s.depth_excluded : s.color_excluded) ||
               (depth ? l.zpsm : l.fpsm)!=psm || !bounds_copy_plane(l,bp,read,scale))
                return nullptr;
            source=&s;
        }
        return source;
    }
    // Color transfers with a direction or format change preserve the exact
    // source bits. A CT24 target masks alpha instead of taking a destination
    // snapshot; only aliasing the actual source requires linear scratch.
    At1HalRenderPipeline copy_color_pipeline(bool snapshot,bool from_depth,bool rgb_only) {
        auto &pipeline=copy_color_pipeline_[(from_depth?4u:unsigned(snapshot)*2u)+unsigned(rgb_only)];
        if(pipeline) return pipeline;
        const auto code=std::string(attachment_raster)+encode_copy_color+R"WGSL(
struct Copy { origins:vec4u, config:vec4u, extent:vec4u, }
@group(0) @binding(0) var source_color:texture_2d<f32>;
@group(0) @binding(3) var source_depth:texture_2d<u32>;
@group(0) @binding(1) var<storage,read> snapshot_rows:array<u32>;
@group(0) @binding(2) var<uniform> plan:Copy;
fn bytes(word:u32)->vec4u {
    return (vec4u(word)>>vec4u(0u,8u,16u,24u))&vec4u(255u);
}
fn source_offset(pos:vec2u)->vec2u {
    let physical=pos-plan.origins.xy;
    let scale=plan.config.w;
    let logical=physical/scale;
    let dir=plan.config.z;
    let flip=vec2<bool>((dir&1u)!=0u,(dir&2u)!=0u);
    return select(logical,plan.extent.xy-vec2u(1u)-logical,flip)*scale+(physical%scale);
}
fn converted(word:u32)->vec4f {
    if(is_half(plan.config.y)) {
        return vec4f(vec4u((word&31u)<<3u,((word>>5u)&31u)<<3u,((word>>10u)&31u)<<3u,((word>>15u)&1u)<<7u))/255.0;
    }
    return vec4f(bytes(word))/255.0;
}
@fragment fn direct(@builtin(position) pos:vec4f)->@location(0) vec4f {
    let rgba=textureLoad(source_color,vec2i(source_offset(vec2u(pos.xy))+plan.origins.zw),0);
    return converted(packed_color(vec4u(round(rgba*255.0)),plan.config.x));
}
@fragment fn depth_source(@builtin(position) pos:vec4f)->@location(0) vec4f {
    let delta=source_offset(vec2u(pos.xy))+plan.origins.zw;
    return converted(textureLoad(source_depth,vec2i(delta),0).x&plan.extent.w);
}
@fragment fn snapshot(@builtin(position) pos:vec4f)->@location(0) vec4f {
    let delta=source_offset(vec2u(pos.xy));
    return converted(packed_color(bytes(snapshot_rows[delta.y*plan.extent.z+delta.x]),plan.config.x));
}
)WGSL";
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {code.data(),code.size()};
        const auto module=at1HalCompileShader(device_,&md);
        if(!module) return nullptr;
        auto target=AT1_HAL_COLOR_TARGET_STATE_INIT;
        target.format=At1HalTextureFormat_RGBA8Unorm;
        if(rgb_only) target.writeMask=At1HalColorWriteMask_Red|At1HalColorWriteMask_Green|At1HalColorWriteMask_Blue;
        auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;
        fragment.module=module;
        fragment.entryPoint=from_depth ? At1HalStringView{"depth_source",12} :
            snapshot ? At1HalStringView{"snapshot",8} : At1HalStringView{"direct",6};
        fragment.targetCount=1;fragment.targets=&target;
        auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module=module;desc.vertex.entryPoint={"vertex",6};
        desc.fragment=&fragment;
        pipeline=at1HalDeviceCreateRenderPipeline(device_,&desc);
        at1HalShaderModuleRelease(module);
        return pipeline;
    }
    bool copy_converted_color(At1HalEncoder encoder,At1HalComputePass &pass,At1HalQueue queue,
                              const Surface &source,const Surface &destination,
                              const unsigned *read,const unsigned *write,unsigned scale,At1HalExtent3D extent,
                              At1HalBuffer scratch,unsigned stride) {
        const auto depth_mask=transfer_depth_mask(read[2]);
        const bool snapshot=!depth_mask && source.color==destination.color;
        const auto pipeline=copy_color_pipeline(snapshot,depth_mask!=0,write[2]==1u);
        if(!pipeline) return false;
        const auto layout=at1HalRenderPipelineGetBindGroupLayout(pipeline,0);
        At1HalBindGroupEntry entries[2]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].binding=depth_mask?3:snapshot?1:0;
        if(snapshot) {
            entries[0].buffer=scratch;entries[0].size=std::uint64_t(stride)*extent.height;
        } else entries[0].textureView=depth_mask?source.depth_view:source.color_view;
        entries[1].binding=2;
        const At1HalOrigin3D from{read[3]*scale,read[4]*scale,0},to{write[3]*scale,write[4]*scale,0};
        const std::array<std::uint32_t,16> values{to.x,to.y,from.x,from.y,read[2],write[2],write[7],scale,
            read[5],read[6],stride/4,depth_mask};
        params_.upload(device_,queue,values).bind(entries[1]);
        auto bd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout=layout;bd.entries=entries;bd.entryCount=2;
        const auto group=at1HalDeviceCreateBindGroup(device_,&bd);
        at1HalBindGroupLayoutRelease(layout);
        if(!group) return false;
        end_transfer_pass(pass);
        if(snapshot) {
            auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            src.texture=source.color;src.origin=from;
            auto buffer=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            buffer.buffer=scratch;buffer.layout={0,stride,extent.height};
            at1HalEncoderCopyTextureToBuffer(encoder,&src,&buffer,&extent);
        }
        auto attachment=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view=destination.color_view;attachment.loadOp=At1HalLoadOp_Load;attachment.storeOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=1;desc.colorAttachments=&attachment;
        const auto render=at1HalEncoderBeginRenderPass(encoder,&desc);
        at1HalRenderPassSetPipeline(render,pipeline);
        at1HalRenderPassSetBindGroup(render,0,group,0,nullptr);
        at1HalRenderPassSetScissorRect(render,to.x,to.y,extent.width,extent.height);
        at1HalRenderPassDraw(render,3,1,0,0);
        at1HalRenderPassEnd(render);at1HalRenderPassRelease(render);at1HalBindGroupRelease(group);
        return true;
    }
    At1HalRenderPipeline copy_sampled_depth_pipeline(bool same,bool from_color,bool masked) {
        auto &pipeline=copy_sampled_depth_pipeline_[(from_color?4u:unsigned(same)*2u)+unsigned(masked)];
        if(pipeline) return pipeline;
        const auto code=std::string(attachment_raster)+encode_copy_color+R"WGSL(
struct Copy { origins:vec4u, config:vec4u, extent:vec4u, }
@group(0) @binding(0) var source_depth:texture_2d<u32>;
@group(0) @binding(3) var source_color:texture_2d<f32>;
@group(0) @binding(1) var<storage,read> rows:array<u32>;
@group(0) @binding(2) var<uniform> plan:Copy;
struct Depth { @location(0) exact:u32, @builtin(frag_depth) hardware:f32, }
fn source_offset(physical:vec2u)->vec2u {
    let scale=plan.config.w;
    let logical=physical/scale;
    let dir=plan.config.z;
    let flip=vec2<bool>((dir&1u)!=0u,(dir&2u)!=0u);
    return select(logical,plan.extent.xy-vec2u(1u)-logical,flip)*scale+(physical%scale);
}
fn finished(value:u32)->Depth { return Depth(value,hardware_depth(value)); }
fn row(at:vec2u)->u32 { return at.y*plan.extent.z+at.x; }
fn live_source(at:vec2u)->u32 {
    let read_at=source_offset(at)+plan.origins.zw;
    return textureLoad(source_depth,vec2i(read_at),0).x&plan.config.x;
}
fn frozen_source(at:vec2u)->u32 {
    return rows[plan.extent.w+row(source_offset(at))]&plan.config.x;
}
fn merged(at:vec2u,value:u32)->Depth {
    let mask=plan.config.y;
    return finished((rows[row(at)]&~mask)|(value&mask));
}
fn color_word(at:vec2u)->u32 {
    let read_at=source_offset(at)+plan.origins.zw;
    let rgba=textureLoad(source_color,vec2i(read_at),0);
    return packed_color(vec4u(round(rgba*255.0)),plan.config.x);
}
@fragment fn color_masked(@builtin(position) pos:vec4f)->Depth {
    let at=vec2u(pos.xy)-plan.origins.xy;
    return merged(at,color_word(at));
}
@fragment fn color_full(@builtin(position) pos:vec4f)->Depth {
    return finished(color_word(vec2u(pos.xy)-plan.origins.xy));
}
@fragment fn direct_masked(@builtin(position) pos:vec4f)->Depth {
    let at=vec2u(pos.xy)-plan.origins.xy;
    return merged(at,live_source(at));
}
@fragment fn snapshot_masked(@builtin(position) pos:vec4f)->Depth {
    let at=vec2u(pos.xy)-plan.origins.xy;
    return merged(at,frozen_source(at));
}
@fragment fn direct_full(@builtin(position) pos:vec4f)->Depth {
    return finished(live_source(vec2u(pos.xy)-plan.origins.xy));
}
@fragment fn snapshot_full(@builtin(position) pos:vec4f)->Depth {
    return finished(frozen_source(vec2u(pos.xy)-plan.origins.xy));
}
)WGSL";
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {code.data(),code.size()};
        const auto module=at1HalCompileShader(device_,&md);
        if(!module) return nullptr;
        auto target=AT1_HAL_COLOR_TARGET_STATE_INIT;target.format=At1HalTextureFormat_R32Uint;
        auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;fragment.module=module;
        fragment.entryPoint=from_color
            ? (masked ? At1HalStringView{"color_masked",12} : At1HalStringView{"color_full",10})
            : same ? (masked ? At1HalStringView{"snapshot_masked",15} : At1HalStringView{"snapshot_full",13})
            : (masked ? At1HalStringView{"direct_masked",13} : At1HalStringView{"direct_full",11});
        fragment.targetCount=1;fragment.targets=&target;
        auto ds=AT1_HAL_DEPTH_STENCIL_STATE_INIT;ds.format=At1HalTextureFormat_Depth32Float;
        ds.depthWriteEnabled=At1HalOptionalBool_True;ds.depthCompare=At1HalCompareFunction_Always;
        auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;desc.vertex.module=module;
        desc.vertex.entryPoint={"vertex",6};desc.fragment=&fragment;desc.depthStencil=&ds;
        pipeline=at1HalDeviceCreateRenderPipeline(device_,&desc);
        at1HalShaderModuleRelease(module);
        return pipeline;
    }
    template<class BeforeWrite>
    bool copy_sampled_depth(At1HalEncoder encoder,At1HalComputePass &pass,
                           const Surface &source,At1HalTexture destination,At1HalTextureView exact,At1HalTextureView hardware,
                           At1HalQueue queue,At1HalBuffer scratch,std::uint64_t scratch_bytes,
                           const unsigned *read,const unsigned *write,unsigned scale,At1HalExtent3D extent,
                           unsigned stride,unsigned source_mask,unsigned destination_mask,BeforeWrite before_write) {
        const bool from_color=transfer_color(read[2]);
        const bool same=!from_color && source.depth==destination;
        const bool masked=destination_mask!=0xffffffffu;
        const std::uint64_t bytes=std::uint64_t(stride)*extent.height;
        const std::uint64_t bound=bytes*(unsigned(masked)+unsigned(same));
        if(bound && (!scratch || bound>scratch_bytes ||
           !(at1HalTextureGetUsage(destination)&At1HalTextureUsage_CopySrc))) return false;
        const auto pipeline=copy_sampled_depth_pipeline(same,from_color,masked);
        if(!pipeline) return false;
        const auto layout=at1HalRenderPipelineGetBindGroupLayout(pipeline,0);
        At1HalBindGroupEntry entries[3]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        unsigned bindings=0;
        if(bound) {
            auto &snapshot=entries[bindings++];
            snapshot.binding=1;snapshot.buffer=scratch;snapshot.size=bound;
        }
        auto &uniform=entries[bindings++];uniform.binding=2;
        const At1HalOrigin3D from{read[3]*scale,read[4]*scale,0},to{write[3]*scale,write[4]*scale,0};
        const std::array<std::uint32_t,16> values{to.x,to.y,from.x,from.y,from_color?read[2]:source_mask,destination_mask,write[7],scale,
            read[5],read[6],stride/4,masked ? unsigned(bytes/4) : 0u};
        params_.upload(device_,queue,values).bind(uniform);
        if(!same) {
            auto &input=entries[bindings++];
            input.binding=from_color?3:0;input.textureView=from_color?source.color_view:source.depth_view;
        }
        auto bd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;bd.layout=layout;bd.entries=entries;bd.entryCount=bindings;
        const auto group=at1HalDeviceCreateBindGroup(device_,&bd);
        at1HalBindGroupLayoutRelease(layout);
        if(!group) return false;
        end_transfer_pass(pass);
        before_write();
        auto tex=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;tex.texture=destination;tex.origin=to;
        auto buf=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;buf.buffer=scratch;buf.layout={0,stride,extent.height};
        if(masked) at1HalEncoderCopyTextureToBuffer(encoder,&tex,&buf,&extent);
        if(same) {
            tex.origin=from;buf.layout.offset=masked ? bytes : 0;
            at1HalEncoderCopyTextureToBuffer(encoder,&tex,&buf,&extent);
        }
        auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=exact;color.loadOp=At1HalLoadOp_Load;color.storeOp=At1HalStoreOp_Store;
        auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=hardware;depth.depthLoadOp=At1HalLoadOp_Load;depth.depthStoreOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount=1;desc.colorAttachments=&color;desc.depthStencilAttachment=&depth;
        const auto render=at1HalEncoderBeginRenderPass(encoder,&desc);
        at1HalRenderPassSetPipeline(render,pipeline);
        at1HalRenderPassSetBindGroup(render,0,group,0,nullptr);
        at1HalRenderPassSetScissorRect(render,to.x,to.y,extent.width,extent.height);
        at1HalRenderPassDraw(render,3,1,0,0);
        at1HalRenderPassEnd(render);at1HalRenderPassRelease(render);at1HalBindGroupRelease(group);
        return true;
    }
    static void end_transfer_pass(At1HalComputePass &pass) {
        if(!pass) return;
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);pass=nullptr;
    }
public:
    // Local transfers reinterpret raw bits, including between depth and
    // color. CT16 and CT16S share canonical RGBA5551 in native textures;
    // CT24 writes RGB only, leaving the destination alpha in place.
    // The same surface uses GPU scratch to preserve overlap semantics.
    // Non-identity charts can require a different sample at the destination.
    bool copy_resident_color(At1HalEncoder encoder,At1HalComputePass &pass,
                             At1HalTexture destination,const Layout &dst,
                             At1HalQueue queue,At1HalBuffer scratch,std::uint64_t scratch_bytes,
                             const unsigned *read,const unsigned *write,unsigned scale,
                             const std::bitset<512> &reads,const std::bitset<512> &writes) {
        const auto rgb5=[](unsigned psm) { return psm==2u || psm==10u; };
        const bool from_depth=transfer_depth_mask(read[2])!=0;
        if((!transfer_color(read[2]) && !from_depth) || !transfer_color(write[2]) ||
           write[7]>3u || !dst.valid() || dst.fpsm!=write[2] ||
           !bounds_copy_plane(dst,dst.fbp,write,scale)) return false;
        const bool byte_copy=!write[7] && ((!read[2] && !write[2]) || (rgb5(read[2]) && rgb5(write[2])));
        const auto identity=[](const Layout &layout) {
            return (layout.x_projection==0 || layout.x_projection==0x3f800000u) &&
                   layout.width==layout.logical_w*layout.scale && layout.height==layout.logical_h*layout.scale;
        };
        if(!identity(dst)) return false;
        const auto *source=exact_copy_source(read,scale,reads);
        if(!source || !destination || !identity(source->layout) ||
           !(at1HalTextureGetUsage(from_depth?source->depth:source->color)&At1HalTextureUsage_CopySrc) ||
           !(at1HalTextureGetUsage(destination)&At1HalTextureUsage_CopyDst)) return false;
        const bool in_place=!from_depth && source->color==destination;
        if(!in_place && (reads&writes).any()) return false;
        const At1HalExtent3D extent{read[5]*scale,read[6]*scale,1};
        // WebGPU buffer rows must be 256-byte aligned. Bound the footprint
        // to the copy region, never the scanout fields that follow it.
        const auto row_bytes=(extent.width*4u+255u)&~255u;
        if(in_place && (!scratch || std::uint64_t(row_bytes)*extent.height>scratch_bytes)) return false;
        const auto destination_pages=plane_pages(dst,false);
        const Surface *owned_destination=nullptr;
        for(const auto &[key,s]:surfaces_) {
            if(s.layout.depth && (s.depth_pages&destination_pages).any()) return false;
            if(!s.layout.color || (s.color_pages&destination_pages).none()) continue;
            if(owned_destination || s.color!=destination || (in_place && &s!=source) || s.color_excluded ||
               s.layout.fbp!=dst.fbp || s.layout.fbw!=dst.fbw || s.layout.fpsm!=dst.fpsm ||
               s.layout.logical_w!=dst.logical_w || s.layout.logical_h!=dst.logical_h ||
               s.layout.width!=dst.width || s.layout.height!=dst.height || s.layout.scale!=dst.scale ||
               s.layout.x_projection!=dst.x_projection) return false;
            owned_destination=&s;
        }
        if(!owned_destination) return false;
        if(!byte_copy)
            return copy_converted_color(encoder,pass,queue,*source,*owned_destination,read,write,scale,extent,scratch,row_bytes);
        end_transfer_pass(pass);
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture=source->color;
        from.origin={read[3]*scale,read[4]*scale,0};
        to.texture=destination;
        to.origin={write[3]*scale,write[4]*scale,0};
        if(in_place) {
            auto buffer=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            buffer.buffer=scratch;
            buffer.layout={0,row_bytes,extent.height};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&buffer,&extent);
            at1HalEncoderCopyBufferToTexture(encoder,&buffer,&to,&extent);
        } else {
            at1HalEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
        }
        return true;
    }
    // Local copies use the exact integer attachment. Depth32Float subrect
    // copies are not portable, and hardware depth must derive from the raw
    // word actually written, including preserved lanes on masked imports.
    template<class BeforeWrite>
    bool copy_resident_depth(At1HalEncoder encoder,At1HalComputePass &pass,
                           At1HalTexture destination,At1HalTextureView exact,At1HalTextureView hardware,const Layout &dst,
                           At1HalQueue queue,At1HalBuffer tables,At1HalBuffer scratch,std::uint64_t scratch_bytes,
                           const unsigned *read,const unsigned *write,unsigned scale,
                           const std::bitset<512> &reads,const std::bitset<512> &writes,BeforeWrite before_write) {
        const auto source_mask=transfer_depth_mask(read[2]),destination_mask=transfer_depth_mask(write[2]);
        const bool from_color=transfer_color(read[2]);
        if((!source_mask && !from_color) || !destination_mask || write[7]>3u || !dst.valid() ||
           dst.zpsm!=write[2] || !bounds_copy_plane(dst,dst.zbp,write,scale) || !destination || !exact || !hardware)
            return false;
        const bool byte_copy=source_mask==0xffffffffu && destination_mask==0xffffffffu && !write[7];
        const auto identity=[](const Layout &l) {
            return (l.x_projection==0 || l.x_projection==0x3f800000u) &&
                   l.width==l.logical_w*l.scale && l.height==l.logical_h*l.scale;
        };
        const auto *source=exact_copy_source(read,scale,reads);
        if(!source || !identity(source->layout) || !identity(dst) ||
           !(at1HalTextureGetUsage(from_color?source->color:source->depth)&At1HalTextureUsage_CopySrc) ||
           !(at1HalTextureGetUsage(destination)&At1HalTextureUsage_CopyDst)) return false;
        const bool same=!from_color && source->depth==destination;
        if(!same && (reads&writes).any()) return false;
        const At1HalExtent3D extent{read[5]*scale,read[6]*scale,1};
        const auto row_bytes=(extent.width*4u+255u)&~255u;
        if(same && (!scratch || std::uint64_t(row_bytes)*extent.height>scratch_bytes)) return false;
        const auto destination_pages=plane_pages(dst,true);
        bool owned_destination=false;
        for(const auto &[key,s]:surfaces_) {
            if(s.layout.color && (s.color_pages&destination_pages).any()) return false;
            if(!s.layout.depth || (s.depth_pages&destination_pages).none()) continue;
            if(owned_destination || s.depth!=destination || (same && &s!=source) || s.depth_excluded ||
               s.layout.zbp!=dst.zbp || s.layout.fbw!=dst.fbw || s.layout.zpsm!=dst.zpsm ||
               s.layout.logical_w!=dst.logical_w || s.layout.logical_h!=dst.logical_h ||
               s.layout.width!=dst.width || s.layout.height!=dst.height || s.layout.scale!=dst.scale ||
               s.layout.x_projection!=dst.x_projection) return false;
            owned_destination=true;
        }
        if(!owned_destination) return false;
        // Reinterpret the native source for direction or format changes.
        // Snapshot the source on alias and the destination only to preserve
        // masked-off lanes. Write integer and float depth together.
        if(!byte_copy)
            return copy_sampled_depth(encoder,pass,*source,destination,exact,hardware,queue,scratch,scratch_bytes,
                                     read,write,scale,extent,row_bytes,source_mask,destination_mask,before_write);
        end_transfer_pass(pass);
        before_write();
        auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT,to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture=source->depth;from.origin={read[3]*scale,read[4]*scale,0};
        to.texture=destination;to.origin={write[3]*scale,write[4]*scale,0};
        if(same) {
            auto buffer=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            buffer.buffer=scratch;buffer.layout={0,row_bytes,extent.height};
            at1HalEncoderCopyTextureToBuffer(encoder,&from,&buffer,&extent);
            at1HalEncoderCopyBufferToTexture(encoder,&buffer,&to,&extent);
        } else {
            at1HalEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
        }
        auto layout=dst;layout.partial=false;
        import_float_depth(encoder,queue,tables,layout,exact,hardware,nullptr,
                           {to.origin.x,to.origin.y,extent.width,extent.height},true);
        return true;
    }
    // Read one fully covered native cell into linear copy scratch. Only
    // its own color or integer-depth bits belong to this transfer.
    // Aliased producers and packed exclusions still use ordered export.
    bool copy_plane_to_scratch(At1HalEncoder encoder,At1HalComputePass &pass,
                               At1HalQueue queue,At1HalBuffer scratch,At1HalBuffer tables,
                               const unsigned *read,unsigned samples,
                               const std::bitset<512> &pages) {
        if(!copy_plane_pipeline_) return false;
        const auto *source=exact_copy_source(read,samples,pages);
        if(!source) return false;
        const auto x=read[3], y=read[4], w=read[5], h=read[6], psm=read[2];
        const auto &l=source->layout;
        const std::array<std::uint32_t,16> values{x,y,w,h,0,l.logical_w,l.logical_h,l.width,l.height,l.scale,l.x_projection,psm};
        At1HalBindGroupEntry e[5];
        for(unsigned i=0;i<5;++i) {e[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;e[i].binding=i;e[i].size=AT1_HAL_WHOLE_SIZE;}
        const bool depth=transfer_depth_mask(psm)!=0;
        e[0].buffer=scratch;e[1].buffer=tables;e[2].textureView=depth ? empty_color_ : source->color_view;
        e[3].textureView=depth ? source->depth_view : empty_depth_;
        params_.upload(device_,queue,values).bind(e[4]);
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;gd.entryCount=5;gd.entries=e;
        const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        if(!group) return false;
        if(!pass) {
            auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
            desc.label={"copy native attachment to transfer scratch",42};
            pass=at1HalEncoderBeginComputePass(encoder,&desc);
        }
        at1HalComputePassSetPipeline(pass,copy_plane_pipeline_);
        at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(w*samples+7)/8,(h*samples+7)/8,1);
        at1HalBindGroupRelease(group);
        return true;
    }
    bool export_dirty(At1HalEncoder encoder,At1HalQueue queue,At1HalBuffer memory,At1HalBuffer tables,
                      const std::bitset<512> *required_pages = nullptr,
                      std::bitset<512> *written_pages = nullptr) {
        if(!pipeline_ || !has_dirty_planes()) return false;
        struct Export { Surface *surface; Layout layout; std::uint64_t order; };
        std::vector<Export> ordered;
        for(auto &[key,s]:surfaces_) {
            const auto append=[&](bool depth,std::uint64_t order) {
                auto layout=s.layout;
                layout.color=!depth;layout.depth=depth;
                ordered.push_back({&s,layout,order});
            };
            if(s.color_dirty) append(false,s.color_order);
            if(s.depth_dirty) append(true,s.depth_order);
        }
        if(required_pages) {
            // Each export writes its entire plane. If A shares a page with
            // B, B cannot be delayed past A: it could replay older words
            // later. Grow the entire dirty alias component before sorting,
            // then leave every disjoint component native.
            auto connected=*required_pages;
            const auto pages=[](const Export &e)->const std::bitset<512>& {
                return e.layout.depth ? e.surface->depth_pages : e.surface->color_pages;
            };
            std::bitset<512> prev;
            do {
                prev=connected;
                for(const auto &item:ordered)
                    if((connected&pages(item)).any()) connected|=pages(item);
            } while(connected!=prev);
            std::erase_if(ordered,[&](const Export &item) {return (connected&pages(item)).none();});
        }
        // Different formats and color/depth layouts may alias packed words.
        // Publishing a pair at its latest member's order replays its older
        // member after intervening writers; each plane has its own frontier.
        std::sort(ordered.begin(),ordered.end(),[](const Export &a,const Export &b){return a.order<b.order;});
        if(ordered.empty())return false;
        auto dispatch=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;
        dispatch.label={"native packed memory export",27};
        const auto pass=at1HalEncoderBeginComputePass(encoder,&dispatch);
        at1HalComputePassSetPipeline(pass,pipeline_);
        for(std::size_t i=0;i<ordered.size();++i) {
            const auto &item=ordered[i];
            auto &s=*item.surface;
            auto l=item.layout;
            // Consecutive planes of the same surface use one source grid.
            // A shared page needs two ordered dispatches even if the texture
            // views differ: two invocations could address the same GS word.
            if(i+1<ordered.size() && ordered[i+1].surface==&s && (s.color_pages & s.depth_pages).none()) {
                l.color=l.depth=true;
                ++i;
            }
            const std::array<std::uint32_t,16> values{l.fbp,l.fbw,l.fpsm,l.zbp,l.zpsm,
                l.logical_w,l.logical_h,l.width,l.height,l.scale,l.x_projection,unsigned(l.color),unsigned(l.depth)};
            At1HalBindGroupEntry e[5];
            for(unsigned i=0;i<5;++i) {e[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;e[i].binding=i;e[i].size=AT1_HAL_WHOLE_SIZE;}
            e[0].buffer=memory;e[1].buffer=tables;e[2].textureView=l.color ? s.color_view : empty_color_;
            e[3].textureView=l.depth ? s.depth_view : empty_depth_;
            params_.upload(device_,queue,values).bind(e[4]);
            auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;gd.entryCount=5;gd.entries=e;
            const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
            at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
            at1HalComputePassDispatchWorkgroups(pass,(l.logical_w*l.scale+7)/8,(l.logical_h*l.scale+7)/8,1);
            at1HalBindGroupRelease(group);
            if(written_pages) {
                if(l.color) *written_pages |= s.color_pages;
                if(l.depth) *written_pages |= s.depth_pages;
            }
            if(l.color) set_dirty(s.color_dirty,false);
            if(l.depth) set_dirty(s.depth_dirty,false);
        }
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        return true;
    }
    void import_complete(At1HalEncoder encoder,At1HalQueue queue,At1HalBuffer memory,At1HalBuffer tables,
                         const Layout &l,At1HalTextureView color,At1HalTextureView integer,At1HalTextureView depth) {
        const std::array<std::uint32_t,16> values{l.fbp,l.fbw,l.fpsm,l.zbp,l.zpsm,l.logical_w,l.logical_h,
            l.width,l.height,l.scale,l.x_projection};
        At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        entries[0].binding=0;entries[0].buffer=memory;entries[0].size=AT1_HAL_WHOLE_SIZE;
        entries[1].binding=1;entries[1].buffer=tables;entries[1].size=AT1_HAL_WHOLE_SIZE;
        entries[2].binding=4;params_.upload(device_,queue,values).bind(entries[2]);
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=complete_import_layout_;gd.entryCount=3;gd.entries=entries;
        const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        At1HalRenderPassColorAttachment colors[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        colors[0].view=color;colors[1].view=integer;
        for(auto &target:colors) {target.loadOp=At1HalLoadOp_Clear;target.storeOp=At1HalStoreOp_Store;}
        auto z=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;z.view=depth;
        z.depthLoadOp=At1HalLoadOp_Clear;z.depthClearValue=0;z.depthStoreOp=At1HalStoreOp_Store;
        auto pass_desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;pass_desc.colorAttachmentCount=2;
        pass_desc.colorAttachments=colors;pass_desc.depthStencilAttachment=&z;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&pass_desc);
        at1HalRenderPassSetPipeline(pass,complete_import_pipeline_);at1HalRenderPassSetBindGroup(pass,0,group,0,nullptr);
        at1HalRenderPassDraw(pass,3,1,0,0);at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
        at1HalBindGroupRelease(group);
    }
    void import_surface(At1HalEncoder encoder,At1HalQueue queue,At1HalBuffer memory,At1HalBuffer tables,
                        const Layout &l,At1HalTextureView color,At1HalTextureView depth,
                        At1HalTextureView before_color,At1HalTextureView before_depth,const Coverage *coverage,ImportRect rect) {
        if(!l.valid() || !import_pipeline_ || !color || !depth || !rect.width || !rect.height) return;
        const std::array<std::uint32_t,16> values{l.fbp,l.fbw,l.fpsm,l.zbp,l.zpsm,l.logical_w,l.logical_h,
            l.width,l.height,l.scale,l.x_projection,unsigned(l.color),unsigned(l.depth),coverage?rect.x:l.first_byte,coverage?rect.y:l.last_byte,
            coverage?2u:unsigned(l.partial)};
        At1HalBindGroupEntry e[8];
        for(unsigned i=0;i<8;++i){e[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;e[i].binding=i;e[i].size=AT1_HAL_WHOLE_SIZE;}
        e[0].buffer=memory;e[1].buffer=tables;e[2].textureView=color;e[3].textureView=depth;params_.upload(device_,queue,values).bind(e[4]);
        e[5].buffer=coverage?coverage->buffer(device_,queue):empty_coverage_;e[6].textureView=before_color;e[7].textureView=before_depth;
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=import_layout_;gd.entryCount=8;gd.entries=e;
        const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        at1HalComputePassSetPipeline(pass,import_pipeline_);at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(rect.width+7)/8,(rect.height+7)/8,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        at1HalBindGroupRelease(group);
    }
    void import_float_depth(At1HalEncoder encoder,At1HalQueue queue,At1HalBuffer tables,
                            const Layout &l,At1HalTextureView integer,At1HalTextureView target,
                            const Coverage *coverage,ImportRect region,bool preserve_outside=false) {
        if(!region.width || !region.height)return;
        if(!depth_import_pipeline_) {
            std::string source=R"WGSL(
struct Params { a: array<vec4<u32>, 4>, }
@group(0) @binding(0) var source:texture_2d<u32>;
@group(0) @binding(1) var<storage,read> tables:array<u32>;
@group(0) @binding(2) var<storage,read> coverage:array<u32>;
@group(0) @binding(3) var<uniform> params:Params;
)WGSL";
            const std::string_view common=shader;
            const auto start=common.find("fn p(");
            source+=common.substr(start,common.find("fn store(")-start);
            source+=source_projection;
            source+=attachment_raster;
            source+=coverage_lookup;
            source+=R"WGSL(
@fragment fn fragment(@builtin(position) pxy:vec4<f32>)->@builtin(frag_depth) f32 {
    if(p(15u)!=0u) {
        let source_cell=projected_source(pxy.xy);
        let chart=vec2<f32>(f32(p(5u)),f32(p(6u)));
        if(any(source_cell<vec2<f32>(0.0)) || any(source_cell>=chart)) {discard;}
        let cell=vec2<u32>(source_cell*f32(p(9u)))/p(9u);
        let a=address(p(4u),p(3u),p(1u),cell.x,cell.y);
        if(p(15u)==2u) {
            if(((covered_word(a.word)>>a.shift)&a.mask)==0u) {discard;}
        } else {
            let za=a.word*4u+a.shift/8u;
            let zb=select(4u,2u,a.mask==65535u);
            if(za>=p(14u) || za+zb<=p(13u)) {discard;}
        }
    }
    return hardware_depth(textureLoad(source,vec2<i32>(pxy.xy),0).x);
}
)WGSL";
            std::array<At1HalBindGroupLayoutEntry,4> entries{};
            for(unsigned i=0;i<entries.size();++i) {
                entries[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;entries[i].binding=i;entries[i].visibility=At1HalShaderStage_Fragment;
            }
            entries[0].texture.sampleType=At1HalTextureSampleType_Uint;
            entries[0].texture.viewDimension=At1HalTextureViewDimension_2D;
            entries[1].buffer.type=entries[2].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
            entries[3].buffer.type=At1HalBufferBindingType_Uniform;
            auto ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=entries.size();ld.entries=entries.data();
            depth_import_layout_=at1HalDeviceCreateBindGroupLayout(device_,&ld);
            auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&depth_import_layout_;
            const auto layout=at1HalDeviceCreatePipelineLayout(device_,&pd);
            auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
            md.code = {source.data(),source.size()};
            const auto module=at1HalCompileShader(device_,&md);
            auto rd=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;rd.layout=layout;
            rd.vertex.module=module;rd.vertex.entryPoint={"vertex",6};
            auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint={"fragment",8};rd.fragment=&fragment;
            auto ds=AT1_HAL_DEPTH_STENCIL_STATE_INIT;ds.format=At1HalTextureFormat_Depth32Float;
            ds.depthWriteEnabled=At1HalOptionalBool_True;ds.depthCompare=At1HalCompareFunction_Always;rd.depthStencil=&ds;
            depth_import_pipeline_=at1HalDeviceCreateRenderPipeline(device_,&rd);
            at1HalShaderModuleRelease(module);at1HalPipelineLayoutRelease(layout);
        }
        std::array<At1HalBindGroupEntry,4> entries{};
        for(unsigned i=0;i<entries.size();++i) {
            entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;entries[i].size=AT1_HAL_WHOLE_SIZE;
        }
        entries[0].textureView=integer;entries[1].buffer=tables;
        entries[2].buffer=coverage?coverage->buffer(device_,queue):empty_coverage_;
        const std::array<std::uint32_t,16> values{l.fbp,l.fbw,l.fpsm,l.zbp,l.zpsm,l.logical_w,l.logical_h,
            l.width,l.height,l.scale,l.x_projection,unsigned(l.color),unsigned(l.depth),l.first_byte,l.last_byte,
            coverage?2u:unsigned(l.partial)};
        params_.upload(device_,queue,values).bind(entries[3]);
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=depth_import_layout_;gd.entryCount=entries.size();gd.entries=entries.data();
        const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        auto d=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;d.view=target;
        d.depthLoadOp=(coverage || l.partial || preserve_outside)?At1HalLoadOp_Load:At1HalLoadOp_Clear;
        d.depthClearValue=0;d.depthStoreOp=At1HalStoreOp_Store;
        auto rd=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;rd.depthStencilAttachment=&d;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&rd);
        at1HalRenderPassSetScissorRect(pass,region.x,region.y,region.width,region.height);
        at1HalRenderPassSetPipeline(pass,depth_import_pipeline_);at1HalRenderPassSetBindGroup(pass,0,group,0,nullptr);
        at1HalRenderPassDraw(pass,3,1,0,0);at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
        at1HalBindGroupRelease(group);
    }
    bool build_depth_sync(bool direct) {
        if (depth_sync_pipeline_[direct]) return true;
        std::string source=R"WGSL(
@group(0) @binding(0) var source:texture_depth_2d;
)WGSL";
        source+=direct ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,read_write>;
fn old_depth(at:vec2<i32>)->u32 { return textureLoad(output_depth,at).x; }
)WGSL" : R"WGSL(
@group(0) @binding(1) var before:texture_2d<u32>;
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn old_depth(at:vec2<i32>)->u32 { return textureLoad(before,at,0).x; }
)WGSL";
        source+=R"WGSL(
@compute @workgroup_size(8,8)
fn main(@builtin(global_invocation_id) id:vec3<u32>) {
    if(any(id.xy>=textureDimensions(output_depth))) {return;}
    let at=vec2<i32>(id.xy);let old=old_depth(at);let value=textureLoad(source,at,0);
    let unchanged=f32(min(old,0xffffffu))/16777216.0;
    let next=select(u32(clamp(round(value*16777216.0),0.0,16777215.0)),old,value==unchanged);
    textureStore(output_depth,at,vec4<u32>(next,0u,0u,0u));
}
)WGSL";
        At1HalBindGroupLayoutEntry e[3];for(unsigned i=0;i<3;++i){e[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;e[i].binding=i;e[i].visibility=At1HalShaderStage_Compute;}
        e[0].texture.sampleType=At1HalTextureSampleType_Depth;e[0].texture.viewDimension=At1HalTextureViewDimension_2D;
        e[1].texture.sampleType=At1HalTextureSampleType_Uint;e[1].texture.viewDimension=At1HalTextureViewDimension_2D;
        e[2].storageTexture.access=direct?At1HalStorageTextureAccess_ReadWrite:At1HalStorageTextureAccess_WriteOnly;
        e[2].storageTexture.format=At1HalTextureFormat_R32Uint;e[2].storageTexture.viewDimension=At1HalTextureViewDimension_2D;
        if(direct) e[1]=e[2];
        auto ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=direct?2:3;ld.entries=e;
        auto &binding=depth_sync_layout_[direct];
        binding=at1HalDeviceCreateBindGroupLayout(device_,&ld);
        if(!binding) return false;
        auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&binding;
        const auto layout=at1HalDeviceCreatePipelineLayout(device_,&pd);
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {source.data(),source.size()};const auto module=at1HalCompileShader(device_,&md);
        if(layout && module) {
            auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;cd.layout=layout;cd.compute.module=module;cd.compute.entryPoint={"main",4};
            cd.label=direct?At1HalStringView{"native authored depth in-place",AT1_HAL_STRLEN}:
                            At1HalStringView{"native authored depth snapshot",AT1_HAL_STRLEN};
            depth_sync_pipeline_[direct]=at1HalDeviceCreateComputePipeline(device_,&cd);
        }
        if(module) at1HalShaderModuleRelease(module);
        if(layout) at1HalPipelineLayoutRelease(layout);
        return depth_sync_pipeline_[direct]!=nullptr;
    }
    void discard_depth_sync(bool direct) {
        if(depth_sync_pipeline_[direct]) at1HalComputePipelineRelease(depth_sync_pipeline_[direct]);
        if(depth_sync_layout_[direct]) at1HalBindGroupLayoutRelease(depth_sync_layout_[direct]);
        depth_sync_pipeline_[direct]=nullptr;
        depth_sync_layout_[direct]=nullptr;
    }
    bool direct_depth_sync() const { return depth_sync_pipeline_[true]!=nullptr; }
    // Authored HSE/model depth is separate from the exact-Z owner. Each
    // invocation alone owns its exact destination cell; in-place loads never
    // observe a second invocation's store. Unchanged saturated cells keep
    // the full raw integer value, including bits outside the 24-bit grid.
    void sync_authored_depth(At1HalEncoder encoder,At1HalTextureView source,At1HalTextureView before,
                             At1HalTextureView target,std::uint32_t width,std::uint32_t height) {
        const bool direct=!before;
        if(!depth_sync_pipeline_[direct]) throw std::runtime_error("Native authored depth sync unavailable");
        At1HalBindGroupEntry e[3];for(unsigned i=0;i<3;++i){e[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;e[i].binding=i;}
        e[0].textureView=source;e[1].textureView=before;e[2].textureView=target;
        if(direct) e[1]=e[2];
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=depth_sync_layout_[direct];gd.entryCount=direct?2:3;gd.entries=e;
        const auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        if(!group) throw std::runtime_error("Native authored depth bindings unavailable");
        auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;desc.label=direct?At1HalStringView{"native authored depth in-place",AT1_HAL_STRLEN}:
                                                                    At1HalStringView{"native authored depth snapshot",AT1_HAL_STRLEN};
        const auto pass=at1HalEncoderBeginComputePass(encoder,&desc);
        at1HalComputePassSetPipeline(pass,depth_sync_pipeline_[direct]);at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(width+7)/8,(height+7)/8,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);at1HalBindGroupRelease(group);
    }
};

} // namespace ps2::gs::gpu::hw::native_memory
