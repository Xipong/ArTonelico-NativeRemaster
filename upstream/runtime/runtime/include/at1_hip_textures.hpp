#pragma once

#include "at1_scene_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_geometry.hpp"
#include "ps2/state.hpp"
#include "source_memory_revision.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace ps2::hip_textures {

// The two retail HiP attachment authors own these resources. A source record
// locates an asset; it is never its resource identity. In particular, reusing
// a model allocation cannot resurrect a texture retained by an older draw.
inline constexpr std::uint64_t namespace_id=0xc800000000000000ull;
inline constexpr std::uint64_t serial_mask=0x00ffffffffffffffull;
inline std::uint64_t serial{};
[[noreturn]] inline void unsupported(const char *reason) { throw std::runtime_error(reason); }
inline std::uint64_t identity() {
    if (serial==serial_mask) unsupported("HiP native image identities exhausted");
    return namespace_id|++serial;
}
inline unsigned address(unsigned at,unsigned bytes=1) {
    at=ram_address::offset(at);
    if (!at || bytes>kRamSize || at>kRamSize-bytes)
        unsupported("HiP texture source is outside RAM");
    return at;
}
inline unsigned advance(unsigned at,std::uint64_t bytes,unsigned extent=1) {
    if (bytes>kRamSize || std::uint64_t(at)+bytes>kRamSize)
        unsupported("HiP texture source extent overflows RAM");
    return address(at+unsigned(bytes),extent);
}
template<class T> inline T read(unsigned at) {
    T value;std::memcpy(&value,ram_access_range(address(at,sizeof(T)),sizeof(T)),sizeof(T));return value;
}
inline unsigned sample_bytes(unsigned width,unsigned height,unsigned format) {
    const auto bits=at1_tim2_transfer::transfer_bits(format);
    const auto bytes=(std::uint64_t(width)*height*bits+7u)/8u;
    if (!width || !height || width>4095 || height>4095 || !bits || bytes>kRamSize)
        unsupported("unsupported HiP texture extent or sample format");
    return unsigned(bytes);
}
inline bool indexed(unsigned format) { return format==0x13 || format==0x14 || format==0x1b || format==0x24 || format==0x2c; }
inline bool four_bit(unsigned format) { return format==0x14 || format==0x24 || format==0x2c; }

