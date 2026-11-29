// Headless source-memory contract. Only the direct bridge control below
// borrows the runtime device and ABI buffers; other cases use gpu.hpp.
#include "gs/gpu/gpu.cpp"
#include "gs/gpu/native_texture_cache.hpp"
#include "at1/effect_author.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace ps2::gs { void fixture_build_tables(); }

namespace { unsigned compute_passes, dispatches, workgroups, exact_depth_copies; } // headless fixture submits synchronously

extern "C" WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(
    WGPUCommandEncoder, const WGPUComputePassDescriptor *);
extern "C" WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(
    WGPUCommandEncoder encoder, const WGPUComputePassDescriptor *desc) {
    ++compute_passes;
    return __real_wgpuCommandEncoderBeginComputePass(encoder, desc);
}

extern "C" void __real_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder,unsigned,unsigned,unsigned);
extern "C" void __wrap_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder pass,unsigned x,unsigned y,unsigned z) {
    ++dispatches;workgroups+=x*y*z;
    __real_wgpuComputePassEncoderDispatchWorkgroups(pass,x,y,z);
}
extern "C" void __real_wgpuCommandEncoderCopyTextureToTexture(
    WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,const WGPUTexelCopyTextureInfo *,const WGPUExtent3D *);
extern "C" void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder enc,
    const WGPUTexelCopyTextureInfo *src,const WGPUTexelCopyTextureInfo *dst,const WGPUExtent3D *size) {
    if(wgpuTextureGetFormat(src->texture)==WGPUTextureFormat_R32Uint) ++exact_depth_copies;
    __real_wgpuCommandEncoderCopyTextureToTexture(enc,src,dst,size);
}

namespace {
bool capture_material_planes{};
unsigned capture_material_scale=1;
std::array<WGPUTexture,3> material_planes{};
}
extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *desc) {
    const auto tex=__real_wgpuDeviceCreateTexture(d,desc);
    if (capture_material_planes && (desc->usage & WGPUTextureUsage_RenderAttachment) &&
        (desc->usage & WGPUTextureUsage_CopySrc) && desc->size.width==64*capture_material_scale && desc->size.height==32*capture_material_scale) {
        constexpr std::array formats{WGPUTextureFormat_RGBA8Unorm,WGPUTextureFormat_R32Uint,WGPUTextureFormat_Depth32Float};
        for (unsigned i=0;i<formats.size();++i) if (desc->format==formats[i] && !material_planes[i]) {
            material_planes[i]=tex;
            wgpuTextureAddRef(tex);
        }
    }
    return tex;
}

namespace {
struct PlaneReleases {
    WGPUTexture texture{};
    WGPUTextureView view{};
    unsigned textures{},views{};
};
std::array<PlaneReleases,2> watched_releases;
}
extern "C" void __real_wgpuTextureRelease(WGPUTexture);
extern "C" void __wrap_wgpuTextureRelease(WGPUTexture texture) {
    for(auto &watch:watched_releases) if(texture && watch.texture==texture) ++watch.textures;
    __real_wgpuTextureRelease(texture);
}
extern "C" void __real_wgpuTextureViewRelease(WGPUTextureView);
extern "C" void __wrap_wgpuTextureViewRelease(WGPUTextureView view) {
    for(auto &watch:watched_releases) if(view && watch.view==view) ++watch.views;
    __real_wgpuTextureViewRelease(view);
}

