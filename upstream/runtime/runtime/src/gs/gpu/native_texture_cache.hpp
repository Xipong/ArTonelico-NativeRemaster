#pragma once
// Native texture resources. Packed source memory is an import ABI; no material
// or fragment shader needs its addressing, CLUT or lifetime rules.
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <list>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <span>
#include <vector>
#include "native_texture_overlay.hpp"
#include "native_texture_versions.hpp"
#include "native_image_binding.hpp"

namespace ps2::gs::gpu::hw {

inline std::pair<unsigned,unsigned> source_texture_extent(const std::uint32_t *s) {
    const auto dimension=[](unsigned exponent,unsigned mode,std::uint32_t region) {
        auto size=1u<<std::min(exponent,11u);
        if(mode>=2u) {
            const auto lo=region&1023u,hi=(region>>16)&1023u;
            size=std::max(size,(mode==3u ? (lo|hi) : std::max(lo,hi))+1u);
        }
        return size;
    };
    return {dimension(s[15]&255u,(s[7]>>24)&3u,s[18]),dimension(s[15]>>8,(s[7]>>26)&3u,s[19])};
}

struct DecodedTexture {
    At1HalBuffer pixels{},levels{};
    std::uint64_t bytes{};
    std::uint32_t width{},height{},level_count{};
    ~DecodedTexture() {
        if(pixels)at1HalBufferRelease(pixels);
        if(levels)at1HalBufferRelease(levels);
    }
};

class TextureDecoder {
    struct Key {
        std::array<std::uint32_t,23> words{};
        bool operator==(const Key &)const=default;
    };
    struct Hash {
        std::size_t operator()(const Key &key)const {
            std::uint64_t h=1469598103934665603ull;
            for(auto word:key.words) {h^=word;h*=1099511628211ull;}
            return static_cast<std::size_t>(h);
        }
    };
    At1HalDevice device_{};
    At1HalQueue queue_{};
    At1HalBuffer memory_{},tables_{},clut_{},unused_palette_{},palette_scratch_{},latched_scratch_{};
    NativeParameterArena<64,At1HalBufferUsage_Storage> setups_;
    struct LevelEntry { At1HalBuffer buffer{}; std::uint64_t used{}; };
    std::map<std::array<std::uint32_t,32>,LevelEntry> level_buffers_;
    std::uint64_t level_clock_{};
    At1HalBindGroupLayout layout_{};
    At1HalPipelineLayout pipeline_layout_{};
    At1HalComputePipeline pipeline_{},palette_pipeline_{},finish_pipeline_{};
    NativeTextureOverlay overlay_;
    std::uint32_t samples_=1;
    std::uint64_t epoch_{},bytes_{},budget_evictions_{},revision_replacements_{};
    std::uint64_t packed_replacements_{},palette_replacements_{},overlay_replacements_{};
    struct Entry {
        std::shared_ptr<DecodedTexture> texture;
        std::list<Key>::iterator recent;
        std::uint64_t packed_revision, palette_revision;
        // Overlay revisions are a version of a single resident image, not
        // separate assets that should compete for space in the image LRU.
        std::vector<std::uint64_t> overlays;
        std::uint64_t used{};
    };
    std::list<Key> recent_;
    std::unordered_map<Key,Entry,Hash> cache_;
    struct OwnedEntry {
        std::shared_ptr<DecodedTexture> texture;
        std::uint64_t used{};
    };
    std::map<native_image::Texture::Key,OwnedEntry> owned_;
    std::uint64_t usage_clock_{},owned_bytes_{};
    std::uint64_t budget_=96ull<<20;