inline bool source_matches() {
    constexpr auto proof=source_memory_revision::Proof::hip_textures;
    struct Span {unsigned first,last,hash;};
    static constexpr Span spans[]{
        {0x14f1b0,0x14f1f0,0x422ff37f},
        {0x14f380,0x14f3c0,0x3727d455},
        {0x32d5b8,0x32d808,0x2e1a9126},
        {0x32f710,0x32fa58,0x1efc6a89},
        {0x336480,0x337098,0x6125380a},
        {0x33a060,0x33b1f0,0x594b01cc},
        {0x33b238,0x33b7a8,0x2c8ae130},
        {0x33b9f8,0x33bba0,0xbb0a2d61},
        {0x592cd0,0x592cf0,0xbcab5600},
        {0xa62f40,0xa62f50,0xd6c7bac6},
        {0xa63030,0xa63050,0x78f7b07a},
        {0xa634b0,0xa634d4,0xac203f51},
        {0xa636b0,0xa638ac,0x2cb0ff2d},
    };
    static_assert([] {
        for(const auto span:spans) {
            if(!source_memory_revision::covers_code(proof,span.first,span.last-span.first) &&
               !source_memory_revision::covers_data(proof,span.first,span.last-span.first))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    return check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(const auto span:spans) {
            if(ram_source_hash(span.first,span.last-span.first)!=span.hash)return false;
        }
        return true;
    });
}
inline void require_source() {
    if(!source_matches())unsupported("HiP texture source author changed");
}

struct Samples {
    scene_source::ImageSource id;
    unsigned source{},width{},height{},format{},bytes{};
    // Palette authors normalize their own source layout into logical entries.
    // These are sample indices in an asset, not addresses in graphics memory.
    std::vector<unsigned> entries;
    // The existing source owner observes this exact byte range. Reading its
    // revision is independent of image size and unrelated writes on the same
    // RAM page. Canonical published pixels suppress same-value writes before
    // they acquire queue credits or interrupt the renderer's ordered work.
    std::shared_ptr<const at1_geometry::WorldResources::InputRevision> input;
    std::uint64_t published_revision{};
    std::vector<std::uint8_t> published_pixels;
};
struct Material {
    std::uint64_t revision{},tex0_mask{},tex0_value{},tex1_mask{},tex1_value{};
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    std::array<scene_source::ImageSource,6> mips{};
    bool plain_record{};
};
struct Record {
    unsigned source{},material{},picture{};
    std::vector<Samples> levels;
    Samples palette;
    Material direct,binding;
};
enum class Family : unsigned { embedded, tim2 };
struct Asset {
    unsigned object{},handle{},chunk{};
    std::uint64_t lifetime{};
    Family family{};
    bool retired{},queued{};
    std::vector<Record> records;
};
struct MaterialOwner { std::uint64_t lifetime{};Material material; };
struct Captured {
    scene_source::ImageSource id;
    unsigned width{},height{},format{};
    std::vector<std::uint8_t> pixels;
};
inline Captured capture(const Samples &source);
inline std::map<unsigned,std::shared_ptr<Asset>> assets;
inline std::map<unsigned,MaterialOwner> materials;
// Bindings can change when a source asset attaches or retires even when no
// authored descriptor bytes change. The EE owner publishes both together.
inline std::uint64_t material_binding_revision=1;
struct Pending {
    std::shared_ptr<Asset> asset;
    bool retire{};
    // A source allocation may end before the next flush. Preserve only that
    // retiring asset's pending values before the caller frees its memory.
    std::vector<Captured> frozen;
};
inline std::vector<Pending> pending;

inline const Material *material(unsigned source) {
    const auto found=materials.find(ram_address::offset(source));
    return found==materials.end() ? nullptr : &found->second.material;
}
inline void apply(const Material &binding,scene_source::WorldMaterial &out) {
    bool tex0=false,tex1=!binding.tex1_mask;
    out.image_source=binding.image;out.palette_source=binding.palette;out.mip_sources=binding.mips;
    using Context=scene_source::WorldMaterialContext;
    for (auto &context:out.values.contexts) {
        if (context.selects_image()) {
            const auto mask=binding.tex0_mask&scene_source::material_texture_fields;
            auto &value=context.texture_value;
            value=(value&~mask)|(binding.tex0_value&scene_source::material_texture_fields);
            context.texture_mask|=mask;tex0=true;
            if (out.palette_source) {
                if ((value>>55)&1u) unsupported("HiP material changed to an unowned palette layout");
                out.palette_source.first=four_bit(unsigned((value>>20)&63u)) ? unsigned((value>>56)&15u)*16u : 0u;
            }
        }
        if (context.fields&Context::filter) {
            context.filter_value=(context.filter_value&~binding.tex1_mask)|binding.tex1_value;tex1=true;
        }
    }
    if (!tex0 || !tex1) unsupported("HiP texture material no longer contains its authored sampler");
}

// Both source helpers search packed A+D material records. The scene consumer
// still decodes the remaining material values at its canonical owner.
inline unsigned packet(unsigned chunk,unsigned index) {
    chunk=address(chunk,16);
    const auto count=read<std::uint32_t>(chunk+12);
    if (index>=count || count>65535) unsupported("HiP texture material selector is invalid");
    auto at=advance(chunk,16,16);
    for (unsigned i=0;i<index;++i)
        at=advance(at,16ull*(1+(read<std::uint64_t>(at)&0x7fffu)),16);
    const auto tag=read<std::uint64_t>(at);
    if (((tag>>58)&3) || ((tag>>60)&15)!=1 || read<std::uint64_t>(at+8)!=14)
        unsupported("HiP texture author requires its packed material record");
    address(at,unsigned(16ull*(1+(tag&0x7fffu))));
    return at;
}
inline unsigned field(unsigned packet,unsigned reg,bool required=true) {
    const auto count=unsigned(read<std::uint64_t>(packet)&0x7fffu);
    for (unsigned i=0;i<count;++i) {
        const auto at=advance(packet,16ull*(i+1),16);
        if (read<std::uint8_t>(at+8)==reg) return at;
    }
    if (required) unsupported("HiP texture author has no matching material field");
    return 0;
}
inline Samples image(unsigned source,unsigned width,unsigned height,unsigned format,
                     unsigned available,std::uint64_t id) {
    Samples result;
    result.id={id,0,0};result.source=address(source);
    result.width=width;result.height=height;result.format=format;
    result.bytes=sample_bytes(width,height,format);
    if ((source&15u) || result.bytes>available) unsupported("HiP source upload does not cover its aligned image");
    address(source,available);
    result.input=at1_geometry::world_resources.watch_input<Samples>(source,result.bytes);
    if(!result.input)unsupported("HiP source image has no write owner");
    return result;
}

// A source palette can contain fewer colors than its index format addresses.
// Keep only a proven contiguous range; unused entries remain invalid in the
// immutable palette. An image which actually reads one is rejected by decode.
template<class SourceIndex>
inline void palette_entries(Samples &out,unsigned required,SourceIndex index) {
    bool missing=false;
    for (unsigned k=0;k<required;++k) {
        const auto sample=index(k);
        if (sample<0) { missing=true;continue; }
        if (missing) unsupported("HiP palette author leaves a noncontiguous undefined palette");
        out.entries.push_back(unsigned(sample));
    }
    if (out.entries.empty()) unsupported("HiP palette author supplies no colors");
}
inline scene_source::PaletteSource palette_selection(const Samples &palette,std::uint64_t tex0) {
    if (!palette.id) return {};
    const auto cpsm=unsigned((tex0>>51)&15u),format=unsigned((tex0>>20)&63u);
    if (cpsm!=palette.format || ((tex0>>55)&1u))
        unsupported("HiP palette material has an unowned storage interpretation");
    const auto first=four_bit(format) ? unsigned((tex0>>56)&15u)*16u : 0u;
    const auto count=unsigned(palette.entries.size());
    if (!indexed(format) || !count || first+count>512)
        unsupported("HiP palette selection exceeds its owned colors");
    return {palette.id,first,count,0,0,scene_source::PaletteSource::Order::linear};
}
inline Material base_material(const Record &record,std::uint64_t tex0) {
    Material out{};out.revision=identity();out.image=record.levels.front().id;
    for (std::size_t i=1;i<record.levels.size();++i) out.mips[i-1]=record.levels[i].id;
    out.palette=palette_selection(record.palette,tex0);
    if (indexed(unsigned((tex0>>20)&63u)) && !out.palette)
        unsupported("HiP indexed material has no owned palette");
    return out;
}
inline void install(std::shared_ptr<Asset> value) {
    if (assets.contains(value->handle)) unsupported("HiP texture source lifetime was initialized twice");
    for (const auto &record:value->records) {
        if (record.direct.image) materials[record.source]={value->lifetime,record.direct};
        if (record.material) materials[record.material]={value->lifetime,record.binding};
    }
    assets.emplace(value->handle,std::move(value));
    ++material_binding_revision;
}

inline void prepare_embedded(Cpu &c) {
    require_source();
    auto value=std::make_shared<Asset>();
    value->object=address(c.r[18].w[0],32);value->handle=address(c.r[4].w[0],16);
    value->chunk=address(c.r[5].w[0],16);value->lifetime=identity();value->family=Family::embedded;
    const auto packet_chunk=ram_address::offset(c.r[6].w[0]);
    const auto count=read<std::uint32_t>(value->chunk+12);
    if (count>65535) unsupported("HiP embedded texture count is invalid");
    unsigned cursor=advance(value->chunk,16),next_packet=0,selected=0;
    for (unsigned i=0;i<count;++i) {
        Record record;record.source=address(cursor,32);
        const auto tex0=read<std::uint64_t>(cursor);
        const auto selector=read<std::uint32_t>(cursor+12);
        const auto image_words=read<std::uint32_t>(cursor+16),palette_words=read<std::uint32_t>(cursor+20);
        const auto image_size=std::uint64_t(image_words)*4,palette_size=std::uint64_t(palette_words)*4;
        const auto end=advance(cursor,32+image_size+palette_size);
        const auto id=identity();
        record.levels.push_back(image(cursor+32,read<std::uint16_t>(cursor+24),read<std::uint16_t>(cursor+26),
            unsigned((tex0>>20)&63u),unsigned(image_size),id));
        if (palette_words) {
            auto &pal=record.palette;
            pal=image(unsigned(cursor+32+image_size),read<std::uint16_t>(cursor+28),read<std::uint16_t>(cursor+30),
                      unsigned((tex0>>51)&15u),unsigned(palette_size),id);
            pal.id.part=1;
            if (pal.format!=0 && pal.format!=1 && pal.format!=2 && pal.format!=10)
                unsupported("HiP embedded palette has an invalid color format");
            const auto four=four_bit(record.levels[0].format);
            palette_entries(pal,four ? 16u : 256u,[&](unsigned k)->int {
                const auto j=(k&~0x18u)|((k&8u)<<1)|((k&16u)>>1);
                const auto x=four ? k&7u : j&15u,y=four ? k>>3 : j>>4;
                return x<pal.width && y<pal.height ? int(y*pal.width+x) : -1;
            });
        }
        record.direct=base_material(record,tex0);record.direct.plain_record=true;
        if (packet_chunk) {
            // 3364D0 reads the selector, then stores the A+D register word at
            // +8. That store clears +12 before the later switch reads it.
            // A nonzero selector therefore replaces the previous BASE image;
            // it does not author a mip level, despite the dead switch cases.
            if (!selector) selected=packet(packet_chunk,next_packet++);
            if (!selected) unsupported("HiP embedded continuation has no preceding material");
            record.material=selected;
            record.binding=base_material(record,read<std::uint64_t>(field(selected,6)));
        }
        value->records.push_back(std::move(record));cursor=end;
    }
    install(value);
    c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}

inline unsigned picture(unsigned file,unsigned selected) {
    file=address(file,16);
    if (read<std::uint32_t>(file)!=0x324d4954 ||
        (read<std::uint8_t>(file+4)!=3 && read<std::uint8_t>(file+4)!=4) ||
        read<std::uint8_t>(file+5)>1 || selected>=read<std::uint16_t>(file+6))
        unsupported("HiP TIM2 attachment header is invalid");
    auto at=advance(file,read<std::uint8_t>(file+5) ? 128 : 16,48);
    for (unsigned i=0;i<selected;++i) {
        const auto bytes=read<std::uint32_t>(at);
        if (bytes<48) unsupported("HiP TIM2 picture extent is invalid");
        at=advance(at,bytes,48);
    }
    return at;
}
inline Record tim2_record(unsigned source,unsigned material,unsigned pic) {
    Record record;record.source=source;record.material=material;record.picture=pic;
    const unsigned header=read<std::uint16_t>(pic+12),type=read<std::uint8_t>(pic+19);
    const unsigned levels=read<std::uint8_t>(pic+17),colors=read<std::uint16_t>(pic+14);
    const auto image_size=read<std::uint32_t>(pic+8),palette_size=read<std::uint32_t>(pic+4);
    const auto total=read<std::uint32_t>(pic);
    if (header<48 || type<1 || type>5 || levels<1 || levels>7 ||
        std::uint64_t(header)+image_size+palette_size>total ||
        (levels>1 && header<64u+4u*(levels-1))) unsupported("HiP TIM2 picture layout is invalid");
    address(pic,total);
    constexpr unsigned formats[]{2,1,0,0x14,0x13};
    const auto format=formats[type-1];
    unsigned width=read<std::uint16_t>(pic+20),height=read<std::uint16_t>(pic+22),offset=0;
    const auto base=advance(pic,header);
    const auto base_id=identity();
    for (unsigned level=0;level<levels;++level) {
        if (level) {
            const auto step=read<std::uint32_t>(pic+64+4*(level-1));
            if (std::uint64_t(offset)+step>image_size) unsupported("HiP TIM2 mip extent exceeds its source image");
            offset+=step;width/=2;height/=2;
        }
        const auto bytes=sample_bytes(width,height,format);
        // 33A1E8 writes floor(bytes/16) REF quadwords. A truncated source
        // rectangle has no complete immutable image to publish.
        if (bytes&15u) unsupported("HiP TIM2 author leaves a partial image transfer");
        record.levels.push_back(image(advance(base,offset),width,height,format,image_size-offset,
                                      level ? identity() : base_id));
    }
    auto final_tex0=read<std::uint64_t>(field(material,6));
    const auto tex0_mask=(0x3full<<20)|(15ull<<26)|(15ull<<30);
    const auto tex0_value=(std::uint64_t(format)<<20)|
        (std::uint64_t(std::bit_width(unsigned(read<std::uint16_t>(pic+20))-1u))<<26)|
        (std::uint64_t(std::bit_width(unsigned(read<std::uint16_t>(pic+22))-1u))<<30);
    final_tex0=(final_tex0&~tex0_mask)|tex0_value;
    const auto clut=read<std::uint8_t>(pic+18);
    std::uint64_t palette_mask{},palette_value{};
    if (clut) {
        if (!indexed(format) || !colors || colors>512 || (colors&15u))
            unsupported("HiP TIM2 palette extent is invalid");
        const auto color_type=clut&63u,palette_format=color_type==1 ? 2u : color_type==2 ? 1u : 0u;
        const auto key=(unsigned(clut)<<8)|type;
        const bool whole=key==0x105 || key==0x205 || key==0x305 || key==0x4104 || key==0x4204 || key==0x4304;
        const bool strips=key==0x104 || key==0x204 || key==0x304 ||
            key==0x8104 || key==0x8105 || key==0x8204 || key==0x8205 || key==0x8304 || key==0x8305;
        if (!whole && !strips) unsupported("HiP TIM2 source has no palette upload author for this layout");
        auto &pal=record.palette;
        pal=image(advance(base,image_size),colors,1,palette_format,palette_size,base_id);pal.id.part=1;
        palette_entries(pal,type==4 ? 16u : 256u,[&](unsigned k)->int {
            const auto j=(k&~0x18u)|((k&8u)<<1)|((k&16u)>>1);
            const auto x=type==4 ? k&7u : j&15u,y=type==4 ? k>>3 : j>>4;
            const auto sample=whole ? y*16+x : ((y/2)*2+x/8)*16+(y&1u)*8+(x&7u);
            return sample<colors ? int(sample) : -1;
        });
        palette_mask=(15ull<<51)|(1ull<<55)|(31ull<<56)|(7ull<<61);
        palette_value=std::uint64_t(palette_format)<<51|2ull<<61;
        final_tex0=(final_tex0&~palette_mask)|palette_value;
    }
    record.binding=base_material(record,final_tex0);
    record.binding.tex0_mask=tex0_mask|palette_mask;record.binding.tex0_value=tex0_value|palette_value;
    record.binding.tex1_mask=(7ull<<2)|(7ull<<6);
    record.binding.tex1_value=levels==1 ? 1ull<<6 : (std::uint64_t(levels-1)<<2)|(5ull<<6);
    (void)field(material,20);
    if (levels>1) (void)field(material,52);
    if (levels>4) (void)field(material,54);
    return record;
}
inline void prepare_tim2(Cpu &c) {
    require_source();
    auto value=std::make_shared<Asset>();
    value->object=address(c.r[17].w[0],32);value->handle=address(c.r[4].w[0],20);
    value->chunk=address(c.r[5].w[0],16);value->lifetime=identity();value->family=Family::tim2;
    const auto packet_chunk=address(c.r[6].w[0],16),count=read<std::uint32_t>(value->chunk+12);
    if (count>65535) unsupported("HiP TIM2 attachment count is invalid");
    address(value->chunk,16+count*32);
    for (unsigned i=0;i<count;++i) {
        const auto source=value->chunk+16+i*32;
        value->records.push_back(tim2_record(source,packet(packet_chunk,read<std::uint32_t>(source)),
                                             picture(read<std::uint32_t>(source+4),0)));
    }
    install(value);
    c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}

inline void select_picture(Cpu &c) {
    require_source();
    const auto object=address(c.r[4].w[0],32),handle=read<std::uint32_t>(object+24);
    const auto found=assets.find(ram_address::offset(handle));
    if (found==assets.end() || found->second->family!=Family::tim2 || found->second->object!=object ||
        c.r[5].d[0]>=found->second->records.size()) unsupported("HiP TIM2 picture selector has no owned attachment");
    auto &previous=found->second->records[c.r[5].w[0]];
    auto next=tim2_record(previous.source,previous.material,
        picture(read<std::uint32_t>(previous.source+4),c.r[6].w[0]));
    // The retail selector only rewrites REF payloads. It never rewrites the
    // image setup or material sampler. Preserve that contract explicitly.
    const auto same_shape=[](const Samples &a,const Samples &b) {
        return a.width==b.width && a.height==b.height && a.format==b.format && a.bytes==b.bytes && a.entries==b.entries;
    };
    if (next.levels.size()!=previous.levels.size() || bool(next.palette.id)!=bool(previous.palette.id) ||
        (next.palette.id && !same_shape(next.palette,previous.palette)))
        unsupported("HiP TIM2 picture selector changes an immutable upload layout");
    for (unsigned i=0;i<next.levels.size();++i)
        if (!same_shape(next.levels[i],previous.levels[i])) unsupported("HiP TIM2 replacement picture changes image extent");
    for (unsigned i=0;i<next.levels.size();++i) {
        next.levels[i].id=previous.levels[i].id;
        next.levels[i].published_pixels=std::move(previous.levels[i].published_pixels);
    }
    next.palette.id=previous.palette.id;
    next.palette.published_pixels=std::move(previous.palette.published_pixels);
    next.binding=previous.binding;next.direct=previous.direct;
    previous=std::move(next);c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}

inline void enqueue(Cpu &c,unsigned handle) {
    require_source();
    const auto found=assets.find(ram_address::offset(handle));
    if (found==assets.end() || found->second->retired) unsupported("HiP texture submission has no active lifetime");
    if(!found->second->queued) {
        pending.push_back({found->second,false,{}});found->second->queued=true;
    }
    c.r[2].d[0]=0;
}
inline void release(Cpu &c,unsigned handle) {
    require_source();
    const auto found=assets.find(ram_address::offset(handle));
    if (found==assets.end()) unsupported("HiP texture retirement has no active lifetime");
    const auto value=found->second;
    for (auto &request:pending) if (request.asset==value && !request.retire) {
        std::vector<Captured> frozen;
        for (const auto &record:value->records) {
            for (const auto &level:record.levels) frozen.push_back(capture(level));
            if (record.palette.id) frozen.push_back(capture(record.palette));
        }
        request.frozen=std::move(frozen);
    }
    value->retired=true;
    if (std::erase_if(materials,[&](const auto &item){return item.second.lifetime==value->lifetime;}))
        ++material_binding_revision;
    pending.push_back({value,true,{}});assets.erase(found);c.r[2].d[0]=0;
}
inline Captured capture(const Samples &source) {
    const auto start=address(source.source,source.bytes);
    Captured result{source.id,source.width,source.height,source.format,{}};
    if (source.entries.empty()) {
        const auto *pixels=ram_access_range(start,source.bytes);
        result.pixels.assign(pixels,pixels+source.bytes);
        if(four_bit(source.format) && (std::uint64_t(source.width)*source.height&1u))
            result.pixels.back()&=15u;
    }
    else {
        const auto stride=at1_tim2_transfer::transfer_bits(source.format)/8;
        if (!stride) unsupported("HiP palette source has no color samples");
        result.width=unsigned(source.entries.size());result.height=1;
        result.pixels.resize(result.width*stride);
        for (unsigned i=0;i<result.width;++i) {
            const auto offset=std::uint64_t(source.entries[i])*stride;
            if (offset+stride>source.bytes) unsupported("HiP palette source index exceeds its asset");
            std::memcpy(result.pixels.data()+i*stride,ram_access_range(start+unsigned(offset),stride),stride);
        }
    }
    return result;
}
inline void flush(Cpu &c) {
    if (pending.empty()) return;
    require_source();
    struct Operation { Captured image;std::uint64_t retired{};Samples *source{};std::uint64_t revision{}; };
    std::vector<Operation> operations;
    const auto prepare=[&](Samples &source) {
        if(!source.input || !source.input->value) {
            source.input=at1_geometry::world_resources.watch_input<Samples>(source.source,source.bytes);
            if(!source.input)unsupported("HiP source image has no write owner");
            source.published_revision=0;
        }
        const auto revision=source.input->value;
        const bool ready=at1_tim2_transfer::published({source.id.object,source.id.part,source.id.bank});
        if(ready && revision && source.published_revision==revision)return;
        auto value=capture(source);
        if(ready && value.pixels==source.published_pixels) {
            source.published_revision=revision;
            return;
        }
        operations.push_back({std::move(value),0,&source,revision});
    };
    for (const auto &request:pending) {
        if (!request.frozen.empty()) {
            for (const auto &image:request.frozen) operations.push_back({image,0});
            continue;
        }
        for (auto &record:request.asset->records) {
            for (auto &level:record.levels) {
                if (request.retire) operations.push_back({{},level.id.object});
                else prepare(level);
            }
            if (!request.retire && record.palette.id) prepare(record.palette);
        }
    }
    const auto submit=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    const auto retire=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    for (const auto &op:operations) {
        if (op.retired) { if (!retire) unsupported("HiP native image retirement consumer is not installed"); }
        else {
            const auto &v=op.image;
            const at1_tim2_transfer::Upload upload{{v.id.object,v.id.part,v.id.bank},v.width,v.height,v.format,v.pixels};
            if (!submit || !upload.valid()) unsupported("HiP native image publication has no valid consumer");
        }
    }
    for (auto &op:operations) {
        if (op.retired) {at1_tim2_transfer::invalidate(op.retired);retire(c,op.retired);}
        else {
            const auto &v=op.image;
            if (!at1_tim2_transfer::publish(c,0,{{v.id.object,v.id.part,v.id.bank},v.width,v.height,v.format,v.pixels}))
                unsupported("HiP native image publication was not accepted");
            if(op.source) {
                op.source->published_revision=op.revision;
                op.source->published_pixels=std::move(op.image.pixels);
            }
        }
    }
    for(const auto &request:pending)request.asset->queued=false;
    pending.clear();
}
inline void reset() { assets.clear();materials.clear();pending.clear();++material_binding_revision; }

inline void source_state(state::Stream &s) {
    s.tag("hiptex");
    auto saved_serial=serial;s.pod(saved_serial);
    if (saved_serial>serial_mask) unsupported("invalid HiP source identity allocator state");
    auto restored_serial=std::max(serial,saved_serial);
    const auto restored_id=[&](std::uint64_t id) {
        if ((id&~serial_mask)!=namespace_id || !(id&serial_mask)) unsupported("invalid HiP native image identity in state");
        restored_serial=std::max(restored_serial,id&serial_mask);
    };
    const auto source_id=[&](scene_source::ImageSource &id) {
        s.pod(id.object);s.pod(id.part);s.pod(id.bank);
        if (id) {
            restored_id(id.object);
            if (id.part>1 || id.bank) unsupported("invalid HiP source image key in state");
        } else if (id.part || id.bank) unsupported("invalid empty HiP source image key in state");
    };
    const auto material_state=[&](Material &m) {
        s.pod(m.revision);s.pod(m.tex0_mask);s.pod(m.tex0_value);s.pod(m.tex1_mask);s.pod(m.tex1_value);
        source_id(m.image);source_id(m.palette.image);
        s.pod(m.palette.first);s.pod(m.palette.count);s.pod(m.palette.row);s.pod(m.palette.column);s.pod(m.palette.order);
        for (auto &id:m.mips) source_id(id);
        s.pod(m.plain_record);
        if (m.revision) restored_id(m.revision);
        if ((m.tex0_value&~m.tex0_mask) || (m.tex1_value&~m.tex1_mask) ||
            (m.palette && (m.palette.image.part!=1 || !m.palette.count || m.palette.first+m.palette.count>512 ||
                m.palette.row || m.palette.column || m.palette.order!=scene_source::PaletteSource::Order::linear)))
            unsupported("invalid HiP native material state");
    };
    const auto samples_state=[&](Samples &v) {
        source_id(v.id);s.pod(v.source);s.pod(v.width);s.pod(v.height);s.pod(v.format);s.pod(v.bytes);
        const auto count=s.count(v.entries.size());
        if (count>512) unsupported("invalid HiP palette source count in state");
        if (s.loading()) v.entries.resize(count);
        for (auto &entry:v.entries) s.pod(entry);
        if (v.id) {
            address(v.source,v.bytes);
            if(s.loading()) {
                v.input=at1_geometry::world_resources.watch_input<Samples>(v.source,v.bytes);
                if(!v.input)unsupported("restored HiP source image has no write owner");
            }
            if (v.bytes!=sample_bytes(v.width,v.height,v.format) ||
                (v.id.part ? v.entries.empty() : !v.entries.empty())) unsupported("invalid HiP image source layout in state");
            for (const auto entry:v.entries)
                if (std::uint64_t(entry)*at1_tim2_transfer::transfer_bits(v.format)/8>=v.bytes)
                    unsupported("invalid HiP palette sample index in state");
        } else if (v.source || v.width || v.height || v.format || v.bytes || count)
            unsupported("invalid empty HiP image source in state");
    };
    std::vector<std::shared_ptr<Asset>> saved;
    if (s.saving()) {
        for (const auto &[_,value]:assets) saved.push_back(value);
        for (const auto &request:pending)
            if (std::find(saved.begin(),saved.end(),request.asset)==saved.end()) saved.push_back(request.asset);
    }
    const auto count=s.count(saved.size());
    if (count>65535) unsupported("too many HiP source owners in state");
    for (unsigned i=0;i<count;++i) {
        if (s.loading()) saved.push_back(std::make_shared<Asset>());
        auto &value=*saved[i];
        s.pod(value.object);s.pod(value.handle);s.pod(value.chunk);s.pod(value.lifetime);s.pod(value.family);s.pod(value.retired);
        if (value.family!=Family::embedded && value.family!=Family::tim2) unsupported("invalid HiP source family in state");
        address(value.object,32);address(value.handle,value.family==Family::embedded ? 16u : 20u);
        address(value.chunk,16);restored_id(value.lifetime);
        const auto records=s.count(value.records.size());
        if (records>65535) unsupported("too many HiP source records in state");
        if (s.loading()) value.records.resize(records);
        for (auto &record:value.records) {
            s.pod(record.source);s.pod(record.material);s.pod(record.picture);
            address(record.source,32);if (record.material) address(record.material,16);if (record.picture) address(record.picture,48);
            const auto levels=s.count(record.levels.size());
            if (!levels || levels>7) unsupported("invalid HiP source mip count in state");
            if (s.loading()) record.levels.resize(levels);
            for (auto &level:record.levels) samples_state(level);
            samples_state(record.palette);material_state(record.direct);material_state(record.binding);
        }
    }
    std::vector<Pending> restored_pending;
    const auto requests=s.count(pending.size());
    if (requests>1048576) unsupported("too many pending HiP source requests in state");
    for (unsigned i=0;i<requests;++i) {
        unsigned index{};bool retire{};
        if (s.saving()) {
            index=unsigned(std::find(saved.begin(),saved.end(),pending[i].asset)-saved.begin());retire=pending[i].retire;
        }
        s.pod(index);s.pod(retire);
        if (index>=saved.size() || (retire && !saved[index]->retired)) unsupported("invalid pending HiP source request in state");
        Pending value{saved[index],retire,{}};
        if (s.saving()) value.frozen=pending[i].frozen;
        const auto frozen=s.count(value.frozen.size());
        if (frozen>saved[index]->records.size()*8 || (frozen && (retire || !saved[index]->retired)))
            unsupported("invalid retained HiP upload count in state");
        if (s.loading()) value.frozen.resize(frozen);
        for (auto &v:value.frozen) {
            source_id(v.id);s.pod(v.width);s.pod(v.height);s.pod(v.format);s.vec(v.pixels);
            if (!v.id || v.pixels.size()!=sample_bytes(v.width,v.height,v.format))
                unsupported("invalid retained HiP image payload in state");
        }
        restored_pending.push_back(std::move(value));
    }
    auto restored_materials=s.saving() ? materials : decltype(materials){};
    const auto bindings=s.count(restored_materials.size());
    if (bindings>131070) unsupported("too many HiP source material bindings in state");
    if (s.saving()) {
        for (auto &[key,binding]:restored_materials) {
            auto at=key;s.pod(at);s.pod(binding.lifetime);material_state(binding.material);
        }
    } else for (unsigned i=0;i<bindings;++i) {
        unsigned at{};MaterialOwner binding;
        s.pod(at);s.pod(binding.lifetime);material_state(binding.material);address(at,16);
        const auto live=std::find_if(saved.begin(),saved.end(),[&](const auto &a){return !a->retired && a->lifetime==binding.lifetime;});
        if (live==saved.end() || !binding.material.image || !restored_materials.emplace(at,binding).second)
            unsupported("invalid HiP source material owner in state");
        bool owned=false;
        for (const auto &record:(*live)->records)
            if (record.levels.front().id==binding.material.image) owned=true;
        if (!owned) unsupported("HiP state material references a different source lifetime");
    }
    if (s.loading()) {
        decltype(assets) restored;
        for (auto &a:saved)
            if (!a->retired && !restored.emplace(a->handle,a).second) unsupported("duplicate active HiP source lifetime in state");
        assets.swap(restored);materials.swap(restored_materials);pending.swap(restored_pending);
        ++material_binding_revision;
        for(const auto &request:pending)if(!request.retire)request.asset->queued=true;
        serial=restored_serial;
    }
}
[[noreturn]] inline void retired_continuation() {
    unsupported("retired HiP texture graphics continuation has no native owner");
}
} // namespace ps2::hip_textures