namespace ps2::gs::gpu {
void fixture_bridge_independent_planes() {
    using namespace hw::native_memory;
    constexpr unsigned color_page=48,stable_depth_page=340,updated_depth_page=370;
    constexpr std::uint32_t old_rgb=0xa52361e8,new_rgb=0xec73a241,
        stable_z=0xbc8925a3,old_z=0x625dc8b2,new_z=0x969b628a;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={g_scale,g_scale,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto make=[&](WGPUTextureFormat format,std::uint32_t word) {
        td.format=format;
        const auto texture=wgpuDeviceCreateTexture(g_device,&td);
        auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=texture;
        auto layout=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;layout.bytesPerRow=g_scale*4;layout.rowsPerImage=g_scale;
        std::vector<std::uint32_t> samples(g_scale*g_scale,word);
        wgpuQueueWriteTexture(g_queue,&dst,samples.data(),samples.size()*4,&layout,&td.size);
        return std::pair{texture,wgpuTextureCreateView(texture,nullptr)};
    };
    const auto old_color=make(WGPUTextureFormat_RGBA8Unorm,old_rgb);
    const auto next_color=make(WGPUTextureFormat_RGBA8Unorm,new_rgb);
    const auto stable_depth=make(WGPUTextureFormat_R32Uint,stable_z);
    const auto old_depth=make(WGPUTextureFormat_R32Uint,old_z);
    const auto next_depth=make(WGPUTextureFormat_R32Uint,new_z);
    watched_releases={{{old_color.first,old_color.second},{old_depth.first,old_depth.second}}};
    const auto release=[](const auto &plane) {
        wgpuTextureViewRelease(plane.second);wgpuTextureRelease(plane.first);
    };
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    const auto plane_bytes=g_scale*g_scale*4u;
    auto layout=Layout{color_page*32,1,PSMCT32,stable_depth_page*32,PSMZ32,1,1,g_scale,g_scale,g_scale,0,true,true};
    const auto publish=[&](const auto &color,const auto &depth) {
        bridge.record(layout,color.first,color.second,depth.first,depth.second);
    };
    const auto before=make_buffer(std::uint64_t(kMemorySize)*g_scale*g_scale,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc);
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    publish(old_color,stable_depth);
    if(!bridge.export_dirty(encoder,g_queue,before,g_tables))
        throw std::runtime_error("expected original color and Z before supersession");
    layout.zbp=updated_depth_page*32;layout.depth=false;
    publish(next_color,old_depth);
    if(bridge.retained_bytes()!=2*plane_bytes || watched_releases[0].textures!=1 ||
       watched_releases[0].views!=1 || watched_releases[1].textures!=0)
        throw std::runtime_error("superseded color or unpublished Z kept a bridge reference");
    release(old_color);
    layout.color=false;layout.depth=true;
    publish(next_color,old_depth);
    std::bitset<512> only_z;only_z.set(updated_depth_page);
    if(!bridge.export_dirty(encoder,g_queue,before,g_tables,&only_z))
        throw std::runtime_error("expected Z before independent supersession");
    layout.fbp=71*32;
    publish(next_color,next_depth);
    const auto sources=bridge.sources();
    if(bridge.retained_bytes()!=3*plane_bytes || sources.size()!=3 ||
       watched_releases[1].textures!=1 || watched_releases[1].views!=1)
        throw std::runtime_error("superseded Z kept a bridge reference");
    if(std::count_if(sources.begin(),sources.end(),[&](const auto &plane) {
        return plane.depth ? plane.depth_view==stable_depth.second || plane.depth_view==next_depth.second :
                             plane.color_view==next_color.second;
    })!=3)
        throw std::runtime_error("plane supersession revoked an independent source");
    release(old_depth);
    if(!bridge.export_dirty(encoder,g_queue,g_vram,g_tables))
        throw std::runtime_error("expected independently updated color and Z");
    bridge.forget_sources();
    release(next_color);release(stable_depth);release(next_depth);
    // Every command is still unsubmitted. WGPU must own the views
    // referenced by the original and the replacement bindings.
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
    watched_releases={};
    const auto check=[&](WGPUBuffer buffer,unsigned offset,std::uint32_t expected) {
        for(unsigned sample=0;sample<g_scale*g_scale;++sample) {
            std::uint32_t actual{};
            if(!read_back(buffer,4,&actual,offset*g_scale*g_scale+sample*4u) || actual!=expected)
                throw std::runtime_error("independent bridge plane or recorded view changed");
        }
    };
    check(before,color_page*8192,old_rgb);
    check(before,stable_depth_page*8192+g_swizzle[2048],stable_z);
    check(before,updated_depth_page*8192+g_swizzle[2048],old_z);
    check(g_vram,color_page*8192,new_rgb);
    check(g_vram,updated_depth_page*8192+g_swizzle[2048],new_z);
    wgpuBufferRelease(before);
    std::puts("independent bridge planes release old color and Z before finish; all five packed reads exact");
}

void fixture_bridge_plane_order(bool custom_chart=false) {
    using namespace hw::native_memory;
    // Redundant exclusions retain the immutable GPU upload. A wider mask
    // must replace it while command groups may still hold the old buffer.
    Coverage excluded,narrow;
    std::bitset<512> shared;shared.set(1);
    constexpr unsigned word=2048u+77u;
    excluded.range(8192,16384,PSMCT24);
    narrow.mark(word,0x42);
    const auto first_exclusion=excluded.buffer(g_device,g_queue);
    wgpuBufferAddRef(first_exclusion);
    excluded.merge(narrow,shared);
    if(excluded.bytes()!=512*4 || excluded.buffer(g_device,g_queue)!=first_exclusion)
        throw std::runtime_error("narrow repeat invalidated its uniform exclusion");
    narrow.mark(word,0x80000000u);
    excluded.merge(narrow,shared);
    const auto wide_exclusion=excluded.buffer(g_device,g_queue);
    if(excluded.bytes()!=2560*4 || wide_exclusion==first_exclusion)
        throw std::runtime_error("wider exclusion did not replace its GPU snapshot");
    excluded.merge(narrow,shared);
    if(excluded.buffer(g_device,g_queue)!=wide_exclusion)
        throw std::runtime_error("sparse repeat invalidated its immutable exclusion");
    wgpuBufferRelease(first_exclusion);
    constexpr std::uint32_t bp=44u*32u, zbp=350u*32u;
    constexpr std::uint32_t old_rgb=0x4576a389, new_rgba=0xad2136a9, exact_z=0xba6530f1;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={custom_chart ? 8u : 1u,1,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    const auto make=[&](WGPUTextureFormat format,std::uint32_t data) {
        td.format=format;
        const auto t=wgpuDeviceCreateTexture(g_device,&td);
        auto dest=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dest.texture=t;
        auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;bytes.bytesPerRow=4*td.size.width;bytes.rowsPerImage=1;
        // In the 0.5 chart the first source cell exports from column 3 at
        // scale 1 and columns 2/3 at scale 2. Other columns distinguish the
        // custom chart from the classic and legacy-wide projections.
        const std::array pixels{custom_chart ? 0xdeadbeefu : data,0xdeadbeefu,g_scale==2 ? data : 0xdeadbeefu,data,
                                0xdeadbeefu,0xdeadbeefu,0xdeadbeefu,0xdeadbeefu};
        wgpuQueueWriteTexture(g_queue,&dest,pixels.data(),bytes.bytesPerRow,&bytes,&td.size);
        return std::pair{t,wgpuTextureCreateView(t,nullptr)};
    };
    const auto a=make(WGPUTextureFormat_RGBA8Unorm,old_rgb);
    const auto b=make(WGPUTextureFormat_RGBA8Unorm,new_rgba);
    const auto z=make(WGPUTextureFormat_R32Uint,exact_z);
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    Layout l{bp,1,PSMCT24,zbp,PSMZ32,custom_chart ? 2u : 1u,1,td.size.width,1,g_scale,
        hw::scene_x_projection(custom_chart ? 0.5f : 1.0f),true,false};
    bridge.record(l,a.first,a.second,z.first,z.second);
    l.fpsm=PSMCT32;
    bridge.record(l,b.first,b.second,z.first,z.second);
    l.fpsm=PSMCT24;l.color=false;l.depth=true;
    bridge.record(l,a.first,a.second,z.first,z.second);

    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("native decoder init failed");
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    unsigned admitted_imports=0;
    std::uint64_t charged_dispatches=0;
    const auto before_import=[&](std::uint64_t cost) {
        ++admitted_imports;
        charged_dispatches+=cost;
        const auto done=wgpuCommandEncoderFinish(encoder,nullptr);
        wgpuQueueSubmit(g_queue,1,&done);
        wgpuCommandBufferRelease(done);wgpuCommandEncoderRelease(encoder);
        encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    };
    auto decode=[&](unsigned base,unsigned psm,std::uint64_t epoch=hw::texture_import::epoch) {
        std::array<std::uint32_t,60> setup{};
        setup[12]=base;setup[13]=1;setup[14]=psm;
        fmt_words(psm,base,1,setup.data()+25);
        return decoder.decode(encoder,setup.data(),epoch,bridge.sources(),before_import);
    };
    // T8H/T4HL/T4HH indices live exclusively above a CT24 owner's bits.
    // CT32 and Z32 owners still matter; a direct palette can read CT24 RGB.
    std::bitset<512> all_pages; all_pages.set();
    for(auto psm:{PSMT8H,PSMT4HL,PSMT4HH}) {
        auto planes=bridge.sources(&all_pages,Bridge::high_lane_only(psm,false));
        if(planes.size()!=2 || planes[0].layout.fpsm!=PSMCT32 || !planes[1].depth)
            throw std::runtime_error("indexed high lane included an irrelevant plane or lost a real alias");
        if(bridge.sources(&all_pages,Bridge::high_lane_only(psm,true)).size()!=3)
            throw std::runtime_error("unlatched palette lost its CT24 RGB producer");
    }
    const auto aliases_begin=compute_passes, aliases_dispatch=dispatches;
    const auto color=decode(bp,PSMCT32), depth=decode(zbp,PSMZ32);
    if (admitted_imports != 2 || decode(bp,PSMCT32) != color || decode(zbp,PSMZ32) != depth ||
        admitted_imports != 2)
        throw std::runtime_error("resident importer hit allocated decode work");
    const auto next=decode(bp,PSMCT32,hw::texture_import::epoch+1);
    if (admitted_imports != 3 || next == color || decode(bp,PSMCT32,hw::texture_import::epoch+1) != next ||
        admitted_imports != 3)
        throw std::runtime_error("importer epoch did not cause exactly one replacement");
    if(compute_passes-aliases_begin!=3 || color->levels!=depth->levels || next->levels!=color->levels)
        throw std::runtime_error("aliased imports failed to batch or share identical mip metadata");

    constexpr auto palette_source=325u*32u;
    const std::array<std::uint32_t,4> packed{0x00543210u,0,0,0}; // palette entry 0
    wgpuQueueWriteBuffer(g_queue,g_vram,palette_source*256u*g_scale*g_scale,packed.data(),g_scale*g_scale*4u);
    std::array<std::uint32_t,60> indexed_setup{};
    indexed_setup[12]=palette_source;indexed_setup[13]=1;indexed_setup[14]=PSMT8H;
    indexed_setup[41]=128u;indexed_setup[44]=bp;
    fmt_words(PSMT8H,palette_source,1,indexed_setup.data()+25);
    const auto palette_begin=compute_passes, palette_dispatch=dispatches;
    const auto indexed=decoder.decode(encoder,indexed_setup.data(),hw::texture_import::epoch+1,bridge.sources());
    if(compute_passes-palette_begin!=1)
        throw std::runtime_error("texture and unlatched alias palette should run in one ordered compute pass");

    // Record texture reads first; no packed framebuffer publication can
    // supply these values. Export must agree with that independent consumer.
    const auto export_begin=compute_passes;
    if(!bridge.has_dirty_planes() || !bridge.export_dirty(encoder,g_queue,g_vram,g_tables) ||
        bridge.has_dirty_planes() || bridge.export_dirty(encoder,g_queue,g_vram,g_tables) ||
        compute_passes-export_begin!=1)
        throw std::runtime_error("bridge dirty planes exported an unexpected number of times");
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
    const auto check=[&](WGPUBuffer buffer,std::uint64_t offset,std::uint32_t want,const char *label) {
        std::uint32_t got{};
        if(!read_back(buffer,4,&got,offset) || got!=want) {
            std::fprintf(stderr,"%s: got %#010x, expected %#010x\n",label,got,want);
            throw std::runtime_error(label);
        }
    };
    check(color->pixels,0,new_rgba,"texture alias missed later CT32 owner");
    check(next->pixels,0,new_rgba,"after split, replacement encoder lost later CT32 owner");
    check(depth->pixels,0,exact_z,"texture alias lost exact Z32 bits");
    check(indexed->pixels,0,new_rgba,"unlatched palette missed the newest native color owner");
    // CT32/Z32 are already in their final representation after ordered
    // overlays: one packed read plus three overlay dispatches per miss.
    if(charged_dispatches!=12 || palette_dispatch-aliases_dispatch!=charged_dispatches)
        throw std::runtime_error("full-word aliases dispatch a redundant identity conversion");
    for(unsigned i=0;i<g_scale*g_scale;++i) {
        check(g_vram,(bp*256u)*g_scale*g_scale+i*4u,new_rgba,"older CT24 dirt overwrote newer CT32 RGB");
        check(g_vram,(zbp*256u+tables[2048])*g_scale*g_scale+i*4u,exact_z,"packed Z32 lost exact bits");
    }

    for(bool alias:{false,true}) {
        bridge.forget_sources();
        l.fpsm=PSMCT32;l.color=l.depth=true;l.zbp=alias ? l.fbp : zbp;
        bridge.record(l,b.first,b.second,z.first,z.second);
        const auto pair=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        const auto begin=dispatches;
        if(!bridge.export_dirty(pair,g_queue,g_vram,g_tables) || bridge.has_dirty_planes() ||
           dispatches-begin!=(alias ? 2u : 1u)) throw std::runtime_error("incorrect color/Z export dispatches");
        const auto cmd=wgpuCommandEncoderFinish(pair,nullptr);
        wgpuQueueSubmit(g_queue,1,&cmd);wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(pair);
        check(g_vram,bp*256u*g_scale*g_scale,new_rgba,"paired export lost color");
        check(g_vram,(l.zbp*256u+tables[2048])*g_scale*g_scale,exact_z,"paired export lost depth");
    }
    if(!custom_chart) {
        bridge.forget_sources();
        // Three dirty planes chain by physical-page aliases (270:271 ->
        // 271:272 -> 272:273). Only the newest member of the sorted map
        // directly sees requested page 273; closure must reach backward.
        constexpr unsigned a_base=270*32+30,b_base=271*32+16,c_base=272*32+8,d_base=340*32;
        l.logical_w=64;l.logical_h=32;l.zbp=zbp;l.color=true;l.depth=false;
        l.fpsm=PSMCT32;l.fbp=c_base;bridge.record(l,b.first,b.second,z.first,z.second);
        l.fbp=b_base;bridge.record(l,a.first,a.second,z.first,z.second);
        l.fbp=a_base;bridge.record(l,b.first,b.second,z.first,z.second);
        l.fbp=d_base;bridge.record(l,a.first,a.second,z.first,z.second);
        const auto submit=[](WGPUCommandEncoder enc) {
            const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
            wgpuQueueSubmit(g_queue,1,&cmd);wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
        };
        std::bitset<512> requested,written,expected_pages;
        requested.set(273);
        for(unsigned page=270;page<=273;++page)expected_pages.set(page);
        const auto count=dispatches;
        const auto selected=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        if(!bridge.export_dirty(selected,g_queue,g_vram,g_tables,&requested,&written) ||
           written!=expected_pages || bridge.dirty_plane_count()!=1 || dispatches-count!=3)
            throw std::runtime_error("requested page did not retain exactly its transitive alias closure");
        submit(selected);
        const auto byte=[&](unsigned base){return base*256u*g_scale*g_scale;};
        check(g_vram,byte(b_base),new_rgba,"older middle plane overwrote latest first/second alias");
        check(g_vram,byte(c_base),old_rgb,"oldest third plane overwrote later second/third alias");
        check(g_vram,byte(c_base+31),new_rgba,"third plane lost independent tail");
        check(g_vram,byte(d_base),0x6d583412u,"unrelated plane was packed early");
        const auto remaining=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        if(!bridge.export_dirty(remaining,g_queue,g_vram,g_tables) || bridge.has_dirty_planes() || dispatches-count!=4)
            throw std::runtime_error("full consumer lost remaining independent plane");
        submit(remaining);
        check(g_vram,byte(d_base),old_rgb,"remaining plane was not eventually published");
        l.logical_w=1;l.logical_h=1;
        std::puts("transitive packed export retained one unrelated native plane");
    }
    // Reuse these views across enough independent dispatches to roll the
    // aligned parameter page before any of this work is submitted.
    const auto rollover=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    l.fpsm=PSMCT32;l.color=true;l.depth=false;
    for(unsigned i=0;i<130;++i) {
        l.fbp=(100+i)*32;
        bridge.record(l,b.first,b.second,z.first,z.second);
    }
    if(!bridge.export_dirty(rollover,g_queue,g_vram,g_tables) || bridge.has_dirty_planes())
        throw std::runtime_error("bridge parameter rollover lost pending transfers");
    const auto rolled=wgpuCommandEncoderFinish(rollover,nullptr);
    wgpuQueueSubmit(g_queue,1,&rolled);
    wgpuCommandBufferRelease(rolled);wgpuCommandEncoderRelease(rollover);
    for(const unsigned i:{0u,126u,127u,128u,129u})
        check(g_vram,(100u+i)*8192u*g_scale*g_scale,new_rgba,"parameter page rollover lost an unsubmitted binding");
    for(const auto &tex:{a,b,z}) {wgpuTextureViewRelease(tex.second);wgpuTextureRelease(tex.first);}
    std::puts("ordered aliases use one pass per import/export; 130 live parameter slices cross arena pages");
}

void fixture_partial_alias_import() {
    using namespace hw::native_memory;
    constexpr unsigned bp=44*32u, zbp=350*32u;
    constexpr std::array<std::uint32_t,2> old{0x00765432,0x00abcdef};
    constexpr std::array<std::uint32_t,2> later{0xb9123456,0xe9654321};
    constexpr std::uint32_t updated=0xb9fecda8;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={2,1,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
    const auto make=[&](WGPUTextureFormat format,const auto &data) {
        td.format=format;
        const auto t=wgpuDeviceCreateTexture(g_device,&td);
        auto dest=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dest.texture=t;
        auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;bytes.bytesPerRow=sizeof(data);bytes.rowsPerImage=1;
        wgpuQueueWriteTexture(g_queue,&dest,data.data(),sizeof(data),&bytes,&td.size);
        return std::pair{t,wgpuTextureCreateView(t,nullptr)};
    };
    const auto a=make(WGPUTextureFormat_RGBA8Unorm,old);
    const auto b=make(WGPUTextureFormat_RGBA8Unorm,later);
    const auto refreshed=make(WGPUTextureFormat_RGBA8Unorm,old);
    const auto z=make(WGPUTextureFormat_R32Uint,old);
    const auto before_z=make(WGPUTextureFormat_R32Uint,old);
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    Layout l{bp,1,PSMCT24,zbp,PSMZ32,2,1,2,1,g_scale,false,true,false};
    bridge.record(l,a.first,a.second,z.first,z.second);
    l.fpsm=PSMCT32;
    bridge.record(l,b.first,b.second,z.first,z.second);

    const auto submit=[](WGPUCommandEncoder enc) {
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    };
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    if(!bridge.export_dirty(enc,g_queue,g_vram,g_tables))
        throw std::runtime_error("missing native export before packed transfer");
    submit(enc);
    // Transfer updates only the first RGB, leaving its high byte and the
    // adjacent texel to the later CT32 view. CT24's physical view is refreshed
    // by the same masked import as a retained native target after a transfer.
    const std::array<std::uint32_t,4> samples{updated,updated,updated,updated};
    wgpuQueueWriteBuffer(g_queue,g_vram,bp*256u*g_scale*g_scale,samples.data(),g_scale*g_scale*4u);
    Coverage coverage;
    coverage.mark(bp*64u,0x00ffffffu);
    bridge.source_write(coverage);
    enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    l.fpsm=PSMCT24;l.partial=true;
    bridge.import_surface(enc,g_queue,g_vram,g_tables,l,refreshed.second,z.second,a.second,before_z.second,&coverage,coverage.import_rect(l));
    bridge.record(l,refreshed.first,refreshed.second,z.first,z.second,false);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("native decoder init failed");
    std::array<std::uint32_t,60> setup{};
    setup[12]=bp;setup[13]=1;setup[14]=PSMCT32;setup[15]=1;
    fmt_words(PSMCT32,bp,1,setup.data()+25);
    const auto decoded=decoder.decode(enc,setup.data(),hw::texture_import::epoch,bridge.sources());
    submit(enc);

    // Start with a clean native view so the next exclusion stays inline
    // rather than merging into the previous test's dense page.
    bridge.forget_sources();
    l.fpsm=PSMCT32;l.partial=false;
    bridge.record(l,b.first,b.second,z.first,z.second,false);
    Coverage nibble;
    nibble.range(bp*256u,bp*256u+8192u,36);
    const auto word=address32(bp,1,1,0);
    const std::array<std::uint32_t,4> patched{0xb3001234u,0,0,0};
    wgpuQueueWriteBuffer(g_queue,g_vram,word*g_scale*g_scale,patched.data(),g_scale*g_scale*4u);
    bridge.source_write(nibble);
    const auto sources=bridge.sources();
    if(sources.size()!=1 || !sources[0].excluded || sources[0].excluded->bytes()!=2048u)
        throw std::runtime_error("texture overlay did not receive a compact exclusion page");
    enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto masked=decoder.decode(enc,setup.data(),hw::texture_import::epoch,sources);
    submit(enc);
    for(const auto &tex:{a,b,refreshed,z,before_z}) {wgpuTextureViewRelease(tex.second);wgpuTextureRelease(tex.first);}
    for(unsigned x=0;x<2;++x) {
        std::uint32_t got{};
        const auto want=x ? later[x] : updated;
        if(!read_back(decoded->pixels,4,&got,x*4u) || got!=want) {
            std::fprintf(stderr,"CT32 texel %u: got %#010x, expected %#010x\n",x,got,want);
            throw std::runtime_error("partial import republished stale alias bits");
        }
        const auto want_masked=(later[x]&~0x0f000000u)|((x ? patched[0] : updated)&0x0f000000u);
        if(!read_back(masked->pixels,4,&got,x*4u) || got!=want_masked)
            throw std::runtime_error("uniform exclusion replaced the wrong native texture lanes");
    }
}

// Compare every physical color/Z sample with a full-grid import. The page
// wraps past the end of VRAM and starts inside an unaligned CT32/Z24 chart.
void fixture_sparse_import() {
    using namespace hw::native_memory;
    constexpr unsigned w=512,h=271,pixels=w*h;
    Layout layout{490*32+7,10,PSMCT32,490*32+7,PSMZ24,640,448,w,h,g_scale,
                  hw::scene_x_projection(.625f),true,true};
    Coverage coverage, dense_reference;
    const unsigned page=(490+4+7*10)&511u;
    coverage.range(page*8192u,(page+1)*8192u,1); // RGB and Z24 without the high byte
    coverage.range((page+1)*8192u+16,(page+1)*8192u+48,36); // dense-page fallback
    for(unsigned word=0;word<2048;++word) dense_reference.mark(page*2048u+word,0x00ffffffu);
    for(unsigned word=4;word<12;++word) dense_reference.mark((page+1)*2048u+word,0x0f000000u);
    if(coverage.bytes()!=2048u+8192u || dense_reference.bytes()!=2048u+2*8192u)
        throw std::runtime_error("uniform physical page was expanded into per-word coverage");
    const auto region=coverage.import_rect(layout);
    if(!region.x || !region.y || !region.width || !region.height ||
       region.width*region.height>=pixels/8) throw std::runtime_error("sparse import not bounded");

    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("bridge init failed");
    std::array<WGPUTexture,8> textures{};
    std::array<WGPUTextureView,8> views{};
    std::vector<std::uint32_t> initial(pixels,0x793bb480);
    for(unsigned i=0;i<textures.size();++i) {
        auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.dimension=WGPUTextureDimension_2D;td.size={w,h,1};td.mipLevelCount=td.sampleCount=1;
        td.format=i>=6 ? WGPUTextureFormat_Depth32Float : i%2 ? WGPUTextureFormat_R32Uint : WGPUTextureFormat_RGBA8Unorm;
        td.usage=i>=6 ? (WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc) :
            (WGPUTextureUsage_StorageBinding|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopySrc|WGPUTextureUsage_CopyDst);
        textures[i]=wgpuDeviceCreateTexture(g_device,&td);views[i]=wgpuTextureCreateView(textures[i],nullptr);
        if(i>=6) continue;
        auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=textures[i];
        auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;bytes.bytesPerRow=w*4;bytes.rowsPerImage=h;
        wgpuQueueWriteTexture(g_queue,&dst,initial.data(),pixels*4, &bytes,&td.size);
    }
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size=pixels*4;bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc;
    std::array<WGPUBuffer,6> results{};
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    bridge.import_surface(enc,g_queue,g_vram,g_tables,layout,views[0],views[1],views[4],views[5],&coverage,region);
    bridge.import_surface(enc,g_queue,g_vram,g_tables,layout,views[2],views[3],views[4],views[5],&dense_reference,{0,0,w,h});
    bridge.import_float_depth(enc,g_queue,g_tables,layout,views[1],views[6],&coverage,region);
    bridge.import_float_depth(enc,g_queue,g_tables,layout,views[3],views[7],&dense_reference,{0,0,w,h});
    for(unsigned i=0;i<results.size();++i) {
        results[i]=wgpuDeviceCreateBuffer(g_device,&bd);
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=textures[i<4 ? i : i+2];
        if(i>=4) src.aspect=WGPUTextureAspect_DepthOnly;
        auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=results[i];dst.layout.bytesPerRow=w*4;
        const WGPUExtent3D extent{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
    }
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&cmd);wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
    std::vector<std::uint32_t> bounded(pixels),full(pixels);
    for(unsigned plane=0;plane<3;++plane) {
        const unsigned offset=plane==2 ? 4 : plane;
        if(!read_back(results[offset],pixels*4,bounded.data()) || !read_back(results[offset+(plane==2 ? 1 : 2)],pixels*4,full.data()) ||
           bounded!=full || (plane==2 ? std::none_of(full.begin(),full.end(),[](auto bits){return bits!=0;}) : full==initial))
            throw std::runtime_error("bounded import lost or skipped native samples");
    }
    for(auto result:results) wgpuBufferRelease(result);
    for(auto view:views) wgpuTextureViewRelease(view);
    for(auto texture:textures) wgpuTextureRelease(texture);
}

void fixture_bounded_dma_import() {
    using namespace hw::native_memory;
    constexpr unsigned w=256,h=128,cx=100,cy=46,zx=196,zy=69;
    constexpr unsigned dst_cx=110,dst_zx=170;
    constexpr std::uint32_t old_rgba=0xc7123456,old_z=0x00a2bad2;
    constexpr std::uint32_t dma_rgba=0x12abcdef,dma_z=0x00345566;
    constexpr auto new_rgba=(old_rgba&0xff000000u)|(dma_rgba&0xffffffu);
    constexpr auto new_z=(old_z&0xffff0000u)|(dma_z&0xffffu);
    constexpr float untouched_depth=0.875f;
    // Color base crosses the 4 MiB boundary; Z displaces its page and tile.
    Layout l{511u*32u+31u,w/64,PSMCT24,200u*32u+7u,PSMZ32,w,h,w,h,g_scale,
             std::bit_cast<std::uint32_t>(0.625f),true,true,0,0,true};
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    Coverage coverage;
    const auto mark=[&](unsigned x,unsigned y,unsigned bp,unsigned table,std::uint32_t bits,std::uint32_t v) {
        const auto word=((bp*256u+(x/64+(y/32)*l.fbw)*8192u+tables[table+(y%32)*64+x%64])&0x3fffffu)/4;
        coverage.mark(word,bits);
        const std::array<std::uint32_t,4> samples{v,v,v,v};
        wgpuQueueWriteBuffer(g_queue,g_vram,word*4*g_scale*g_scale,samples.data(),g_scale*g_scale*4);
    };
    mark(cx,cy,l.fbp,0,0xffffffu,dma_rgba);
    mark(zx,zy,l.zbp,2048,0xffffu,dma_z);
    auto color_layout=l,z_layout=l;color_layout.depth=false;z_layout.color=false;
    const auto color_region=coverage.import_rect(color_layout),depth_region=coverage.import_rect(z_layout);
    const auto region=coverage.import_rect(l);
    const auto area=[](ImportRect r) {return std::uint64_t(r.width)*r.height;};
    if(!area(color_region) || !area(depth_region) || !area(region) || area(region)>=w*h/2)
        throw std::runtime_error("partial color/Z scanned most of the native target");

    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension=WGPUTextureDimension_2D;td.size={w,h,1};td.mipLevelCount=td.sampleCount=1;
    const auto make=[&](WGPUTextureFormat format,WGPUTextureUsage usage) {
        td.format=format;td.usage=usage;
        const auto t=wgpuDeviceCreateTexture(g_device,&td);
        return std::pair{t,wgpuTextureCreateView(t,nullptr)};
    };
    const auto color=make(WGPUTextureFormat_RGBA8Unorm,
        WGPUTextureUsage_StorageBinding|WGPUTextureUsage_CopyDst|WGPUTextureUsage_CopySrc);
    const auto integer=make(WGPUTextureFormat_R32Uint,
        WGPUTextureUsage_StorageBinding|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst|WGPUTextureUsage_CopySrc);
    const auto before_color=make(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst);
    const auto before_depth=make(WGPUTextureFormat_R32Uint,WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst);
    const auto depth=make(WGPUTextureFormat_Depth32Float,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const auto seed=[&](WGPUTexture tex,std::uint32_t value) {
        const std::vector<std::uint32_t> initial(w*h,value);
        auto out=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;out.texture=tex;
        auto row=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;row.bytesPerRow=w*4;row.rowsPerImage=h;
        wgpuQueueWriteTexture(g_queue,&out,initial.data(),w*h*4,&row,&td.size);
    };
    seed(color.first,old_rgba);seed(integer.first,old_z);
    const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    auto attachment=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    attachment.view=depth.second;attachment.depthLoadOp=WGPULoadOp_Clear;attachment.depthStoreOp=WGPUStoreOp_Store;
    attachment.depthClearValue=untouched_depth;
    auto rd=WGPU_RENDER_PASS_DESCRIPTOR_INIT;rd.depthStencilAttachment=&attachment;
    const auto clear=wgpuCommandEncoderBeginRenderPass(enc,&rd);
    wgpuRenderPassEncoderEnd(clear);wgpuRenderPassEncoderRelease(clear);
    const auto snapshot=[&](WGPUTexture from,WGPUTexture to,ImportRect box) {
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT,dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture=from;dst.texture=to;src.origin=dst.origin={box.x,box.y,0};
        const WGPUExtent3D size{box.width,box.height,1};wgpuCommandEncoderCopyTextureToTexture(enc,&src,&dst,&size);
    };
    snapshot(color.first,before_color.first,color_region);
    snapshot(integer.first,before_depth.first,depth_region);
    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("native bridge init failed");
    bridge.import_surface(enc,g_queue,g_vram,g_tables,l,color.second,integer.second,before_color.second,before_depth.second,&coverage,region);
    bridge.import_float_depth(enc,g_queue,g_tables,l,integer.second,depth.second,&coverage,depth_region);
    const auto transfer=[&](WGPUTexture tex,bool z_plane) {
        auto d=WGPU_BUFFER_DESCRIPTOR_INIT;d.size=w*h*4;d.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc;
        const auto buffer=wgpuDeviceCreateBuffer(g_device,&d);
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=tex;
        if(z_plane)src.aspect=WGPUTextureAspect_DepthOnly;
        auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=buffer;dst.layout.bytesPerRow=w*4;dst.layout.rowsPerImage=h;
        const WGPUExtent3D size{w,h,1};wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&size);
        return buffer;
    };
    const auto read_color=transfer(color.first,false),read_int=transfer(integer.first,false),read_depth=transfer(depth.first,true);
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    const auto check=[&](WGPUBuffer b,unsigned expected_pixel,std::uint32_t before,std::uint32_t after) {
        std::vector<std::uint32_t> data(w*h);
        if(!read_back(b,w*h*4,data.data()))throw std::runtime_error("DMA texture readback failed");
        for(unsigned i=0;i<data.size();++i) {
            const auto expected=i==expected_pixel?after:before;
            if(data[i]!=expected) {
                std::fprintf(stderr,"DMA pixel (%u,%u), got %08x, want %08x (changed at %u,%u)\n",i%w,i/w,data[i],expected,
                    expected_pixel%w,expected_pixel/w);
                throw std::runtime_error("partial transfer changed the wrong native samples");
            }
        }
        wgpuBufferRelease(b);
    };
    check(read_color,cy*w+dst_cx,old_rgba,new_rgba);
    check(read_int,zy*w+dst_zx,old_z,new_z);
    check(read_depth,zy*w+dst_zx,std::bit_cast<std::uint32_t>(untouched_depth),
          std::bit_cast<std::uint32_t>(float(new_z)/16777216.0f));
    for(const auto &tex:{color,integer,depth,before_color,before_depth}) {
        wgpuTextureViewRelease(tex.second);wgpuTextureRelease(tex.first);
    }
    std::printf("bounded color/Z DMA snapshot bytes=%llu versus %u, import workgroups=%u versus %u\n",
        static_cast<unsigned long long>(4*(area(color_region)+area(depth_region))),w*h*8,
        ((region.width+7)/8)*((region.height+7)/8),(w/8)*(h/8));
}

void fixture_complete_import() {
    using namespace hw::native_memory;
    constexpr unsigned width=192,height=77,count=width*height;
    const unsigned samples=g_scale*g_scale;
    std::vector<std::uint32_t> memory(kMemorySize/4*samples);
    for(unsigned i=0;i<memory.size();++i) memory[i]=i*2654435761u+(i>>4u);
    wgpuQueueWriteBuffer(g_queue,g_vram,0,memory.data(),memory.size()*4);

    Bridge bridge;
    if(!bridge.initialize(g_device)) throw std::runtime_error("complete import init failed");
    std::array<WGPUTexture,6> textures;
    std::array<WGPUTextureView,6> views;
    std::array<WGPUBuffer,6> buffers;
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;td.dimension=WGPUTextureDimension_2D;td.size={width,height,1};
    td.sampleCount=td.mipLevelCount=1;
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;bd.size=count*4;bd.usage=WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst;
    for(unsigned i=0;i<6;++i) {
        constexpr WGPUTextureFormat formats[]{WGPUTextureFormat_RGBA8Unorm,WGPUTextureFormat_R32Uint,WGPUTextureFormat_Depth32Float};
        td.format=formats[i%3];td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopySrc;
        if(i%3!=2) td.usage|=WGPUTextureUsage_StorageBinding;
        textures[i]=wgpuDeviceCreateTexture(g_device,&td);
        views[i]=wgpuTextureCreateView(textures[i],nullptr);buffers[i]=wgpuDeviceCreateBuffer(g_device,&bd);
    }
    for(const auto color:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S}) {
        for(const auto z:{PSMZ32,PSMZ24,PSMZ16,PSMZ16S}) {
            const float chart=(color==PSMCT32 ? 1.f : color==PSMCT24 ? .75f : .625f);
            const Layout l{511u*32u+27u,2,color,130u*32u+9u,z,101,67,width,height,g_scale,
                           hw::scene_x_projection(chart),true,true};
            auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
            const ImportRect full{0,0,width,height};
            bridge.import_complete(enc,g_queue,g_vram,g_tables,l,views[0],views[1],views[2]);
            bridge.import_surface(enc,g_queue,g_vram,g_tables,l,views[3],views[4],views[0],views[1],nullptr,full);
            bridge.import_float_depth(enc,g_queue,g_tables,l,views[4],views[5],nullptr,full);
            for(unsigned i=0;i<6;++i) {
                auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=textures[i];
                if(i%3==2) from.aspect=WGPUTextureAspect_DepthOnly;
                auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffers[i];to.layout.bytesPerRow=width*4;
                wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&td.size);
            }
            auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(g_queue,1,&cmd);
            wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
            std::vector<std::uint32_t> fused(count),reference(count);
            for(unsigned plane=0;plane<3;++plane) {
                if(!read_back(buffers[plane],count*4,fused.data()) || !read_back(buffers[3+plane],count*4,reference.data()) ||
                   fused!=reference || std::none_of(fused.begin(),fused.end(),[](auto v){return v!=0;}))
                    throw std::runtime_error("full render import differs from compute plus depth restore");
            }
        }
    }
    for(unsigned i=0;i<6;++i) {
        wgpuBufferRelease(buffers[i]);wgpuTextureViewRelease(views[i]);wgpuTextureRelease(textures[i]);
    }
}

void fixture_mip_chain() {
    constexpr unsigned width=137,height=67,bw=3,base=0x100,palette_base=0x1800,overlay_level=3;
    const unsigned samples=g_scale*g_scale;
    std::array<std::uint32_t,60> setup{};
    setup[7]=0x0a000000; // region clamp expands both axes beyond their nominal powers of two
    setup[12]=base;setup[13]=bw;setup[14]=PSMT8H;setup[15]=0x0607;
    setup[18]=(width-1)<<16;setup[19]=(height-1)<<16;
    setup[41]=128;setup[44]=palette_base;setup[52]=13;
    fmt_words(PSMT8H,base,bw,setup.data()+25);
    std::vector<std::uint32_t> packed((palette_base+32)*64*samples,0xdeadbeefu),expected;
    const auto color=[](unsigned index){return 0x9317ee06u+index*0x10203u;};
    for(unsigned i=0;i<256;++i) {
        const auto entry=(i&~0x18u)|((i&8u)<<1)|((i&16u)>>1);
        packed[address32(palette_base,1,entry%16,entry/16)/4*samples]=color(i);
    }
    unsigned overlay_pixel=0;
    for(unsigned level=0;level<7;++level) {
        const unsigned bp=base+level*0x300;
        if(level) setup[52+level]=bp|(bw<<14);
        if(level==overlay_level) overlay_pixel=expected.size();
        const unsigned w=(width+(1u<<level)-1)>>level,h=(height+(1u<<level)-1)>>level;
        for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
            const auto index=(x+17*y+23*level)&255u;
            packed[address32(bp,bw,x,y)/4*samples]=index<<24;
            expected.push_back(color(index));
        }
    }
    wgpuQueueWriteBuffer(g_queue,g_vram,0,packed.data(),packed.size()*4);
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;td.dimension=WGPUTextureDimension_2D;
    td.size={1,1,1};td.mipLevelCount=td.sampleCount=1;
    td.usage=WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
    td.format=WGPUTextureFormat_RGBA8Unorm;
    const auto color_texture=wgpuDeviceCreateTexture(g_device,&td);
    td.format=WGPUTextureFormat_R32Uint;
    const auto depth_texture=wgpuDeviceCreateTexture(g_device,&td);
    hw::native_memory::NativePlane plane;
    plane.layout={base+overlay_level*0x300,bw,PSMCT32,0,PSMZ32,1,1,1,1,g_scale,0,true,false};
    plane.color_view=wgpuTextureCreateView(color_texture,nullptr);
    plane.depth_view=wgpuTextureCreateView(depth_texture,nullptr);
    plane.revision=1;
    auto dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=color_texture;
    auto bytes=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const unsigned replacement=0xab341567;
    wgpuQueueWriteTexture(g_queue,&dst,&replacement,4,&bytes,&td.size);

    std::vector<std::uint32_t> tables;swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("mip decoder init failed");
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto start=dispatches,tiles=workgroups;
    auto plain=decoder.decode(enc,setup.data(),1);
    // 162, 45, 15, 6, 2, 1, 1 tiles, padded to the 18-column dispatch.
    if(dispatches-start!=1 || workgroups-tiles!=234u)
        throw std::runtime_error("packed mip levels or direct palette overdispatched");
    const auto alias_start=dispatches, alias_tiles=workgroups;
    auto alias=decoder.decode(enc,setup.data(),1,std::span(&plane,1));
    if(dispatches-alias_start!=5 || workgroups-alias_tiles!=3*234u+8u)
        throw std::runtime_error("direct palette overlay dispatched unused workgroups");

    // Move the alias to the palette itself; every 8x8 workgroup must now
    // replace distinct entries in this real CSM1-swizzled table.
    constexpr unsigned changed=0x31de3771u;
    std::array<unsigned,256> native_palette{};
    for(unsigned i=0;i<native_palette.size();++i) {
        const auto entry=(i&~0x18u)|((i&8u)<<1)|((i&16u)>>1);
        native_palette[entry]=color(i)^changed;
    }
    td.size={16,16,1};td.format=WGPUTextureFormat_RGBA8Unorm;
    const auto palette_texture=wgpuDeviceCreateTexture(g_device,&td);
    dst.texture=palette_texture;bytes.bytesPerRow=16*4;bytes.rowsPerImage=16;
    wgpuQueueWriteTexture(g_queue,&dst,native_palette.data(),sizeof(native_palette),&bytes,&td.size);
    auto palette_plane=plane;
    palette_plane.layout={palette_base,1,PSMCT32,0,PSMZ32,16,16,16,16,g_scale,0,true,false};
    palette_plane.color_view=wgpuTextureCreateView(palette_texture,nullptr);palette_plane.revision=2;
    auto remapped=decoder.decode(enc,setup.data(),1,std::span(&palette_plane,1));
    auto cmd=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(g_queue,1,&cmd);
    wgpuCommandBufferRelease(cmd);wgpuCommandEncoderRelease(enc);
    std::vector<std::uint32_t> actual(expected.size());
    const auto check=[&](const auto &texture) {
        if(!read_back(texture->pixels,actual.size()*4,actual.data()) || actual!=expected)
            throw std::runtime_error("decoded mip pixels differ from CPU address/palette reference");
    };
    check(plain);
    for(auto &texel:expected) texel^=changed;
    check(remapped);
    for(auto &texel:expected) texel^=changed;
    expected[overlay_pixel]=color(replacement>>24);check(alias);
    wgpuTextureViewRelease(palette_plane.color_view);wgpuTextureRelease(palette_texture);
    wgpuTextureViewRelease(plane.color_view);wgpuTextureViewRelease(plane.depth_view);
    wgpuTextureRelease(color_texture);wgpuTextureRelease(depth_texture);
}

void fixture_packed_texture_import() {
    constexpr unsigned base=320*32, mip=base+32;
    constexpr unsigned data=0xa3019b6eu, smaller=0x87313824u;
    constexpr unsigned palette_bias=0x9fbc7031u;
    const auto write=[&](unsigned bp,unsigned value) {
        const std::array<std::uint32_t,4> samples{value,~value,~value,~value};
        wgpuQueueWriteBuffer(g_queue,g_vram,bp*256u*g_scale*g_scale,samples.data(),g_scale*g_scale*4u);
    };
    write(base,data);write(mip,smaller);write(base+64,0);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    if(!decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables))
        throw std::runtime_error("packed texture decoder init failed");
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto first_pass=compute_passes;
    const auto decode=[&](unsigned psm,unsigned bp,bool levels=false) {
        std::array<std::uint32_t,60> s{};
        s[0]=32768u; // AEM
        s[12]=bp;s[13]=1;s[14]=psm;s[15]=levels?0x101u:0;
        s[17]=2; // CSA only for 4-bit index formats
        s[20]=0x721bu;s[22]=g_clut_slot;
        if(levels) {s[52]=3;s[53]=mip|(1u<<14);}
        fmt_words(psm,bp,1,s.data()+25);
        return decoder.decode(enc,s.data(),hw::texture_import::epoch);
    };
    const auto ct32=decode(PSMCT32,base,true), ct24=decode(PSMCT24,base), aem=decode(PSMCT24,base+64);
    const auto indexed=decode(PSMT8H,base), low=decode(PSMT4HL,base), high=decode(PSMT4HH,base);
    const auto passes=compute_passes-first_pass;
    const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
    const auto check=[](WGPUBuffer pixels,unsigned at,std::uint32_t want) {
        std::uint32_t got{};
        if(!read_back(pixels,4,&got,at*4u) || got!=want) {
            std::fprintf(stderr,"native texture texel %u: got %#010x, expected %#010x\n",at,got,want);
            throw std::runtime_error("packed native texture value changed");
        }
    };
    check(ct32->pixels,0,data);check(ct32->pixels,4,smaller);
    check(ct24->pixels,0,0x1b019b6eu);check(aem->pixels,0,0);
    check(indexed->pixels,0,palette_bias+0xa3u*0x10203u);
    check(low->pixels,0,palette_bias+(32+3)*0x10203u);
    check(high->pixels,0,palette_bias+(32+10)*0x10203u);
    std::printf("six packed texture imports used %u compute passes\n",passes);
    if(passes!=6) throw std::runtime_error("packed texture import performed a separate RGBA conversion pass");
}
} // namespace ps2::gs::gpu