    static At1HalStringView text(const char *value) { return {value,std::strlen(value)}; }
    At1HalBuffer buffer(std::uint64_t bytes,At1HalBufferUsage usage,const void *initial=nullptr) {
        auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        desc.label=text("native decoded texture");
        desc.size=bytes;desc.usage=usage;desc.mappedAtCreation=initial!=nullptr;
        auto value=at1HalDeviceCreateBuffer(device_,&desc);
        if(!value)throw std::runtime_error("Cannot allocate native decoded texture");
        if(initial) {
            auto dst=at1HalBufferGetMappedRange(value,0,bytes);
            if(!dst) {at1HalBufferRelease(value);throw std::runtime_error("Cannot initialize native texture descriptor");}
            std::memcpy(dst,initial,bytes);at1HalBufferUnmap(value);
        }
        return value;
    }
    void clear_cache() {
        cache_.clear();recent_.clear();bytes_=0;
    }
    void make_room(std::uint64_t incoming) {
        while((!cache_.empty() || !owned_.empty()) && bytes_+owned_bytes_+incoming>budget_) {
            const auto native=std::min_element(owned_.begin(),owned_.end(),
                [](const auto &a,const auto &b){return a.second.used<b.second.used;});
            const auto packed=cache_.empty() ? cache_.end() : cache_.find(recent_.back());
            if(native!=owned_.end() && (packed==cache_.end() || native->second.used<packed->second.used)) {
                owned_bytes_-=native->second.texture->bytes;owned_.erase(native);
            } else {
                bytes_-=packed->second.texture->bytes;cache_.erase(packed);recent_.pop_back();
            }
            ++budget_evictions_;
        }
    }
    // Descriptors depend only on dimensions and mip count, not on source
    // address or palette generation. Cap the interned table; live textures
    // (and recorded bindings) retain their own immutable references.
    At1HalBuffer retain_levels(const std::array<std::uint32_t,32> &levels) {
        if(auto found=level_buffers_.find(levels);found!=level_buffers_.end()) {
            found->second.used=++level_clock_;
            at1HalBufferAddRef(found->second.buffer);
            return found->second.buffer;
        }
        constexpr std::size_t level_budget=64; // same maximum interned buffers
        if(level_buffers_.size()>=level_budget) {
            const auto oldest=std::min_element(level_buffers_.begin(),level_buffers_.end(),
                [](const auto &a,const auto &b) {return a.second.used<b.second.used;});
            at1HalBufferRelease(oldest->second.buffer);
            level_buffers_.erase(oldest);
        }
        auto &group=level_buffers_[levels];
        try {
            group={buffer(sizeof(levels),At1HalBufferUsage_Storage,levels.data()),++level_clock_};
        } catch(...) {
            level_buffers_.erase(levels);
            throw;
        }
        at1HalBufferAddRef(group.buffer);return group.buffer;
    }
    void clear_levels() {
        for(const auto &entry:level_buffers_)at1HalBufferRelease(entry.second.buffer);
        level_buffers_.clear();level_clock_=0;
    }

public:
    // This is cache ownership, not total GPU residency: in-flight draws can
    // still hold an evicted texture through their immutable references.
    struct CacheUsage {
        std::uint64_t bytes, budget_evictions, revision_replacements;
        std::uint64_t packed_replacements, palette_replacements, overlay_replacements;
    };
    CacheUsage cache_usage() const noexcept {
        return {bytes_+owned_bytes_, budget_evictions_, revision_replacements_,
                packed_replacements_, palette_replacements_, overlay_replacements_};
    }