namespace {
using namespace ps2::gs;
using namespace ps2::gs::gpu;
using U = std::uint32_t;

// PSMCT32 at (0,0) and (1,0) occupies the first two words of a page.
// Use a nonzero page to catch word/byte, destination-offset and SCALE errors.
constexpr U page = 0x2000, target = 44 * page, dest = 91 * page;
constexpr U sentinel = 0x6d583412, ink = 0x7952be8e, next = 0x6633a5c2;
constexpr U first = 0x4387cd16, second = 0x2681e56a;
constexpr U poison = 0xa5a5a5a5;

void need(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
void equal(U actual, U expected, const char *message) {
    if (actual != expected) {
        std::fprintf(stderr, "%s: got %#010x, expected %#010x\n", message, actual, expected);
        throw std::runtime_error(message);
    }
}

struct Mirror {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kMemorySize, 0xa5);
    U word(U offset) const {
        U value;
        std::memcpy(&value, bytes.data() + offset, sizeof value);
        return value;
    }
    void check(U offset, U expected, const char *message) const {
        equal(word(offset), expected, message);
        equal(word(offset + 4), expected, message);
    }
    void check_range(U offset, U size) const {
        equal(word(offset - 4), poison, "CPU write before requested range");
        equal(word(offset + size), poison, "CPU write after requested range");
    }
};

std::vector<U> state_words(U color) {
    std::vector<U> words(kMemorySize / 4, sentinel);
    words[target / 4] = words[target / 4 + 1] = color;
    return words;
}

std::vector<U> palette(U bias) {
    std::vector<U> colors(512);
    for (U i = 0; i < colors.size(); ++i) colors[i] = bias + i * 0x10203u;
    return colors;
}

void sprite(U color, U psm = PSMCT32, U fbmsk = 0, bool open_depth = false,
            U blend = 0, U fix = 0, U x = 0, U tex_page = 0, U tex_format = PSMCT32, U z = 0, U ztest = 1, U framebuffer = target, U zpsm = PSMZ24, U depth_page = 350u, U y = 0) {
    State s{};
    s.prim = 6u | (blend ? 0x40u : 0u) | (tex_page ? 0x110u : 0u);
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.frame = (framebuffer / page) | (1ull << 16) | (std::uint64_t(psm) << 24) | (std::uint64_t(fbmsk) << 32);
    c.zbuf = open_depth ? (((zpsm&15u)<<24) | depth_page) : 1ull << 32;
    c.alpha = (blend & 255u) | (std::uint64_t(fix) << 32);
    if (tex_page)
        c.tex0=tex_page*32u | (1ull<<14) | (std::uint64_t(tex_format)<<20) | (1ull<<26) | (1ull<<34) | (1ull<<35);
    c.test = open_depth ? 0x10000u | (ztest << 17) : 0;
    c.scissor = (63ull << 16) | (31ull << 48);
    std::array<Vertex, 2> v{};
    for (auto &p : v) {
        p.r = color; p.g = color >> 8; p.b = color >> 16; p.a = color >> 24; p.q = 1;
        p.u = p.v = 8;
        p.z = z;
    }
    v[0].x = x * 16;
    v[1].x = (x+2) * 16;
    v[0].y = y * 16;
    v[1].y = (y+1) * 16;
    ++g_setup_generation;
    draw(s, v.data(), v.size());
}


void upload(U address, U color, U width);

void side_after_offscreen(bool wide, bool textured=false, unsigned client_w=0, unsigned client_h=0,
                          std::optional<::at1::camera::AspectRatio> aspect={}) {
    constexpr U display_w=640, display_h=448, other_page=420;
    constexpr U background=0xff180c04, marker_l=0xff887f19, marker_r=0xff427ce1;
    constexpr U tex_left=421, tex_right=422;
    const auto fitted=ps2::native_video::fit(client_w,client_h,aspect.value_or(
        wide ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect));
    const U physical_w=client_w ? fitted.width : display_w;
    const U physical_h=client_h ? fitted.height : wide ? 360 : 480;
    native_scene_extent(physical_w,physical_h,display_w,display_h,wide,{},false,aspect);
    if (textured) {
        upload(tex_left*page,marker_l,2);
        upload(tex_right*page,marker_r,2);
    }
    const auto primitive=[](U fbp,U bw,U width,U height,U kind,U rgba,auto points,U texture=0) {
        State s{};
        s.prim=kind | (texture ? 0x110u : 0u); // TME | FST
        s.prmodecont=s.colclamp=1;
        auto &c=s.ctx[0];
        if (texture) c.tex0=texture*32u | (1ull<<14) | (1ull<<26) |
            (1ull<<34) | (1ull<<35); // CT32, 2x1, RGBA DECAL
        c.frame=fbp | (std::uint64_t(bw)<<16);
        c.zbuf=1ull<<32;
        constexpr int origin_x=1728, origin_y=1824;
        c.xyoffset=(origin_x*16ull) | (origin_y*16ull)<<32;
        c.scissor=std::uint64_t(width-1)<<16 | std::uint64_t(height-1)<<48;
        std::array<Vertex,3> v{};
        for(std::size_t i=0;i<points.size();++i) {
            v[i].x=(origin_x+points[i][0])*16;
            v[i].y=(origin_y+points[i][1])*16;
            v[i].r=rgba; v[i].g=rgba>>8; v[i].b=rgba>>16; v[i].a=rgba>>24; v[i].q=1;
            v[i].u=8;v[i].v=8;
        }
        ++g_setup_generation;
        draw(s,v.data(),points.size());
    };
    primitive(0,10,640,448,6,background,std::array{std::array{0,0},std::array{640,448}});
    flush();
    primitive(other_page,1,64,32,6,ink,std::array{std::array{0,0},std::array{64,32}});
    flush(); // the working attachment is now 64x32, while the display remains 640x448
    const auto narrow=hw::scene_picture({32*other_page,1,PSMCT32,0,0,64,32,0,false,false});
    need(narrow.width && narrow.height && narrow.width!=display_w,"offscreen draw did not switch the working chart");

    // The side markers must come from their native texture resources,
    // not from vertex color or a late overlay after the scene is sealed.
    // These custom markers are outside the old 16:9 aperture. For the
    // 0.625 chart the probes map to source X near -160 and 800, respectively.
    const int left=aspect ? -180 : -96, right=aspect ? 790 : 704;
    primitive(0,10,640,448,3,textured?0xffffffffu:marker_l,std::array{std::array{left,40},std::array{left+32,40},std::array{left,72}},textured?tex_left:0);
    primitive(0,10,640,448,6,textured?0xffffffffu:marker_r,std::array{std::array{right,40},std::array{right+32,72}},textured?tex_right:0);
    flush();
    const auto picture=hw::scene_picture({0,10,PSMCT32,0,0,640,448,0,false,false});
    need(picture.width==physical_w && picture.height==physical_h,"display owner unavailable");
    const auto seal=hw::scene_seal_texture();
    need(bool(seal),"could not seal the native display");
    flush();
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc;
    desc.size=768;
    const auto result=wgpuDeviceCreateBuffer(g_device,&desc);
    const auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    const auto pixel=[&](U x,U offset) {
        auto source=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        source.texture=seal.color;source.origin={x,physical_h*50/display_h,0};
        auto destination=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=result;destination.layout.offset=offset;
        destination.layout.bytesPerRow=256;destination.layout.rowsPerImage=1;
        const WGPUExtent3D one{1,1,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&source,&destination,&one);
    };
    pixel(physical_w/32,0);pixel(physical_w-physical_w/32,256);pixel(physical_w/2,512);
    const auto command=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&command);wgpuCommandBufferRelease(command);wgpuCommandEncoderRelease(encoder);
    const auto check=[&](U offset,U expected,const char *label) {
        U value=0;
        need(read_back(result,4,&value,offset),"side-aperture readback failed");
        equal(value&0xffffffu,expected&0xffffffu,label);
    };
    check(0,wide?marker_l:background,"left triangle after offscreen target");
    check(256,wide?marker_r:background,"right sprite after offscreen target");
    check(512,background,"center must not change");
    wgpuBufferRelease(result);
}

void upload(U address, U color, U width = 2) {
    State s{};
    s.bitbltbuf = (std::uint64_t(address / 256) << 32) | (1ull << 48);
    s.trxreg = width | (1ull << 32);
    const U words[]{color, color};
    image_begin(s);
    image_data(reinterpret_cast<const std::uint8_t *>(words), width * 4);
}

void copy(U source, U destination) {
    State s{};
    s.bitbltbuf = source / 256 | (1ull << 16) | (std::uint64_t(destination / 256) << 32) | (1ull << 48);
    s.trxreg = 2 | (1ull << 32);
    local_copy(s);
}

void latched_palette_reuse() {
    // Start across the physical VRAM wrap. Texels select the first and last
    // lower-half entries; side effects in the upper half must not be sampled.
    constexpr U indices=320u*32u, a=0x3ffeu, b=323u*32u;
    constexpr U a0=0x822e5411u,a255=0x81a75bc3u,b0=0x8471db23u,changed=0x878c0ae4u;
    auto state=state_words(sentinel);
    const auto word=[&](U bp,U x,U y)->U& {return state[(address32(bp,1,x,y)&0x3fffffu)/4];};
    word(indices,0,0)=0;word(indices,1,0)=255u<<24;
    word(a,0,0)=a0;word(a,15,15)=a255;word(b,0,0)=b0;
    write_state(state,1,palette(0x99abcd12u));
    const auto tex0=[&](U bp,U psm,U csm=0,U csa=0) {
        return std::uint64_t(indices)|(1ull<<14)|(std::uint64_t(psm)<<20)|(1ull<<26)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(bp)<<37)|(std::uint64_t(csm)<<55)|(std::uint64_t(csa)<<56);
    };
    const auto full=[&] {load_clut(tex0(a,PSMT8H),0);};
    const auto draw_indices=[&](U x) {
        State s{};s.prim=0x116;s.prmodecont=s.colclamp=1;
        auto &c=s.ctx[0];c.frame=(target/page)|(1ull<<16);c.zbuf=1ull<<32;
        c.scissor=(63ull<<16)|(31ull<<48);c.tex0=tex0(a,PSMT8H);
        Vertex v[2]{};
        for(auto &p:v) {p.r=p.g=p.b=p.a=128;p.q=1.f;}
        v[0].x=x*16;v[1].x=(x+2)*16;v[1].y=16;v[1].u=32;v[1].v=16;
        ++g_setup_generation;
        draw(s,v,2);wait_idle();
    };
    const auto before=g_dispatches[kLoadClut];
    ps2::tail_trace::source_frame=1;
    full();const auto first_slot=g_clut_slot;
    draw_indices(0);
    // CSM2 writes the upper half only, between two otherwise equal latches.
    load_clut(tex0(b,PSMT4HL,1,16),1);wait_idle();
    full();need(g_clut_slot!=first_slot,"equal load did not reach a different physical slot");
    draw_indices(2);
    // Rewrite the last entry on the *other* physical page of the same CBP.
    State writer{};writer.bitbltbuf=(std::uint64_t(a)<<32)|(1ull<<48);
    writer.trxpos=(15ull<<32)|(15ull<<48);writer.trxreg=1|(1ull<<32);
    image_begin(writer);image_data(reinterpret_cast<const std::uint8_t *>(&changed),4);
    full();draw_indices(4);
    load_clut(tex0(b,PSMT4HL),0);draw_indices(6);
    need(g_dispatches[kLoadClut]==before+5,"all five physical CLUT loads must still execute in order");
    // A packed texel write may be newer than every palette load; it must not
    // hide the partial palette's identity or make aliases in the cache.
    upload(indices*256u,255u<<24,1);draw_indices(8);
    Mirror mirror;
    download(mirror.bytes.data(),target,page);
    constexpr U expected[]{a0,a255,a0,a255,a0,changed,b0,changed,changed,changed};
    for(U x=0;x<std::size(expected);++x)
        equal(mirror.word(address32(target/256,1,x,0))&0xffffffu,expected[x]&0xffffffu,"latched indexed texel");
}

void disjoint_import_retains_native() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U other=326u*page;
    write_state(state_words(sentinel),1,palette(0x9fbc7031u));
    std::bitset<512> target_pages;target_pages.set(target/page);
    sprite(ink);
    wait_idle();
    need(hw::dirty_surfaces_touch(target_pages),"first framebuffer did not retain its native producer");
    sprite(next,PSMCT32,0,false,0,0,0,0,PSMCT32,0,1,other);
    wait_idle();
    need(hw::dirty_surfaces_touch(target_pages)==!eager,"disjoint framebuffer import exported the first native producer");
    upload(other,second,1);
    wait_idle();
    need(hw::dirty_surfaces_touch(target_pages)==!eager,"disjoint DMA import exported the first native producer");
    Mirror m;
    download(m.bytes.data(),target,8);
    m.check(target,ink,"retained first framebuffer changed");
    download(m.bytes.data(),other,8);
    equal(m.word(other),second,"partial transfer lost its new value");
    equal(m.word(other+4),next,"partial transfer lost its untouched native neighbor");
}

void native_palette_latch() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U bp=target/256u, other=326u*32u;
    const auto seed=palette(0x9fbc7031u);
    auto packed=state_words(sentinel);
    for(U x=0;x<16;++x)packed[address32(other,1,x,0)/4]=0x80152031u+x;
    write_state(packed,1,seed);
    sprite(ink);
    sprite(next,PSMCT32,0,false,0,0,2);
    wait_idle();
    need(hw::has_dirty_surfaces(),"native palette producer was not retained");
    for(U x=0;x<4;++x)packed[address32(bp,1,x,0)/4]=x<2?ink:next;

    std::vector<U> tables;swizzle_tables(tables);
    std::array<U,kClutEntries> expected{};
    std::copy_n(seed.begin(),kClutEntries,expected.begin());
    const auto read=[&](U base,U format,U x,U y) {
        const bool half=format==PSMCT16 || format==PSMCT16S;
        const U ph=half?64u:32u, table=half?(format==PSMCT16?4096u:8192u):0u;
        const U byte=(base*256u+(x/64u+y/ph)*8192u+tables[table+(y%ph)*64u+(x&63u)])&0x3fffffu;
        const U word=packed[byte/4];
        return half?(word>>((byte&2u)*8u))&65535u:format==PSMCT24?word&0xffffffu:word;
    };
    const auto load=[&](U base,U format,bool full,bool csm,U csa) {
        load_clut((std::uint64_t(full?PSMT8H:PSMT4HL)<<20)|(std::uint64_t(base)<<37)|
                  (std::uint64_t(format)<<51)|(std::uint64_t(csm)<<55)|(std::uint64_t(csa)<<56),1);
        for(U k=0;k<(full?256u:16u);++k) {
            const U j=full?((k&~0x18u)|((k&8u)<<1u)|((k&16u)>>1u)):k;
            const U x=csm?k:full?j&15u:j&7u, y=csm?0u:full?j>>4u:j>>3u;
            const U start=csm?csa*16u:full?0u:(csa&15u)*16u;
            expected[(start+k)&511u]=read(base,format,x,y);
        }
    };
    const auto before=g_clut_source_native;
    load(bp,PSMCT32,true,false,0);
    // More than one CLUT_CHUNK, mixing packed and native producers,
    // CSM1 permutations, CSM2 rows and typed halfword aliases.
    for(U i=0;i<16;++i)load(other,PSMCT32,false,true,16+i);
    load(bp,PSMCT24,false,true,29);
    load(bp,PSMCT16,false,true,30);
    load(bp,PSMCT16S,false,true,31);
    wait_idle();
    equal(g_clut_source_native-before,eager?0u:1u,"native CLUT command admission");
    need(hw::has_dirty_surfaces()==!eager,"palette latch needlessly exported the framebuffer");
    std::array<U,kClutEntries> actual{};
    need(read_back(g_clut,sizeof(actual),actual.data(),std::uint64_t(g_clut_slot)*sizeof(actual)),
         "native palette readback failed");
    for(U i=0;i<kClutEntries;++i)equal(actual[i],expected[i],"ordered native palette entry");
}