    TextureDecoder()=default;
    TextureDecoder(const TextureDecoder &)=delete;
    TextureDecoder &operator=(const TextureDecoder &)=delete;
    ~TextureDecoder() {reset();}
    void reset() {
        clear_cache();clear_levels();epoch_=0;
        owned_.clear();owned_bytes_=usage_clock_=0;
        setups_.reset();overlay_.reset();
        if(latched_scratch_)at1HalBufferRelease(std::exchange(latched_scratch_,nullptr));
        if(palette_scratch_)at1HalBufferRelease(palette_scratch_);
        if(unused_palette_)at1HalBufferRelease(unused_palette_);
        if(queue_)at1HalQueueRelease(queue_);
        unused_palette_=palette_scratch_=nullptr;queue_=nullptr;
        if(pipeline_)at1HalComputePipelineRelease(pipeline_);
        if(palette_pipeline_)at1HalComputePipelineRelease(palette_pipeline_);
        if(finish_pipeline_)at1HalComputePipelineRelease(finish_pipeline_);
        if(pipeline_layout_)at1HalPipelineLayoutRelease(pipeline_layout_);
        if(layout_)at1HalBindGroupLayoutRelease(layout_);
        pipeline_={};palette_pipeline_={};finish_pipeline_={};pipeline_layout_={};layout_={};device_={};
    }
    bool init(At1HalDevice device,At1HalBuffer memory,At1HalBuffer tables,At1HalBuffer clut,std::uint32_t scale,
              std::span<const std::uint32_t> source_tables,bool discrete_adapter=false) {
        // Battle materials alternate between more decoded images than fit in 96 MiB.
        // Allocate on demand and keep a bounded working set on dedicated GPUs.
        budget_=(discrete_adapter ? 256ull : 96ull)<<20;
        if(device_==device && pipeline_) {
            const auto samples=std::max(1u,scale*scale);
            if(memory_!=memory || tables_!=tables || clut_!=clut || samples_!=samples) {
                clear_cache();epoch_=0;
            }
            memory_=memory;tables_=tables;clut_=clut;samples_=samples;return true;
        }
        reset();device_=device;memory_=memory;tables_=tables;clut_=clut;samples_=std::max(1u,scale*scale);
        if(!overlay_.init(device,source_tables))return false;
        queue_=at1HalDeviceGetQueue(device);
        // The direct palette path is not taken with this zeroed placeholder.
        // A binding is still required by the common pipeline layout.
        unused_palette_=buffer(sizeof(std::uint32_t),At1HalBufferUsage_Storage);
        std::array<At1HalBindGroupLayoutEntry,7> entries{};
        for(unsigned i=0;i<entries.size();++i) {
            entries[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;entries[i].binding=i;
            entries[i].visibility=At1HalShaderStage_Compute;
            entries[i].buffer.type=(i==4 || i==6)?At1HalBufferBindingType_Storage:At1HalBufferBindingType_ReadOnlyStorage;
        }
        auto ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entries=entries.data();ld.entryCount=entries.size();layout_=at1HalDeviceCreateBindGroupLayout(device_,&ld);
        auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&layout_;
        pipeline_layout_=at1HalDeviceCreatePipelineLayout(device_,&pd);
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = text(shader());
        auto module=at1HalCompileShader(device_,&md);
        if(!module)return false;
        auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.label=text("native texture import");cd.layout=pipeline_layout_;
        cd.compute.module=module;cd.compute.entryPoint=text("import_source_texels");
        pipeline_=at1HalDeviceCreateComputePipeline(device_,&cd);
        cd.compute.entryPoint=text("import_source_palette");palette_pipeline_=at1HalDeviceCreateComputePipeline(device_,&cd);
        cd.compute.entryPoint=text("finish_native_texture");finish_pipeline_=at1HalDeviceCreateComputePipeline(device_,&cd);
        at1HalShaderModuleRelease(module);
        return pipeline_ && palette_pipeline_ && finish_pipeline_ && queue_;
    }
    // Source-owned texels are decoded once per immutable image/palette value.
    // Mapped creation uploads the complete result without a packed IMAGE,
    // swizzle dispatch, CLUT dispatch, page proof or native-overlay import.
    std::shared_ptr<DecodedTexture> acquire(const native_image::Texture &source) {
        const auto key=source.key();
        if(auto it=owned_.find(key);it!=owned_.end()) {
            it->second.used=++usage_clock_;return it->second.texture;
        }
        std::array<std::uint32_t,32> levels{};
        std::vector<std::uint32_t> pixels;
        unsigned tiles=0;
        for(unsigned i=0;i<source.levels;++i) {
            const auto w=std::max(1u,(source.width+(1u<<i)-1)>>i);
            const auto h=std::max(1u,(source.height+(1u<<i)-1)>>i);
            auto decoded=native_image::decode(*source.images[i],source.palette.get(),
                std::uint64_t(source.texa&255u)|(std::uint64_t((source.texa>>8)&255u)<<32),
                source.aem,w,h,source.palette_format,source.palette_first);
            if(!decoded)throw std::runtime_error("Incomplete native image resource");
            tiles+=((w+7)/8)*((h+7)/8);
            levels[i*4]=static_cast<unsigned>(pixels.size());levels[i*4+1]=w;levels[i*4+2]=h;levels[i*4+3]=tiles;
            pixels.insert(pixels.end(),decoded->begin(),decoded->end());
        }
        for(unsigned i=source.levels;i<8;++i)std::copy_n(levels.data(),4,levels.data()+i*4);
        auto value=std::make_shared<DecodedTexture>();
        value->width=source.width;value->height=source.height;value->level_count=source.levels;
        value->bytes=pixels.size()*4+sizeof levels;
        value->levels=retain_levels(levels);
        value->pixels=buffer(pixels.size()*4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc,pixels.data());
        make_room(value->bytes);
        owned_.emplace(key,OwnedEntry{value,++usage_clock_});owned_bytes_+=value->bytes;
        return value;
    }

    // Dedicated scratch cannot alias a live local transfer or scanout.
    // Each gather is consumed by its CLUT dispatch before the next gather.
    At1HalBuffer gather_latched(At1HalEncoder encoder,At1HalComputePass &pass,
                             At1HalBuffer records,unsigned first,unsigned count,
                             std::span<const native_memory::NativePlane> planes) {
        constexpr unsigned capacity=texture_import::clut_submit_capacity;
        if(!pipeline_ || !count || count>capacity || planes.empty()) return nullptr;
        if(!latched_scratch_)latched_scratch_=buffer(capacity*256u*4u,At1HalBufferUsage_Storage);
        if(!pass)pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        overlay_.gather_latched(pass,tables_,records,memory_,latched_scratch_,first,count,samples_,planes);
        return latched_scratch_;
    }
    // The ordered renderer calls this outside a pass. Returned buffers are
    // immutable until their last native draw has completed; WGPU command refs
    // retain them even when a later source-memory generation evicts the cache.
    std::shared_ptr<DecodedTexture> decode(At1HalEncoder enc,const std::uint32_t *setup,std::uint64_t epoch,
                                         std::span<const native_memory::NativePlane> native_sources={}) {
        return decode(enc,setup,epoch,native_sources,[] {});
    }

    // The caller closes an overlapping render pass before recording an import.
    template<class BeforeImport>
    std::shared_ptr<DecodedTexture> decode(At1HalEncoder enc,const std::uint32_t *setup,std::uint64_t epoch,
                                         std::span<const native_memory::NativePlane> native_sources,BeforeImport before_import,
                                         std::uint64_t packed_revision=0,texture_import::PaletteIdentity palette={},
                                         bool trace_replacements=false) {
        if(!pipeline_ || !setup)throw std::runtime_error("Native texture importer is not initialized");
        if(epoch_!=epoch) {clear_cache();epoch_=epoch;}
        // Key the immutable RGBA import, not the material which draws it. In
        // particular each tile of an atlas can have a different CLAMP window
        // and still import exactly the same contiguous texels, in every mip.
        const auto [width,height]=source_texture_extent(setup);
        const auto level_count=std::min(7u,1u+((setup[52]>>1)&7u));
        const auto psm=setup[14];
        const bool direct_palette=(setup[41]&128u)!=0;
        const bool four=psm==0x14u || psm==0x24u || psm==0x2cu;
        const bool latched=!direct_palette && (four || psm==0x13u || psm==0x1bu);
        if(!latched) palette={};
        const bool texa=!direct_palette && (psm==1 || psm==0x31 || psm==2 || psm==10 || psm==0x32 || psm==0x3a || (latched && setup[16]>1));
        Key key;unsigned next=0;
        for(unsigned i=25;i<30;++i)key.words[next++]=setup[i]; // exact packed texel address layout
        key.words[next++]=psm;key.words[next++]=width;key.words[next++]=height;
        key.words[next++]=level_count;
        for(unsigned i=1;i<level_count;++i)key.words[next++]=setup[52+i];
        key.words[15]=direct_palette;key.words[16]=direct_palette ? setup[44] : 0;
        key.words[17]=palette.canonical ? palette.cbp : latched ? setup[22] : 0;
        key.words[18]=latched ? setup[16] : 0;
        key.words[19]=latched && four ? (setup[17]&15u) : 0;
        key.words[20]=texa ? setup[20] : 0;key.words[21]=texa ? (setup[0]&32768u) : 0;
        key.words[22]=palette.canonical; // CBP domain must not alias the physical-slot domain
        if(auto found=cache_.find(key);found!=cache_.end()) {
            const auto &entry=found->second;
            const bool same_overlays=std::equal(entry.overlays.begin(),entry.overlays.end(),
                native_sources.begin(),native_sources.end(),
                [](std::uint64_t revision,const auto &plane) {return revision==plane.revision;});
            if(entry.packed_revision==packed_revision && entry.palette_revision==palette.revision && same_overlays) {
                recent_.splice(recent_.begin(),recent_,found->second.recent);
                found->second.used=++usage_clock_;
                return found->second.texture;
            }
            // Old images are still available to frozen and recorded draws.
            // The next live lookup names the currently ordered source only.
            if (trace_replacements) {
                packed_replacements_ += entry.packed_revision != packed_revision;
                palette_replacements_ += entry.palette_revision != palette.revision;
                overlay_replacements_ += !same_overlays;
            }
            bytes_-=found->second.texture->bytes;
            recent_.erase(found->second.recent);
            cache_.erase(found);
            ++revision_replacements_;
        }
        const bool finish_inline=native_sources.empty();
        const bool overlay_palette=direct_palette && !finish_inline;
        // CT32 and Z32 already have their final word representation even
        // after ordered alias overlays. Other formats still need conversion.
        const bool finish_after=!finish_inline && (direct_palette || (setup[14]!=0u && setup[14]!=0x30u));
        before_import();
        std::array<std::uint32_t,64> state{};std::copy_n(setup,60,state.data());state[60]=samples_;
        state[61]=level_count;
        state[62]=finish_inline;
        std::array<std::uint32_t,32> levels{};
        std::uint32_t words=0,tiles=0;
        for(unsigned level=0;level<8;++level) {
            if(level>=state[61]) {std::copy_n(levels.data(),4,levels.data()+level*4);continue;}
            const auto divisor=1u<<level;
            const auto w=std::max(1u,(width+divisor-1u)>>level),h=std::max(1u,(height+divisor-1u)>>level);
            tiles+=((w+7u)/8u)*((h+7u)/8u);
            levels[level*4]=words;levels[level*4+1]=w;levels[level*4+2]=h;levels[level*4+3]=tiles;
            words+=w*h;
        }
        const auto columns=(width+7u)/8u;
        const At1HalExtent3D grid{columns,(tiles+columns-1u)/columns,1};
        const std::uint64_t pixels_bytes=std::uint64_t(words)*4;
        const std::uint64_t bytes=pixels_bytes+sizeof(levels);
        make_room(bytes);
        auto value=std::make_shared<DecodedTexture>();value->bytes=bytes;
        value->width=width;value->height=height;value->level_count=state[61];
        const auto descriptor=setups_.upload(device_,queue_,state);
        value->levels=retain_levels(levels);
        value->pixels=buffer(pixels_bytes,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc);
        // Unlatched aliased palettes are temporary. Import writes all 256
        // entries, then overlays and finish consume them in this same pass.
        // Neither a material nor a frozen/motion draw binds this scratch.
        if(overlay_palette && !palette_scratch_)palette_scratch_=buffer(1024,At1HalBufferUsage_Storage);
        const std::array<At1HalBuffer,7> buffers{memory_,tables_,clut_,nullptr,value->pixels,value->levels,
            overlay_palette?palette_scratch_:unused_palette_};
        std::array<At1HalBindGroupEntry,7> entries{};
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;entries[i].buffer=buffers[i];entries[i].size=AT1_HAL_WHOLE_SIZE;}
        descriptor.bind(entries[3]);
        auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;gd.entries=entries.data();gd.entryCount=entries.size();
        auto group=at1HalDeviceCreateBindGroup(device_,&gd);
        if(!group)throw std::runtime_error("Cannot bind native texture import");
        auto pass=at1HalEncoderBeginComputePass(enc,nullptr);
        at1HalComputePassSetPipeline(pass,pipeline_);at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,grid.width,grid.height,1);
        if(overlay_palette) {
            at1HalComputePassSetPipeline(pass,palette_pipeline_);
            at1HalComputePassDispatchWorkgroups(pass,4,1,1);
        }
        // Every phase binds the imported buffers as storage and reads a fixed
        // source generation. No draw/transfer interleaves with the overlays.
        // The forward swizzle table is already bound to the importer. It
        // has the same word layout the ordered overlay reads.
        overlay_.apply(pass,tables_,descriptor,value->levels,value->pixels,
            overlay_palette?palette_scratch_:nullptr,native_sources,grid);
        if(finish_after) {
            at1HalComputePassSetPipeline(pass,finish_pipeline_);
            at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
            at1HalComputePassDispatchWorkgroups(pass,grid.width,grid.height,1);
        }
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);at1HalBindGroupRelease(group);
        std::vector<std::uint64_t> overlays;
        overlays.reserve(native_sources.size());
        for(const auto &plane:native_sources)overlays.push_back(plane.revision);
        const auto recent=recent_.insert(recent_.begin(),key);
        try {cache_.emplace(key,Entry{value,recent,packed_revision,palette.revision,std::move(overlays),++usage_clock_});}
        catch(...) {recent_.erase(recent);throw;}
        bytes_+=bytes;return value;
    }
    static const char *shader() {
        static const std::string source=std::string{R"AT1_TEX(
// Resource import only: source addressing and palette expansion terminate here.
@group(0) @binding(0) var<storage,read> vram:array<u32>;
@group(0) @binding(1) var<storage,read> tables:array<u32>;
@group(0) @binding(2) var<storage,read> clut:array<u32>;
@group(0) @binding(3) var<storage,read> setups:array<u32>;
@group(0) @binding(4) var<storage,read_write> pixels:array<u32>;
@group(0) @binding(5) var<storage,read> levels:array<vec4<u32>>;
@group(0) @binding(6) var<storage,read_write> palette:array<u32>;
const CLUT_ENTRIES:u32=512u;
const F_AEM:u32=32768u;
struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}
struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}
struct Tex {
    tf: Fmt,
    tpsm: u32,
    cpsm: u32,
    csa: u32,
    cbase: u32,  // first palette entry of this texture: 512 per slot, plus 16 per palette offset for 4-bit textures
    direct_cbp: u32,
    ta0: u32,
    ta1: u32,
    aem: bool,
}
struct Axis {
    lo: u32,    // x: position inside the page (column); y: the table row, already shifted by the page width
    page: u32,  // x: byte offset of the page column; y: the memory base plus the byte offset of the page row
}
fn load_tex(b: u32) -> Tex {
    var t: Tex;
    t.tf = Fmt(setups[b + 25u], setups[b + 26u], setups[b + 27u], setups[b + 28u], setups[b + 29u]);
    t.tpsm = setups[b + 14u];
    t.cpsm = setups[b + 16u];
    t.csa = setups[b + 17u];
    t.cbase = setups[b + 22u] * CLUT_ENTRIES;
    t.direct_cbp = select(0xffffffffu, setups[b + 44u], (setups[b + 41u] & 128u) != 0u);
    if (t.tpsm == 0x14u || t.tpsm == 0x24u || t.tpsm == 0x2Cu) {
        t.cbase += (t.csa & 15u) * 16u;
    }
    t.ta0 = setups[b + 20u] & 0xFFu;
    t.ta1 = (setups[b + 20u] >> 8u) & 0xFFu;
    t.aem = (setups[b] & F_AEM) != 0u;
    return t;
}
fn axis_x(t: Tex, x: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    return Axis(x & ((1u << pws) - 1u), (x >> pws) * 8192u);
}
fn axis_y(t: Tex, y: u32) -> Axis {
    let pws = t.tf.bits & 15u;
    let phs = (t.tf.bits >> 4u) & 15u;
    return Axis((y & ((1u << phs) - 1u)) << pws, t.tf.base + (y >> phs) * t.tf.per_row * 8192u);
}
fn raw_sub_location(t: Tex, ax: Axis, ay: Axis) -> vec2<u32> {
    let f = t.tf;
    let n = tables[f.table + ay.lo + ax.lo];
    let nbit = (f.bits >> 10u) & 1u;
    let a = ax.page + ay.page + (n >> nbit);
    let shift = (f.bits >> 11u) + (a & ((f.bits >> 8u) & 3u)) * 8u + (n & nbit) * 4u;
    return vec2<u32>(((a & 0x3FFFFFu) >> 2u) * max(1u, setups[60u]), shift);
}
fn raw_sub_load(t: Tex, addr: vec2<u32>, sub: u32) -> u32 {
    return (vram[addr.x + sub] >> addr.y) & t.tf.mask;
}
fn raw_sub_axes(t: Tex, ax: Axis, ay: Axis, sub: u32) -> u32 {
    return raw_sub_load(t,raw_sub_location(t,ax,ay),sub);
}
fn raw_axes(t: Tex, ax: Axis, ay: Axis) -> u32 {
    return raw_sub_axes(t, ax, ay, 0u);
}
fn source_palette(t: Tex, raw: u32) -> u32 {
    var x = raw & 7u;
    var y = (raw & 15u) >> 3u;
    if (t.tpsm == 0x13u || t.tpsm == 0x1bu) {
        let k = raw & 255u;
        let j = (k & ~0x18u) | ((k & 8u) << 1u) | ((k & 16u) >> 1u);
        x = j & 15u;
        y = j >> 4u;
    }
    let a = (t.direct_cbp * 256u + tables[y * 64u + x]) & 0x3fffffu;
    return vram[(a >> 2u) * max(1u, setups[60u])];
}
fn expand16(c: u32, t: Tex) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = t.ta0;
    if ((c & 0x8000u) != 0u) {
        a = t.ta1;
    } else if (t.aem && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}