void wrapped_palette_epochs() {
    constexpr U epochs=5, indices=320u*32u, other=326u*32u, partial_bp=327u*32u;
    const auto cbp=[](U e) { return (330u+e)*32u; };
    const auto color=[](U e) { return 0x80418230u+e*0x307u; };
    const auto partial_color=[](U entry) { return 0x80231ce0u+entry; };
    auto packed=state_words(sentinel);
    const auto put=[&](U bp,U x,U y,U value) {packed[address32(bp,1,x,y)/4]=value;};
    put(indices,0,0,0);
    for (U y=0;y<16;++y) for (U x=0;x<16;++x) {
        put(other,x,y,0x80e1a249u);
        for (U e=0;e<epochs;++e) put(cbp(e),x,y,color(e));
    }
    for (U x=0;x<16;++x) put(partial_bp,x,0,partial_color(x));
    const auto seed=palette(0x9fbc7031u);
    // Start immediately before wrap, then run more than a whole ring of real
    // allocations with no readback between logical submissions.
    const U start=kClutSlots-2;
    g_clut_slot=g_clut_cursor=start;
    write_state(packed,1,seed);
    const auto full=[](U bp) {
        load_clut((std::uint64_t(PSMT8H)<<20)|(std::uint64_t(bp)<<37),0);
    };
    const auto partial=[](U csa) {
        load_clut((std::uint64_t(PSMT4HL)<<20)|(std::uint64_t(partial_bp)<<37)|
                  (1ull<<55)|(std::uint64_t(csa)<<56),1);
    };
    const auto indexed_draw=[](U x) {
        sprite(0x80808080u,PSMCT32,0,false,0,0,x,indices/32,PSMT8H);
        emit_all();
    };
    for (U e=0;e<epochs;++e) {
        if (e) {
            const auto serial=g_serial;
            partial(29); // 513th load: cut, then seed from previous selected slot
            need(g_serial!=serial && g_clut_loads==1,"partial load did not cut the full logical epoch");
            indexed_draw(2*e-1);
        }
        full(cbp(e));
        const auto selected=g_clut_slot;
        full(other);
        emit_pre();
        full(cbp(e));
        need(g_clut_slot==selected && g_clut_cursor!=selected,"historical full latch was not rebound");
        for (U i=g_clut_loads;i<kClutSubmitLoads;++i) partial(30+(i&1));
        need(g_clut_loads==kClutSubmitLoads,"unexpected physical palette count");
        indexed_draw(2*e);
    }
    std::vector<U> vram, actual;
    U scale{};
    read_state(vram,scale,actual);
    need(scale==1 && g_clut_slot==(start+epochs*kClutSubmitLoads)%kClutSlots,"palette cursor did not wrap");
    for (U i=0;i<kClutEntries;++i) {
        const U expected=i<256 ? color(epochs-1) : i>=464 ? partial_color(i&15) : seed[i];
        equal(actual[i],expected,"wrapped palette entry");
    }
    for (U x=0;x<2*epochs-1;++x)
        equal(vram[address32(target/256,1,x,0)/4]&0xffffffu,color(x/2)&0xffffffu,"old indexed import pixel");
    std::printf("wrapped palette depth=%u mode=%d epochs=%u loads=%u checked_entries=%u\n",
                LiveSubmissions::limit(),post::mode(),epochs,epochs*kClutSubmitLoads,kClutEntries);
}

void paired_scene_epochs(bool include_upload) {
    constexpr U groups=12, marks_per_group=5, draws_per_mark=10, indices=320u*32u;
    auto packed=state_words(sentinel);
    packed[address32(indices,1,0,0)/4]=0u;
    const auto cbp=[](U group) { return (325u+group)*32u; };
    const auto color=[](U group) { return 0x80429d20u+group*0x101u; };
    for (U i=0;i<groups;++i) packed[address32(cbp(i),1,0,0)/4]=color(i);
    write_state(packed,1,palette(0xad25bc0fu));
    ps2::tail_trace::source_frame=1;
    const auto before=g_submits;
    const auto cluts=g_dispatches[kLoadClut];
    for (U i=0;i<groups;++i) {
        const auto tex=std::uint64_t(indices)|(1ull<<14)|(std::uint64_t(PSMT8H)<<20)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(cbp(i))<<37);
        load_clut(tex,0);
        for (U mark=0;mark<marks_per_group;++mark) {
            for (U j=0;j<draws_per_mark;++j)
                sprite(0x80120201u+j,PSMCT32,0,true,0x68,64,2*i,0,PSMCT32,300u+i,1);
            emit_all();
        }
        State s{};s.prim=0x116;s.prmodecont=s.colclamp=1;
        auto &c=s.ctx[0];c.frame=(target/page)|(1ull<<16);c.zbuf=0x01000000u|350u;
        c.test=0x10000u|(2u<<17);c.scissor=(63ull<<16)|(31ull<<48);c.tex0=tex;
        Vertex v[2]{};
        for (auto &p:v) { p.r=p.g=p.b=p.a=128;p.q=1.f;p.u=p.v=8;p.z=301u+i; }
        v[0].x=2*i*16;v[1].x=(2*i+2)*16;v[1].y=16;
        ++g_setup_generation;
        draw(s,v,2);
        // An older Z must not replace the final palette color across a cut.
        sprite(0x804c77ddu,PSMCT32,0,true,0,0,2*i,0,PSMCT32,300u+i,2);
        emit_all();
        if (include_upload && i==0) upload(410u*page,0x92705112u,1);
    }
    wait_idle();
    const auto submits=g_submits-before;
    ps2::tail_trace::source_frame=0;
    need(g_dispatches[kLoadClut]-cluts==groups,"mixed dense source lost actual CLUT dispatches");
    Mirror mirror;
    download(mirror.bytes.data(),target,page);
    constexpr U zbase=350u*page;
    download(mirror.bytes.data(),zbase,page);
    std::vector<U> tables;
    swizzle_tables(tables);
    for (U i=0;i<groups;++i) for (U x=2*i;x<2*i+2;++x) {
        equal(mirror.word(address32(target/256,1,x,0)),color(i),"coalesced palette/color ordering");
        equal(mirror.word(zbase+tables[2048+x])&0xffffffu,301u+i,"coalesced exact depth ordering");
    }
    if (include_upload) {
        download(mirror.bytes.data(),410u*page,4);
        equal(mirror.word(410u*page),0x92705112u,"refused mixed upload was lost");
    }
    std::printf("scene epoch submits=%llu\n",static_cast<unsigned long long>(submits));
}

void packed_clut_front(std::string_view boundary) {
    constexpr U loads=12, indices=320u*32u, zpage=350u;
    constexpr std::array<U,loads> parents{0,1,1,3,4,5,1,1,5,5,4,5};
    constexpr U ordinary_root=762;
    const bool world=boundary=="world";
    const bool middle=boundary=="middle", nibble=boundary=="nibble";
    const bool eligible=boundary=="clean" || world || middle || nibble;
    const auto geometry=std::make_shared<ps2::scene_source::WorldGeometry>();
    geometry->revision=1; geometry->count=2; geometry->topology=ps2::scene_source::WorldTopology::rectangle;
    geometry->vertices[0]={{-1,-1,0,1},{0,0},0x80808080u};
    geometry->vertices[1]={{1,1,0,1},{1,1},0x80808080u};
    ps2::scene_source::WorldDraw object;
    object.resource=1; object.lifetime=8000; object.frame=1; object.geometry=geometry; object.prim=6;
    object.source.version=ps2::scene_source::qmap_version; object.source.kind=ps2::scene_source::qmap_rectangle;
    object.source.local[0]=geometry->vertices[0].local;
    object.source.local[1]=geometry->vertices[1].local;
    object.source.billboard={ps2::scene_source::Vector{1,0,0,0},ps2::scene_source::Vector{0,1,0,0},ps2::scene_source::Vector{0,0,1,0}};
    auto &camera=object.source.camera;
    camera.identity=camera.generation=camera.sample=1;
    camera.view={ps2::scene_source::Vector{1,0,0,0},ps2::scene_source::Vector{0,1,0,0},
                 ps2::scene_source::Vector{0,0,1,0},ps2::scene_source::Vector{0,0,0,1}};
    camera.projection=camera.view; camera.axes=object.source.billboard;
    camera.eye={0,0,0,1}; camera.bias_zoom={0,0,1,0};
    const U root=boundary=="wrap" ? kClutSlots-7 : ordinary_root;
    const auto dst=[&](U step) { return (root+step)%kClutSlots; };
    const auto base=[&](U i) { return boundary=="alias" && i==8 ? target/256u : 0x2c00u+i*4u; };
    auto packed=state_words(sentinel);
    auto seed=palette(0x9fbc7031u);
    packed[address32(indices,1,0,0)/4]=0u;
    std::fill_n(packed.begin()+zpage*page/4,page/4,0u);
    for (U i=0;i<loads;++i) {
        if (boundary=="alias" && i==8) continue;
        for (U j=0;j<256;++j)
            packed[address32(base(i),1,j&15u,j>>4u)/4]=0x80429d20u+0x101u*i+0x1100u*j;
    }
    g_clut_slot=g_clut_cursor=root;
    write_state(packed,1,seed);
    ps2::tail_trace::source_frame=1;
    const auto before=g_dispatches[kLoadClut];
    for (U i=0;i<loads;++i) {
        // Exact f2614 CBP/destination and non-adjacent latch parents.
        const bool partial=boundary=="partial" && i==8;
        const U format=(partial || nibble) ? PSMT4HL : PSMT8H;
        const auto tex=std::uint64_t(indices)|(1ull<<14)|(std::uint64_t(format)<<20)|(1ull<<34)|(1ull<<35)|
            (std::uint64_t(base(i))<<37)|(partial ? (1ull<<55)|(16ull<<56) : 0);
        g_clut_slot=dst(parents[i]);
        load_clut(tex,1);
        emit_all();
        need(g_clut_slot==dst(i+1) && g_commands.back().pipeline==kLoadClut,
             "fixture did not allocate one physical palette");
        State s{};s.prim=0x116;s.prmodecont=s.colclamp=1;
        auto &c=s.ctx[0];c.frame=(target/page)|(1ull<<16);c.zbuf=0x01000000u|zpage;
        c.test=0x10000u|(2u<<17);c.scissor=(63ull<<16)|(31ull<<48);c.tex0=tex;
        if (world && i) {
            object.instance=i;
            object.source.anchor={float(2*i+1),7.f,float(301u+i),1.f};
            object.tint=0x8023116au;
            draw_world_geometry(s,object);
            continue;
        }
        Vertex v[2]{};
        for (auto &p:v) { p.r=p.g=p.b=p.a=128;p.q=1.f;p.u=p.v=8;p.z=301u+i; }
        v[0].x=2*i*16;v[1].x=(2*i+2)*16;v[1].y=16;
        ++g_setup_generation;
        draw(s,v,2);
        emit_all();
        need(g_commands.back().pipeline==kSceneDraw,"fixture lost the canonical scene mirror");
        // Production stream has one canonical raster at index 1. Later
        // batches stand in for resident scene actions, at their own frontier.
        if (i && !(middle && i==5)) g_commands.pop_back();
    }
    need(g_commands.size()==loads+1+unsigned(middle) && g_commands[1].pipeline==kSceneDraw && hw::scene_pending(),
         "fixture lost its actual command topology");
    wait_idle();
    const auto count=g_dispatches[kLoadClut]-before;
    const bool batched=eligible && ps2::os::env("AT1_PACKED_CLUT_FRONT_QA")!="0";
    need(count==(batched ? 2u+unsigned(middle) : loads),"unexpected physical palette dispatch count");

    std::uint64_t hash=0xcbf29ce484222325ull;
    const auto fold=[&](U value) { hash=(hash^value)*0x100000001b3ull; };
    std::array<U,kClutEntries> slot{};
    for (U i=0;i<=loads;++i) {
        need(read_back(g_clut,sizeof(slot),slot.data(),std::uint64_t(dst(i))*sizeof(slot)),
             "palette slot readback failed");
        for (U k=0;k<kClutEntries;++k) {
            if (!i || eligible) {
                const U j=(k&~0x18u)|((k&8u)<<1u)|((k&16u)>>1u);
                const bool inherited=!i || k>=(nibble ? 16u : 256u);
                const U x=nibble ? k&7u : j&15u, y=nibble ? k>>3u : j>>4u;
                const U expected=inherited ? seed[k] : packed[address32(base(i-1),1,x,y)/4];
                equal(slot[k],expected,"packed palette value or inherited upper half");
            }
            fold(slot[k]);
        }
    }
    std::vector<U> memory, final_palette;
    U scale{};
    read_state(memory,scale,final_palette);
    need(final_palette==std::vector<U>(slot.begin(),slot.end()),"guest save readback lost current palette");
    for (const auto value:memory) fold(value);
    if (boundary=="clean") {
        std::vector<U> tables;
        swizzle_tables(tables);
        for (U i=0;i<loads;++i) for (U x=2*i;x<2*i+2;++x) {
            equal(memory[address32(target/256u,1,x,0)/4],packed[address32(base(i),1,0,0)/4],
                  "indexed scene saw the wrong logical palette");
            equal(memory[zpage*page/4+tables[2048+x]/4]&0xffffffu,301u+i,"scene depth ordering");
        }
    }
    if (world) {
        std::vector<U> tables;
        swizzle_tables(tables);
        for (U i=1;i<loads;++i) for (U x=2*i;x<2*i+2;++x) {
            equal(memory[address32(target/256u,1,x,7)/4],0x8023116au,"world raster at ordered frontier");
            equal(memory[zpage*page/4+tables[2048+7*64+x]/4]&0xffffffu,301u+i,"world depth at ordered frontier");
        }
    }
    std::printf("packed CLUT boundary=%.*s dispatches=%llu slots=%u hash=%016llx\n",
                int(boundary.size()),boundary.data(),static_cast<unsigned long long>(count),loads+1,
                static_cast<unsigned long long>(hash));
}

void scoped_texture_reuse() {
    constexpr U tex = 320 * page, mip = 323 * page;
    upload(tex,first);upload(mip,second);wait_idle();
    std::vector<U> tables;
    swizzle_tables(tables);
    hw::TextureDecoder decoder;
    need(decoder.init(g_device,g_vram,g_tables,g_clut,g_scale,tables),"scoped decoder init");
    std::array<U,60> setup{};
    setup[0]=2; setup[12]=tex/256; setup[13]=1; setup[14]=PSMCT32;
    setup[15]=0x101; setup[52]=3; setup[53]=mip/256|(1u<<14);
    fmt_words(PSMCT32,setup[12],1,setup.data()+25);
    hw::texture_import::Pages reads;
    reads.set(tex/page);reads.set(mip/page);
    unsigned imports{};
    const auto decode=[&] {
        auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto texture=decoder.decode(enc,setup.data(),hw::texture_import::epoch,{},
            [&](std::uint64_t) { ++imports; },hw::texture_import::versions.revision(reads));
        auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
        return texture;
    };
    const auto a=decode();
    // An atlas cell can change its clamp window, fog, sampler state and active
    // palette without changing any of the imported CT32 texels or mip levels.
    for(U i=1;i<=32;++i) {
        setup[7]=2u<<24; setup[18]=(1u<<16)|(i&1u);
        setup[16]=2;setup[17]=i&15;setup[20]=i*257;setup[21]=i;setup[22]=i;
        setup[52]=3u|(i<<16);setup[54]=i;
        need(decode()==a,"draw-only atlas/fog/palette/LOD state decoded identical texels again");
    }
    setup[18]=4u<<16;
    const auto wider=decode();
    need(wider!=a && wider->width==5,"extended region must decode its extra texels");
    setup[18]=1u<<16;
    upload(dest,ink);wait_idle();
    need(decode()==a,"unrelated upload forced decoded texture eviction");
    copy(dest,mip);wait_idle();
    const auto b=decode();
    need(a!=b,"local copy into a mip reused a stale texture");
    U got{};
    need(read_back(b->pixels,4,&got,4*4),"read decoded mip");
    equal(got,ink,"decoded mip did not observe local copy");
    need(read_back(a->pixels,4,&got,4*4),"read previous decoded mip");
    equal(got,second,"a live draw's previous decoded mip changed");
    need(imports==3,"expected only original, expanded extent and changed mip imports");
}

void sync_download() {
    Mirror mirror;
    // Warm and re-read the exact bank/page that the draw will dirty.
    download(mirror.bytes.data(), target, page);
    mirror.check(target, sentinel, "initial download");
    sprite(ink);
    // No submit or display intervenes: sync download must flush and export.
    download(mirror.bytes.data(), target, page);
    mirror.check(target, ink, "sync download after queued draw");
    equal(mirror.word(target + 8), sentinel, "untouched CT32 cell");
    mirror.check_range(target, page);
    sprite(next);
    wait_idle(); // now dirty native bits from a prior submission, with no pending draw
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, next, "sync download after submitted draw");
}

void async_download() {
    Mirror old, latest;
    sprite(ink);
    wait_idle(); // there must still be a physical readback despite an empty CPU tape
    need(download_async(old.bytes.data(), target, page, 101), "first async read not admitted");
    need(!finish_download(102), "wrong serial finished an existing ticket");
    old.check(target, poison, "async mirror written before matching finish");
    sprite(next);
    wait_idle();
    reset_downloads(false); // soft reset preserves the existing ticket only
    need(finish_download(101), "first async read did not complete after soft reset");
    old.check(target, ink, "old async ticket saw newer draw");
    old.check_range(target, page);
    need(!finish_download(101), "async ticket delivered twice");
    need(download_async(latest.bytes.data(), target, page, 102), "next async read not admitted");
    need(finish_download(102), "next async read did not complete");
    latest.check(target, next, "next async ticket did not see the newer draw");
    latest.check_range(target, page);
}

void cache_after_native_author(bool async,bool mixed_depth=false) {
    namespace author = ::at1::effect_author;
    Mirror mirror;
    sprite(ink, PSMCT32, 0, true);
    download(mirror.bytes.data(), target, page);
    mirror.check(target, ink, "before the native-only writer");
    // The authored path schedules directly on the native attachment tape.
    // No packed primitive or upload is needed to make the cached page stale.
    const auto white = std::make_shared<author::RgbaImage>(author::RgbaImage{1, 1, {{255, 255, 255, 255}}});
    author::Group group;
    group.surfaces = {{{0, 0, 64, 32}}};
    group.images = {{1, author::Image::Rgba{white}, 1, false}};
    const auto v = [](int x, int y, int u, int v) { return author::SpriteVertex{16*x, 16*y, 200, u, v}; };
    group.passes.emplace_back(author::ImageQuad{0, 1, {v(0,0,0,0), v(2,0,16,0), v(0,1,0,16), v(2,1,16,16)},
        {{0,1,0,1}, author::Material::Blend::source_over, {}, false}, {}});
    const auto copies_before=exact_depth_copies;
    need(draw_authored_scene(group), "native-only writer refused");
    if(mixed_depth) {
        std::get<author::ImageQuad>(group.passes.front()).material.depth_write=true;
        need(draw_authored_scene(group), "depth-writing member refused");
    }
    if (async) {
        need(download_async(mirror.bytes.data(), target, page, 501), "native-only async readback refused");
        need(finish_download(501), "native-only async readback did not finish");
    } else {
        download(mirror.bytes.data(), target, page);
    }
    // Non-page readback bypasses page reuse and proves the producer actually
    // wrote the tested texels, even if the page-sized operation returned old bytes.
    Mirror control;
    download(control.bytes.data(), target, 8);
    equal(control.word(target) & 0xffffffu, 0x00ff00u, "native-only writer did not draw the first green cell");
    equal(control.word(target + 4) & 0xffffffu, 0x00ff00u, "native-only writer did not draw the second green cell");
    mirror.check(target, control.word(target), "page readback ignored pending native-only writer");
    equal(exact_depth_copies-copies_before,unsigned(mixed_depth),"authored exact-Z snapshot count");
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    const unsigned za=350*page+tables[2048]; // first Z24 word
    download(control.bytes.data(),za,4);
    equal(control.word(za)&0xffffffu,mixed_depth ? 200u : 0u,"authored Z24 after a grouped submission");
}

void upload_copy() {
    Mirror mirror;
    const auto passes_before=compute_passes;
    const auto uploads_before=g_dispatches[kUpload];
    const auto reads_before=g_dispatches[kCopyRead], writes_before=g_dispatches[kCopyWrite];
    upload(target, first);
    copy(target, dest);
    upload(target, second);
    download(mirror.bytes.data(), dest, 8);
    const auto transfer_passes=compute_passes-passes_before;
    need(g_dispatches[kUpload]-uploads_before==2 && g_dispatches[kCopyRead]-reads_before==1 &&
         g_dispatches[kCopyWrite]-writes_before==1,"ordered transfer dispatches changed");
    need(transfer_passes==1,"clean packed-memory transfers should share one compute pass");
    mirror.check(dest, first, "local copy must see older upload, not the later overwrite");
    mirror.check_range(dest, 8);
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, second, "source must contain the later upload");
    std::printf("four ordered transfer dispatches used %u compute pass(es)\n", transfer_passes);
}

void native_copy_upload() {
    Mirror mirror;
    constexpr U green_mask=0xff00;
    constexpr U drawn=(sentinel & (0xff000000u|green_mask)) | (ink & (0x00ffffffu&~green_mask));
    sprite(ink,PSMCT24,green_mask);
    copy(target, dest);
    // Update just one of the two cells in the same native attachment. The
    // sibling and the earlier local copy must still have the render's value.
    upload(target, second, 1);
    download(mirror.bytes.data(), dest, 8);
    mirror.check(dest, drawn, "local copy failed to export earlier native draw");
    download(mirror.bytes.data(), target, 8);
    equal(mirror.word(target), second, "one-cell host write was lost");
    equal(mirror.word(target + 4), drawn, "one-cell host write damaged sibling");
}

void copy_export_scope() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page;
    constexpr U green_mask=0xff00;
    constexpr U drawn=(sentinel & (0xff000000u|green_mask)) | (ink & (0x00ffffffu&~green_mask));
    constexpr U exact_depth=0x00432507u;
    U dispatches=0;
    for(unsigned which=0;which<6;++which) {
        write_state(state_words(sentinel),1,palette(0x9fbc7031));
        upload(dest,first,2);
        sprite(ink,PSMCT24,green_mask,which==5,0,0,0,0,PSMCT32,exact_depth);
        wait_idle();
        need(hw::has_dirty_surfaces(),"case has no live native owner to test");
        const auto before=g_copy_export_deferred;
        if (which==0) copy(dest,output);                         // both sides disjoint
        if (which==1) copy(target,output);                       // source overlap
        if (which>=2) {
            State s{};
            const bool wrapped=which==3, unknown=which==4, depth=which==5;
            const U source=wrapped?target:depth?350*page:dest, destination=which==2?target:output;
            s.bitbltbuf=source/256|(1ull<<16)|(std::uint64_t(destination/256)<<32)|(1ull<<48);
            if(which==2)s.bitbltbuf|=std::uint64_t(PSMCT24)<<56; // needs destination's old alpha
            if(unknown)s.bitbltbuf|=std::uint64_t(0x3f)<<24;    // unsupported footprint
            if(depth)s.bitbltbuf|=std::uint64_t(PSMZ24)<<24;
            if(wrapped)s.trxpos=2047;                          // second pixel wraps onto target
            s.trxreg=2|(1ull<<32);
            local_copy(s);
        }
        wait_idle();
        const U deferred=eager ? 0u : which==0 ? 2u : which==2 || which==5 ? 1u : 0u;
        equal(g_copy_export_deferred-before,deferred,"stroke uses wrong copy export boundary");
        dispatches+=deferred;
        need(hw::has_dirty_surfaces()==(!eager && (which==0 || which==5)),"copy lost its dirty attachment ownership");
        Mirror mirror;
        if(which!=2) {
            download(mirror.bytes.data(),output,8);
            if(which==3) {
                equal(mirror.word(output),sentinel,"wrapped source prefix");
                equal(mirror.word(output+4),drawn,"wrapped source lost native subword");
            } else mirror.check(output,which==1?drawn:which==5?exact_depth:first,"copied pixels");
        }
        download(mirror.bytes.data(),target,8);
        mirror.check(target,which==2 ? (drawn&0xff000000u)|(first&0xffffffu) : drawn,
                     "deferred native color or destination alpha was lost");
    }
    std::printf("copy export deferred=%u\n",dispatches);
}

void copy_native_color_source() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, second=0x904aaf21;
    write_state(state_words(sentinel),1,palette(0x9fbc7031));
    sprite(ink);
    sprite(second,PSMCT32,0,false,0,0,2);
    wait_idle();
    need(hw::has_dirty_surfaces(),"source framebuffer is not authoritative");
    const auto before=g_copy_source_native;
    const auto packed_reads=g_dispatches[kCopyRead];
    State s{};
    s.bitbltbuf=target/256|(1ull<<16)|(std::uint64_t(output/256)<<32)|(1ull<<48);
    s.trxpos=1|(1ull<<59); // nonzero source origin, then flip the two distinct cells
    s.trxreg=2|(1ull<<32);
    local_copy(s);
    wait_idle();
    equal(g_copy_source_native-before,!eager,"fully-owned copy did not select the direct source");
    equal(g_dispatches[kCopyRead]-packed_reads,eager,"direct source ran the old packed read");
    need(hw::has_dirty_surfaces()==!eager,"copy needlessly published the native source");
    // A subsequent renderer consumer must see the same destination, then a
    // packed CPU read must see both destination order and unmodified source.
    sprite(0,PSMCT32,0,false,0,0,4,output/page);
    Mirror mirror;
    download(mirror.bytes.data(),output,8);
    equal(mirror.word(output),second,"flipped first copy cell");
    equal(mirror.word(output+4),ink,"flipped second copy cell");
    download(mirror.bytes.data(),target,64);
    equal(mirror.word(target+4),ink,"copy changed its live source");
    equal(mirror.word(address32(target/256,1,4,0)),second,"native renderer sampled the wrong destination");
}

void copy_native_low_lanes() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, exact_depth=0x00432507u;
    for (bool depth : {false,true}) {
        write_state(state_words(sentinel),1,palette(0x9fbc7031));
        upload(output,first,2);
        sprite(ink,PSMCT24,0,depth,0,0,0,0,PSMCT32,exact_depth);
        wait_idle();
        const auto before=g_copy_source_native, packed_reads=g_dispatches[kCopyRead];
        const U source=depth ? 350*page : target;
        State s{};
        s.bitbltbuf=source/256|(1ull<<16)|(std::uint64_t(depth?PSMZ24:PSMCT24)<<24)
                    |(std::uint64_t(output/256)<<32)|(1ull<<48)|(std::uint64_t(PSMCT24)<<56);
        s.trxreg=2|(1ull<<32);
        local_copy(s);
        wait_idle();
        equal(g_copy_source_native-before,!eager,"native low-lane source did not replace packed read");
        equal(g_dispatches[kCopyRead]-packed_reads,eager,"native low-lane source still used packed read");
        need(hw::has_dirty_surfaces()==!eager,"copy needlessly published its source");
        Mirror mirror;
        download(mirror.bytes.data(),output,8);
        mirror.check(output,(first&0xff000000u)|((depth?exact_depth:ink)&0xffffffu),
                     "native low-lane value or destination alpha changed");
        download(mirror.bytes.data(),target,8);
        mirror.check(target,(sentinel&0xff000000u)|(ink&0xffffffu),"native color high lane changed");
    }
}

void copy_native_halfwords() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, exact_depth=0x00432507u;
    constexpr U expected_color=((ink&255u)>>3)|(((ink>>8&255u)>>3)<<5)|
                                (((ink>>16&255u)>>3)<<10)|((ink>>31)<<15);
    for (U psm : {PSMCT16, PSMCT16S, PSMZ16, PSMZ16S, PSMZ32}) {
        const bool depth=(psm&0x30)==0x30;
        write_state(state_words(sentinel),1,palette(0x9fbc7031));
        sprite(ink,depth?PSMCT32:psm,0,depth,0,0,0,0,PSMCT32,psm==PSMZ32 ? exact_depth : exact_depth&0xffffu,1,target,psm);
        wait_idle();
        const auto before=g_copy_source_native, packed_reads=g_dispatches[kCopyRead];
        State s{};
        const U source=depth ? 350*page : target;
        s.bitbltbuf=source/256|(1ull<<16)|(std::uint64_t(psm)<<24)|(std::uint64_t(output/256)<<32)|(1ull<<48);
        s.trxreg=2|(1ull<<32);
        local_copy(s);
        wait_idle();
        equal(g_copy_source_native-before,!eager,"native halfword/depth source did not replace packed read");
        equal(g_dispatches[kCopyRead]-packed_reads,eager,"halfword/depth copy used packed read");
        need(hw::has_dirty_surfaces()==!eager,"copy unnecessarily exported the source attachment");
        Mirror mirror;
        download(mirror.bytes.data(),output,8);
        mirror.check(output,!depth ? expected_color : psm==PSMZ32 ? exact_depth : exact_depth&0xffffu,
                     "copied halfword lost its RGB/alpha bits or integer depth");
    }
}

void copy_resident_color_formats(bool from_depth=false) {
    constexpr U output=133*page, from=target/256, to=output/256;
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    const auto half=[](U psm) {return psm==PSMCT16 || psm==PSMCT16S;};
    const auto raw=[&](U rgba,U psm) {
        if(!half(psm)) return rgba & (psm==PSMCT24?0xffffffu:~0u);
        return ((rgba&255u)>>3)|(((rgba>>8&255u)>>3)<<5)|(((rgba>>16&255u)>>3)<<10)|((rgba>>31)<<15);
    };
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    const auto address=[&](U bp,U psm,U x,U y) {
        return half(psm) ? bp*256+tables[(psm==PSMCT16?4096:8192)+64*y+x] : address32(bp,1,x,y);
    };
    constexpr std::array<U,4> palette_loss{0xa6b71983u,0x6cbf5c02u,0x1376aabfu,0xfc9d442du};
    constexpr std::array<U,4> formats{PSMCT32,PSMCT24,PSMCT16,PSMCT16S};
    constexpr std::array<U,4> depths{PSMZ32,PSMZ24,PSMZ16,PSMZ16S};
    const auto zmask=[](U z) { return z==PSMZ32 ? ~0u : z==PSMZ24 ? 0xffffffu : 0xffffu; };
    for (U sp:(from_depth?depths:formats)) for(U dp:formats) {
        // Reverse both axes for distinctly marked cells, across both raw
        // width and swizzle changes. Retain all native sample lanes.
        write_state(state_words(sentinel),1,palette(0x9fbc7031));
        native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
        sprite(ink,dp,0,false,0,0,2,0,PSMCT32,0,1,output);
        sprite(ink,dp,0,false,0,0,2,0,PSMCT32,0,1,output,PSMZ24,350,1);
        for(U i=0;i<4;++i)
            sprite(palette_loss[i],from_depth?PSMCT32:sp,0,from_depth,0,0,i%2,0,PSMCT32,
                   from_depth?palette_loss[i]&zmask(sp):0,1,target,from_depth?sp:PSMZ24,350,i/2);
        wait_idle();
        const auto count=g_copy_resident,reads=g_dispatches[kCopyRead],writes=g_dispatches[kCopyWrite];
        State st{};
        st.bitbltbuf=(from_depth?350u*32u:from)|(1ull<<16)|(std::uint64_t(sp)<<24)|
            (std::uint64_t(to)<<32)|(1ull<<48)|(std::uint64_t(dp)<<56);
        st.trxpos=(2ull<<32)|(3ull<<59);
        st.trxreg=2|(2ull<<32);
        local_copy(st);
        wait_idle();
        equal(g_copy_resident-count,!eager,"directed mixed-format color copy not admitted");
        equal(g_dispatches[kCopyRead]-reads,eager,"directed mixed-format copy used packed read");
        equal(g_dispatches[kCopyWrite]-writes,eager,"directed mixed-format copy used packed write");
        Mirror m;
        download(m.bytes.data(),output,128);
        const U mask=half(dp)?65535u:dp==PSMCT24?0xffffffu:~0u;
        for(U i=0;i<4;++i) {
            const U actual=m.word(address(to,dp,2+i%2,i/2));
            const auto word=from_depth?palette_loss[3-i]&zmask(sp):raw(palette_loss[3-i],sp);
            equal(actual&mask,word&mask,"directed copy changed the native source bit pattern");
            if(dp==PSMCT24) equal(actual>>24,sentinel>>24,"mixed-format CT24 copy changed destination high byte");
        }
    }
}