fn convert(t: Tex, raw: u32) -> u32 {
    if (t.direct_cbp != 0xffffffffu) { return palette[raw&255u]; }
    switch t.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = t.ta0;
            if (t.aem && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, t);
        }
        case 0x13u, 0x1Bu {
            let e = clut[t.cbase + (raw & 255u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[t.cbase + (raw & 15u)];
            if (t.cpsm == 0u || t.cpsm == 1u) {
                return e;
            }
            return expand16(e, t);
        }
        default {
            return raw;
        }
    }
}

)AT1_TEX"} + native_mip_coordinates + R"AT1_TEX(
@compute @workgroup_size(8,8,1)
fn import_source_texels(@builtin(global_invocation_id) id:vec3<u32>,@builtin(num_workgroups) groups:vec3<u32>) {
    let p=mip_texel(id,groups.x);
    if(p.z>=setups[61u]) {return;}
    let l=levels[p.z];
    if(p.x>=l.y || p.y>=l.z) {return;}
    var texture=load_tex(0u);
    if(p.z!=0u) {
        let level=setups[52u+p.z];
        texture.tf.base=(level&0x3fffu)*256u;
        texture.tf.per_row=max(1u,(((level>>14u)&63u)*64u)>>(texture.tf.bits&15u));
    }
    let raw=raw_axes(texture,axis_x(texture,p.x),axis_y(texture,p.y));
    var texel=raw;
    // The packed palette is authoritative when no attachment overlays it.
    if(setups[62u]!=0u) {
        if(texture.direct_cbp!=0xffffffffu) {texel=source_palette(texture,raw);}
        else {texel=convert(texture,raw);}
    }
    pixels[l.x+p.y*l.y+p.x]=texel;
}
@compute @workgroup_size(64)
fn import_source_palette(@builtin(global_invocation_id) p:vec3<u32>) {
    if(p.x>=256u) {return;}
    palette[p.x]=source_palette(load_tex(0u),p.x);
}
@compute @workgroup_size(8,8,1)
fn finish_native_texture(@builtin(global_invocation_id) id:vec3<u32>,@builtin(num_workgroups) groups:vec3<u32>) {
    let p=mip_texel(id,groups.x);
    if(p.z>=setups[61u]) {return;}
    let l=levels[p.z];
    if(p.x>=l.y || p.y>=l.z) {return;}
    let at=l.x+p.y*l.y+p.x;
    pixels[at]=convert(load_tex(0u),pixels[at]);
}
)AT1_TEX";
        return source.c_str();
    }
};
}