void copy_resident_rgb24() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, from=target/256, to=output/256;
    constexpr U green=0x01bcfe11, orange=0xf32ae7ff;
    auto initial=state_words(sentinel);
    initial[address32(to,1,2,0)/4]=0x27111111;
    initial[address32(to,1,3,0)/4]=0xce222222;
    initial[address32(to,1,4,0)/4]=0xb7333333;
    write_state(initial,1,palette(0x9fbc7031));
    native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
    capture_material_scale=g_scale;capture_material_planes=true;
    sprite(ink,PSMCT24,0,false,0,0,2,0,PSMCT32,0,1,output);
    sprite(ink,PSMCT24,0,false,0,0,4,0,PSMCT32,0,1,output);
    wait_idle();
    capture_material_planes=false;
    const auto color_plane=std::exchange(material_planes[0],nullptr);
    for(auto &plane:material_planes) {
        if(plane) wgpuTextureRelease(plane);
        plane=nullptr;
    }
    need(color_plane,"native CT24 attachment not captured");
    const auto pixels=[color_plane] {
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;bd.size=256;bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc;
        const auto b=wgpuDeviceCreateBuffer(g_device,&bd);
        const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=color_plane;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=b;to.layout={0,256,1};
        const WGPUExtent3D size{6*g_scale,1,1};
        wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&size);
        const auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(g_queue,1,&commands);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(enc);
        std::array<U,64> result{};
        need(read_back(b,sizeof(result),result.data()),"native CT24 color readback failed");
        wgpuBufferRelease(b);
        return result;
    };
    const auto before=pixels();
    sprite(green);
    sprite(orange,PSMCT32,0,false,0,0,2);
    wait_idle();
    const auto resident=g_copy_resident, reads=g_dispatches[kCopyRead], writes=g_dispatches[kCopyWrite];
    const auto copy=[](U sbase,U spsm,U sx,U dx) {
        State s{};
        s.bitbltbuf=sbase|(1ull<<16)|(std::uint64_t(spsm)<<24)|
            (std::uint64_t(to)<<32)|(1ull<<48)|(std::uint64_t(PSMCT24)<<56);
        s.trxreg=2|(1ull<<32);
        s.trxpos=sx|(std::uint64_t(dx)<<32);
        local_copy(s);
    };
    copy(from,PSMCT32,1,2); // source alpha differs from both destinations
    copy(to,PSMCT24,2,3);   // overlapping copy must observe the previous one
    wait_idle();
    equal(g_copy_resident-resident,2u*!eager,"native RGB-only transfer was not admitted");
    equal(g_dispatches[kCopyRead]-reads,2u*eager,"RGB-only transfer used packed read");
    equal(g_dispatches[kCopyWrite]-writes,2u*eager,"RGB-only transfer used packed write");
    need(hw::has_dirty_surfaces()==!eager,"native RGB-only transfer exported its attachments");
    const auto after=pixels();
    for (unsigned i=0;i<6*g_scale;++i) {
        equal(after[i]>>24,before[i]>>24,"RGB-only copy changed alpha in the native attachment");
        const auto x=i/g_scale;
        const auto color=x==2 || x==3 ? green : x==4 ? orange : before[i];
        equal(after[i]&0xffffffu,color&0xffffffu,"RGB-only copy rendered the wrong native sample");
    }
    wgpuTextureRelease(color_plane);
    Mirror m;
    download(m.bytes.data(),output,128);
    equal(m.word(address32(to,1,2,0)),0x27bcfe11,"RGB-only copy lost the first destination alpha");
    equal(m.word(address32(to,1,3,0)),0xcebcfe11,"RGB-only overlap did not preserve its own alpha");
    equal(m.word(address32(to,1,4,0)),0xb72ae7ff,"RGB-only overlap lost the second source color");
    equal(m.word(address32(to,1,5,0)),0x6d52be8e,"RGB-only transfer touched a neighboring pixel");
}

void copy_resident_halfwords() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, base=target/256, dst=output/256;
    constexpr U rare=0xffbbea13, unchanged=0xae437bf7;
    const auto rgba5551=[](U v) {
        return ((v&255u)>>3)|(((v>>8&255u)>>3)<<5)|(((v>>16&255u)>>3)<<10)|((v>>31)<<15);
    };
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    const auto address=[&](U bp,U psm,U x) {
        return bp*256+tables[(psm==PSMCT16 ? 4096 : 8192)+x];
    };
    const auto blit=[](U sbp,U sf,U dbp,U df,U sx,U dx,U w) {
        State s{};
        s.bitbltbuf=sbp|(1ull<<16)|(std::uint64_t(sf)<<24)|
            (std::uint64_t(dbp)<<32)|(1ull<<48)|(std::uint64_t(df)<<56);
        s.trxreg=w|(1ull<<32);
        s.trxpos=sx|(std::uint64_t(dx)<<32);
        local_copy(s);
    };
    for (const U psm : {PSMCT16, PSMCT16S}) {
        const U other=psm==PSMCT16 ? PSMCT16S : PSMCT16;
        write_state(state_words(sentinel),1,palette(0x9fbc7031));
        native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
        sprite(unchanged,other,0,false,0,0,34,0,PSMCT32,0,1,output);
        sprite(ink,psm);
        sprite(rare,psm,0,false,0,0,2);
        wait_idle();
        const auto resident=g_copy_resident, reads=g_dispatches[kCopyRead], writes=g_dispatches[kCopyWrite];
        blit(base,psm,base,psm,1,2,2);
        blit(base,psm,dst,other,2,33,2);
        wait_idle();
        equal(g_copy_resident-resident,2u*!eager,"native RGB5551 transfer was not admitted");
        equal(g_dispatches[kCopyRead]-reads,2u*eager,"RGB5551 transfer used packed read");
        equal(g_dispatches[kCopyWrite]-writes,2u*eager,"RGB5551 transfer used packed write");
        need(hw::has_dirty_surfaces()==!eager,"native RGB5551 transfer exported its attachments");
        Mirror m;
        download(m.bytes.data(),output,page);
        equal(m.word(address(dst,other,33))&65535u,rgba5551(ink),"RGB5551 overlap lost the first pixel");
        equal(m.word(address(dst,other,34))&65535u,rgba5551(rare),"RGB5551 overlap lost the second pixel or alpha");
        equal(m.word(address(dst,other,35))&65535u,rgba5551(unchanged),"RGB5551 transfer wrote the neighboring halfword");
    }
}

void copy_resident_attachments() {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    constexpr U output=133*page, untouched=0x904aaf21;
    write_state(state_words(sentinel),1,palette(0x9fbc7031));
    native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
    sprite(untouched,PSMCT32,0,false,0,0,0,0,PSMCT32,0,1,output);
    sprite(ink);
    wait_idle();
    const auto resident=g_copy_resident, packed_reads=g_dispatches[kCopyRead], packed_writes=g_dispatches[kCopyWrite];
    State s{};
    s.bitbltbuf=target/256|(1ull<<16)|(std::uint64_t(output/256)<<32)|(1ull<<48);
    s.trxreg=1|(1ull<<32);
    local_copy(s);
    wait_idle();
    equal(g_copy_resident-resident,!eager,"resident atlas copy was not admitted");
    equal(g_dispatches[kCopyRead]-packed_reads,eager,"resident copy ran packed read");
    equal(g_dispatches[kCopyWrite]-packed_writes,eager,"resident copy ran packed write");
    need(hw::has_dirty_surfaces()==!eager,"resident copy prematurely published its attachments");
    sprite(0,PSMCT32,0,false,0,0,4,output/page);
    Mirror mirror;
    download(mirror.bytes.data(),output,8);
    equal(mirror.word(output),ink,"resident destination did not receive the copied color");
    equal(mirror.word(output+4),untouched,"resident copy touched an unrelated destination cell");
    download(mirror.bytes.data(),target,64);
    equal(mirror.word(target),ink,"resident copy changed the source");
    equal(mirror.word(address32(target/256,1,4,0)),ink,"native sampler did not see the resident copy");
    // Copy on the same texture must snapshot the entire source before the
    // first write. Distinct cells expose an accidental feedback copy.
    sprite(untouched,PSMCT32,0,false,0,0,2);
    constexpr U second=0xf12cbb41;
    sprite(second,PSMCT32,0,false,0,0,4);
    wait_idle();
    const auto prior=g_copy_resident, before_read=g_dispatches[kCopyRead], before_write=g_dispatches[kCopyWrite];
    s.bitbltbuf=target/256|(1ull<<16)|(std::uint64_t(target/256)<<32)|(1ull<<48);
    s.trxpos=3|(4ull<<32); // copy cells 3,4 onto cells 4,5
    s.trxreg=2|(1ull<<32);
    local_copy(s);
    // Immediately consume the overlapping copy in another transfer, across
    // padded scratch rows. The second row was never touched by a draw.
    s.trxpos=4|(6ull<<32)|(1ull<<48);
    s.trxreg=2|(2ull<<32);
    local_copy(s);
    wait_idle();
    equal(g_copy_resident-prior,2u*!eager,"same-texture copy bypassed the native snapshot");
    equal(g_dispatches[kCopyRead]-before_read,2u*eager,"same-texture copy ran packed read");
    equal(g_dispatches[kCopyWrite]-before_write,2u*eager,"same-texture copy ran packed write");
    need(hw::has_dirty_surfaces()==!eager,"same-texture copy prematurely exported its attachment");
    download(mirror.bytes.data(),target,128);
    equal(mirror.word(address32(target/256,1,6,1)),untouched,"chained copy did not observe its producer");
    equal(mirror.word(address32(target/256,1,7,1)),second,"chained copy lost the second pixel");
    equal(mirror.word(address32(target/256,1,6,2)),sentinel,"copy row padding leaked into the next row");
    equal(mirror.word(address32(target/256,1,3,0)),untouched,"overlap changed its untouched source cell");
    equal(mirror.word(address32(target/256,1,4,0)),untouched,"overlap lost the first transferred cell");
    equal(mirror.word(address32(target/256,1,5,0)),second,"overlap did not snapshot the second transferred cell");

}

void copy_resident_depth(U format=PSMZ32,U source_format=PSMZ32) {
    const bool eager=ps2::os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    const U mask=format==PSMZ32 ? 0xffffffffu : format==PSMZ24 ? 0xffffffu : 0xffffu;
    const bool from_color=source_format<=PSMCT16S;
    const auto source_bits=[&](U rgba) {
        if(source_format==PSMCT16 || source_format==PSMCT16S)
            return ((rgba&255u)>>3)|(((rgba>>8&255u)>>3)<<5)|(((rgba>>16&255u)>>3)<<10)|((rgba>>31)<<15);
        const U source_mask=source_format==PSMZ32 || source_format==PSMCT32 ? 0xffffffffu :
                            source_format==PSMZ24 || source_format==PSMCT24 ? 0xffffffu : 0xffffu;
        return rgba&source_mask;
    };
    const bool reverse=format!=PSMZ32 || source_format!=PSMZ32;
    constexpr U output=133*page, src_z=350u, dst_z=351u;
    constexpr U rare=0xfabc1234u, low=0x225555u, unchanged=0x112233u, tail=0x667788u, old=0xb3445566u;
    write_state(state_words(sentinel),1,palette(0x9fbc7031));
    native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
    capture_material_scale=g_scale;
    capture_material_planes=true;
    sprite(ink,PSMCT32,0,true,0,0,0,0,PSMCT32,unchanged&mask,1,output,format,dst_z);
    sprite(ink,PSMCT32,0,true,0,0,2,0,PSMCT32,old,1,output,format,dst_z);
    sprite(ink,PSMCT32,0,true,0,0,4,0,PSMCT32,tail&mask,1,output,format,dst_z);
    wait_idle();
    if (format!=PSMZ32) {
        // Exercise preserved non-lane bits even though ordinary Z24/Z16
        // sprites initialize only their declared bit range.
        need(material_planes[1],"native depth attachment not captured");
        const std::vector<U> raw(2*g_scale*g_scale,old);
        auto raw_dst=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        raw_dst.texture=material_planes[1];raw_dst.origin={2*g_scale,0,0};
        const WGPUTexelCopyBufferLayout data{0,8*g_scale,g_scale};
        const WGPUExtent3D size{2*g_scale,g_scale,1};
        wgpuQueueWriteTexture(g_queue,&raw_dst,raw.data(),raw.size()*sizeof(U),&data,&size);
    }
    capture_material_planes=false;
    if (from_color) {
        sprite(rare,source_format);
        sprite(low,source_format,0,false,0,0,2);
    } else {
        sprite(ink,PSMCT32,0,true,0,0,0,0,PSMCT32,source_bits(rare),1,target,source_format,src_z);
        sprite(ink,PSMCT32,0,true,0,0,2,0,PSMCT32,source_bits(low),1,target,source_format,src_z);
    }
    wait_idle();
    const auto resident=g_copy_resident, reads=g_dispatches[kCopyRead], writes=g_dispatches[kCopyWrite];
    const auto blit=[&](U from,U to,U sx,U dx,U source_format,bool flip=false) {
        State s{};
        s.bitbltbuf=from*32u|(1ull<<16)|(std::uint64_t(source_format)<<24)|
            (std::uint64_t(to*32u)<<32)|(1ull<<48)|(std::uint64_t(format)<<56);
        s.trxreg=2|(1ull<<32);
        s.trxpos=sx|(std::uint64_t(dx)<<32)|(std::uint64_t(flip)<<59);
        local_copy(s);
    };
    blit(from_color?target/page:src_z,dst_z,1,2,source_format);
    blit(dst_z,dst_z,2,3,format,reverse); // overlap must snapshot the already-published exact destination
    wait_idle();
    equal(g_copy_resident-resident,2u*!eager,"native raw depth writes were not admitted");
    equal(g_dispatches[kCopyRead]-reads,2u*eager,"native depth transfer used packed read");
    equal(g_dispatches[kCopyWrite]-writes,2u*eager,"native depth transfer used packed write");
    need(hw::has_dirty_surfaces()==!eager,"native depth transfer exported the attachment");

    const unsigned w=64*g_scale,h=32*g_scale;
    const std::uint64_t bytes=std::uint64_t(w)*h*4;
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT; bd.size=3*bytes;
    bd.usage=WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst;
    const auto buffer=wgpuDeviceCreateBuffer(g_device,&bd);
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    for (unsigned i=0;i<material_planes.size();++i) {
        need(material_planes[i],"native local depth transfer needs retained color/exact/float planes");
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;from.texture=material_planes[i];
        if(i==2) from.aspect=WGPUTextureAspect_DepthOnly;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;to.buffer=buffer;to.layout={i*bytes,w*4,h};
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
    }
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    std::vector<U> image(3*w*h);
    need(read_back(buffer,bd.size,image.data()),"read native color and exact/float depth");
    const auto masked=[&](U value) { return value&mask; };
    const auto keep=(old&~mask);
    const U a=source_bits(rare),b=source_bits(low);
    const std::array expected{masked(unchanged),masked(unchanged),keep|masked(a),
        keep|masked(reverse?b:a),masked(reverse?a:b),masked(tail)};
    for(unsigned y=0;y<g_scale;++y) for(unsigned x=0;x<expected.size()*g_scale;++x) {
        const auto at=y*w+x;
        const auto z=expected[x/g_scale];
        equal(image[at],ink,"depth copy changed independent color");
        equal(image[w*h+at],z,"depth copy lost raw bits or overwrote an untargeted sample");
        equal(image[2*w*h+at],std::bit_cast<U>(float(std::min(z,0xffffffu))/16777216.f),
              "depth copy did not restore the hardware depth");
    }
    std::uint64_t digest=1469598103934665603ull;
    for(auto p:image) {digest^=p;digest*=1099511628211ull;}
    std::printf("resident depth three-plane witness=%016llx packed read/write=%llu/%llu\n",
        static_cast<unsigned long long>(digest),static_cast<unsigned long long>(g_dispatches[kCopyRead]-reads),
        static_cast<unsigned long long>(g_dispatches[kCopyWrite]-writes));
    wgpuBufferRelease(buffer);
    for(auto &tex:material_planes) {wgpuTextureRelease(tex);tex=nullptr;}
}

void binding_reuse() {
    // Consecutive native draws share the bind group, but still observe
    // their own setup and retain the last ordered color write.
    ps2::tail_trace::source_frame=1;
    for(unsigned i=0;i<32;++i) sprite(0x8040aa21u+i);
    Mirror mirror;
    download(mirror.bytes.data(),target,8);
    mirror.check(target,0x8040aa40u,"reused binding changed the ordered color write");
}

void render_pass_materials() {
    constexpr U slot_a=410,slot_b=411, tex_a=0xf7315c80,tex_b=0x827e395a;
    upload(slot_a*page,tex_a,2);
    upload(slot_b*page,tex_b,2);
    ps2::tail_trace::source_frame=1;
    // Distinct immutable decoded groups across LOp boundaries. The second
    // primitive covers the same pixels; using the first binding is visible.
    for (unsigned i=0;i<8;++i)
        sprite(0,PSMCT32,0,false,0,0,0,(i%2) ? slot_b : slot_a);
    Mirror mirror;
    download(mirror.bytes.data(),target,8);
    mirror.check(target,tex_b,"fused run used the wrong decoded source or order");
}

void circular_materials() {
    constexpr U first_tex=410, distinct=12, draws=32, w=64, h=32;
    const auto ink=[](U i) {return 0x80704030u+i*0x00050503u;};
    for (unsigned i=0;i<distinct;++i) upload((first_tex+i)*page,ink(i),2);
    native_scene_extent(w,h,w,h,false,{});
    ps2::tail_trace::source_frame=1;
    capture_material_planes=true;
    for (unsigned i=0;i<draws;++i)
        sprite(0,PSMCT32,0,true,0,0,2*i,first_tex+i%distinct,PSMCT32,100+i);
    flush_all();
    submit();
    capture_material_planes=false;
    constexpr std::uint64_t bytes=w*h*4;
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT; bd.size=3*bytes;
    bd.usage=WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst;
    const auto buffer=wgpuDeviceCreateBuffer(g_device,&bd);
    auto encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    for (unsigned i=0;i<material_planes.size();++i) {
        need(material_planes[i], "native material rotation did not capture all attachments");
        auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture=material_planes[i];
        if (i==2) from.aspect=WGPUTextureAspect_DepthOnly;
        auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=buffer; to.layout={i*bytes,w*4,h};
        const WGPUExtent3D size{w,h,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
    }
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);
    wgpuQueueSubmit(g_queue,1,&commands);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    std::array<U,3*w*h> image{};
    need(read_back(buffer,bd.size,image.data()),"native material color and two depth planes readback");
    for (unsigned x=0;x<w;++x) {
        equal(image[x],ink(x/2%distinct),"ordered circular color");
        equal(image[w*h+x],100+x/2,"ordered circular exact Z");
        equal(image[2*w*h+x],std::bit_cast<U>((100+x/2)/16777216.f),"ordered circular hardware Z");
    }
    std::uint64_t identity=1469598103934665603ull;
    for (auto v:image) {identity^=v;identity*=1099511628211ull;}
    std::printf("ordered circular three-plane witness=%016llx\n",static_cast<unsigned long long>(identity));
    wgpuBufferRelease(buffer);
    for (auto tex:material_planes) wgpuTextureRelease(tex);
}

void render_pass_alias() {
    ps2::tail_trace::source_frame=1;
    constexpr U draw_color=0xa5d47038u;
    sprite(draw_color); // dirty CT32 attachment, not packed memory
    sprite(0,PSMCT32,0,false,0,0,2,target/page,PSMCT24);
    Mirror mirror;
    download(mirror.bytes.data(),target,16);
    mirror.check(target,draw_color,"native writer changed its own pixels");
    // The source command freezes aliased memory at its batch boundary.
    equal(mirror.word(target+8)&0xffffff,sentinel&0xffffff,
          "an aliased CT24 read lost its frozen pre-write source");
}

void exact_blend() {
    ps2::tail_trace::source_frame=1;
    sprite(0x80404040);
    sprite(0x40c08020,PSMCT32,0,false,0x68,128); // (Cs - 0) * FIX + Cd, exact add
    Mirror mirror;
    download(mirror.bytes.data(),target,8);
    mirror.check(target,0x40ffc060u,"unit FIX blend differs from exact GS add/alpha");
    ps2::tail_trace::source_frame=2;
    // Same equation with fractional FIX keeps ordered integer composition.
    sprite(0xff28c864,PSMCT32,0,false,0x68,64);
    // Negative signed difference and source alpha above one must still be
    // composed against the immediately preceding overlapping write.
    sprite(0xff141464,PSMCT32,0,false,0x44);
    download(mirror.bytes.data(),target,8);
    mirror.check(target,0xff000036u,"fractional/overbright composition lost ordered integer blend");
    ps2::tail_trace::source_frame=3;
    sprite(0x12345678,PSMCT32,0,false,0x40); // A=B, D=Cd: preserve RGB, write alpha
    download(mirror.bytes.data(),target,8);
    mirror.check(target,0x12000036u,"cancelled source factor changed the destination RGB or alpha");
}

void exact_blend_clipped() {
    ps2::tail_trace::source_frame=1;
    sprite(0x80404040);
    Mirror mirror;
    download(mirror.bytes.data(),target,8);
    ps2::tail_trace::source_frame=2;
    // The triangle's bounding box overlaps the scissor, but the triangle
    // itself ends before the upper-left corner of that scissor.
    State s{};
    s.prim = 3u | 0x40u; // alpha-blended triangle
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.frame = (target / page) | (1ull << 16);
    c.zbuf = 1ull << 32;
    c.alpha = 0x68u | (64ull << 32); // Cd + Cs * 0.5
    c.scissor = 16ull | (63ull << 16) | (16ull << 32) | (31ull << 48);
    std::array<Vertex, 3> v{};
    v[1].x = v[2].y = 24 * 16;
    for (auto &p : v) { p.r = 100; p.g = p.b = 20; p.a = 255; p.q = 1; }
    const auto corner = ps2::gs::address32(target/256,1,16,16);
    const auto triangle = [&] {
        ++g_setup_generation;
        draw(s, v.data(), v.size());
        download(mirror.bytes.data(),target,page);
    };
    triangle();
    equal(mirror.word(corner),sentinel,"a clipped exact compose changed scissor pixels");
    // Exercise the SAT test in the opposite winding as well.
    std::swap(v[1],v[2]);
    triangle();
    equal(mirror.word(corner),sentinel,"a reverse-wound clipped compose changed scissor pixels");
    mirror.check(target,0x80404040u,"a clipped exact compose changed pixels outside the scissor");
    ps2::tail_trace::source_frame=3;
    v[2].x = v[1].y = 38*16;
    triangle();
    equal(mirror.word(corner),0xff623e44u,"a genuine scissor intersection lost destination RGB");
    mirror.check(target,0x80404040u,"exact compose escaped its scissor");
}

void exact_blend_depth() {
    constexpr U seed = 0x80404040, ink = 0xffc08020;
    ps2::tail_trace::source_frame = 1;
    sprite(seed,PSMCT32,0,true,0,0,0,0,PSMCT32,0x00345678u);
    Mirror mirror;
    download(mirror.bytes.data(),target,8);
    mirror.check(target,seed,"exact compose test failed to seed color");
    ps2::tail_trace::source_frame = 2;
    // Depth tests must use the primitive's exact integer Z at retained
    // destination coordinates, not the color shadow or hardware normalization.
    sprite(ink,PSMCT32,0,true,0x68,64,0,0,PSMCT32,0x00345677u,2);
    download(mirror.bytes.data(),target,8);
    mirror.check(target,seed,"one-bit-smaller depth passed exact compose");
    sprite(ink,PSMCT32,0,true,0x68,64,0,0,PSMCT32,0x00345679u,2);
    download(mirror.bytes.data(),target,8);
    mirror.check(target,0xffa08050u,"ordered destination RGB or one-bit-larger depth was lost");
}

void restore_state() {

    auto expected = state_words(first);
    auto expected_palette = palette(0x326ba701);
    const auto old_palette = palette(0x9fbc7031);
    Mirror canceled, mirror;
    sprite(ink, PSMCT24);
    std::vector<U> saved, saved_palette;
    U scale = 0;
    read_state(saved, scale, saved_palette);
    need(scale > 0 && saved.size() == expected.size() * scale * scale, "bad saved grid size");
    for (U sample = 0; sample < scale * scale; ++sample) {
        equal(saved[target / 4 * scale * scale + sample], (sentinel & 0xff000000) | (ink & 0xffffff),
              "read_state failed to export CT24 RGB or preserve the high byte");
    }
    need(saved_palette == old_palette, "initial CLUT read_state mismatch");
    need(download_async(canceled.bytes.data(), target, page, 201), "restore cancellation ticket not admitted");
    write_state(expected, 1, expected_palette);
    need(!finish_download(201), "restore did not cancel the old ticket");
    canceled.check(target, poison, "restore delivered an obsolete async ticket");
    download(mirror.bytes.data(), target, page);
    mirror.check(target, first, "CPU read after restore saw stale surface");
    read_state(saved, scale, saved_palette);
    need(saved_palette == expected_palette, "restored CLUT mismatch");
    for (std::size_t w = 0; w < expected.size(); ++w)
        for (U sample = 0; sample < scale * scale; ++sample)
            equal(saved[w * scale * scale + sample], expected[w], "restored packed word mismatch");
    // A partial draw is the first new native producer after load. It must
    // import the restored destination's green channel, not the old attachment.
    constexpr U green_mask = 0x0000ff00;
    sprite(next, PSMCT24, green_mask);
    download(mirror.bytes.data(), target, 8);
    mirror.check(target, (first & (0xff000000 | green_mask)) | (next & (0xffffff & ~green_mask)),
                 "post-load CT24 draw lost restored green or CT32 high byte");
}
} // namespace

int main(int argc, char **argv) {
    try {
        need(argc == 2, "expected a case name");
        const std::string_view name(argv[1]);
        fixture_build_tables();
        need(init(Mode::primary), "headless GPU init failed");
        write_state(state_words(sentinel), 1, palette(0x9fbc7031));
        if (name == "sync") sync_download();
        else if (name == "async") async_download();
        else if (name == "authored-sync") cache_after_native_author(false);
        else if (name == "authored-async") cache_after_native_author(true);
        else if (name == "upload-copy") upload_copy();
        else if (name == "native-copy-upload") native_copy_upload();
        else if (name == "copy-export-scope") copy_export_scope();
        else if (name == "copy-native-source") copy_native_color_source();
        else if (name == "copy-native-low-lanes") copy_native_low_lanes();
        else if (name == "copy-native-halfwords") copy_native_halfwords();
        else if (name == "copy-resident-color-formats") copy_resident_color_formats();
        else if (name == "copy-resident-rgb24") copy_resident_rgb24();
        else if (name == "copy-resident-halfwords") copy_resident_halfwords();
        else if (name == "copy-resident") copy_resident_attachments();
        else if (name == "copy-resident-z32") copy_resident_depth();
        else if (name == "copy-resident-z-to-color") copy_resident_color_formats(true);
        else if (name == "copy-resident-color-to-z") {
            for(U dp:{PSMZ32,PSMZ24,PSMZ16,PSMZ16S})
                for(U sp:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S}) copy_resident_depth(dp,sp);
        }
        else if (name == "copy-resident-z32-from-z24") copy_resident_depth(PSMZ32,PSMZ24);
        else if (name == "copy-resident-z32-from-z16") copy_resident_depth(PSMZ32,PSMZ16);
        else if (name == "copy-resident-z32-from-z16s") copy_resident_depth(PSMZ32,PSMZ16S);
        else if (name == "copy-resident-z24") copy_resident_depth(PSMZ24);
        else if (name == "copy-resident-z16") copy_resident_depth(PSMZ16);
        else if (name == "copy-resident-z16s") copy_resident_depth(PSMZ16S);
        else if (name == "restore") restore_state();
        else if (name == "binding-reuse") binding_reuse();
        else if (name == "render-pass-materials") render_pass_materials();
        else if (name == "circular-materials") circular_materials();
        else if (name == "render-pass-alias") render_pass_alias();
        else if (name == "exact-blend") exact_blend();
        else if (name == "exact-blend-clipped") exact_blend_clipped();
        else if (name == "exact-blend-depth") exact_blend_depth();
        else if (name == "complete-import") fixture_complete_import();
        else if (name == "mip-chain") fixture_mip_chain();
        else if (name == "sparse-import") fixture_sparse_import();
        else if (name == "authored-mixed-depth") cache_after_native_author(false,true);
        else if (name == "packed-texture-import") fixture_packed_texture_import();
        else if (name == "scoped-texture-reuse") scoped_texture_reuse();
        else if (name == "latched-palette-reuse") latched_palette_reuse();
        else if (name.starts_with("packed-clut-front-")) packed_clut_front(name.substr(18));
        else if (name == "disjoint-import-native") disjoint_import_retains_native();
        else if (name == "native-palette-latch") native_palette_latch();
        else if (name == "wrapped-palette-epochs") wrapped_palette_epochs();
        else if (name == "paired-scene-epochs") paired_scene_epochs(false);
        else if (name == "paired-scene-epochs-upload") paired_scene_epochs(true);
        else if (name == "bridge-plane-order") fixture_bridge_plane_order();
        else if (name == "bridge-independent-planes") fixture_bridge_independent_planes();
        else if (name == "bridge-custom-chart") fixture_bridge_plane_order(true);
        else if (name == "bounded-dma-import") fixture_bounded_dma_import();
        else if (name == "partial-alias-import") fixture_partial_alias_import();
        else if (name == "wide-after-offscreen") side_after_offscreen(true);
        else if (name == "classic-after-offscreen") side_after_offscreen(false);
        else if (name == "wide-textured-after-offscreen") side_after_offscreen(true,true);
        else if (name == "classic-textured-after-offscreen") side_after_offscreen(false,true);
        else if (name == "fitted-16x10-after-offscreen") side_after_offscreen(true,true,768,480);
        else if (name == "wide-qhd-after-offscreen") side_after_offscreen(true,true,2560,1440);
        else if (name == "custom-after-offscreen") side_after_offscreen(true,true,640,300,::at1::camera::AspectRatio{32,15});
        else need(false, "unknown case");
        wait_idle();
        std::printf("PASS %s\n", argv[1]);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s: %s\n", argc == 2 ? argv[1] : "fixture", e.what());
        return 1;
    }
}
