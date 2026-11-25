// Asset-free live GS -> native painter regression; built by run_ct16_mixed_stripes_wgpu.py.
#include "mixed_stripes_offscreen_gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs::gpu::hw {
void measured_scene_prepare(WGPUBuffer arena, SceneCommandAt command_at) {
    if (os::env("AT1_CT16_COALESCE")!="1") command_at=nullptr;
    else if (!command_at) command_at=+[](std::uint32_t i) {
        const auto &c=g_commands.at(i);
        if (c.pipeline==kLoadClut) return SceneCommand::palette;
        if (c.pipeline==kRaster && !c.mip && !c.covered_strips) return SceneCommand::raster;
        return SceneCommand::barrier;
    };
    scene_prepare(arena,command_at);
}
}

namespace meter {
// The strict wave blend is additive, so pixels by themselves cannot detect
// a permutation. Observe the submitted native vertex ranges as well as pixels.
constexpr unsigned stride = 48, rgba_offset = 12; // hwdraw.cpp's Vtx layout
bool enabled;
unsigned passes, compute_passes, draws;
WGPUBuffer uploaded, bound, vram;
WGPUComputePipeline raster{}, palette{}, dense{}, current{};
std::vector<char> compute_order;
std::vector<std::uint8_t> vertices;
std::vector<std::uint32_t> order;
std::vector<std::array<unsigned,4>> scissors;
bool valid = true;
}
extern "C" {
void __real_wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer, std::uint64_t, const void*, size_t);
void __wrap_wgpuQueueWriteBuffer(WGPUQueue q, WGPUBuffer b, std::uint64_t offset, const void* p, size_t n) {
    if (meter::enabled && b==meter::vram) meter::valid=false;
    if (meter::enabled && (wgpuBufferGetUsage(b) & WGPUBufferUsage_Vertex)) {
        meter::valid &= !offset;
        meter::uploaded = b;
        auto data = static_cast<const std::uint8_t*>(p);
        meter::vertices.assign(data, data+n);
    }
    __real_wgpuQueueWriteBuffer(q,b,offset,p,n);
}
WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder, const WGPUComputePassDescriptor*);
WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e, const WGPUComputePassDescriptor* d) {
    if (meter::enabled) { ++meter::compute_passes; meter::current=nullptr; }
    return __real_wgpuCommandEncoderBeginComputePass(e,d);
}
void __real_wgpuComputePassEncoderSetPipeline(WGPUComputePassEncoder,WGPUComputePipeline);
void __wrap_wgpuComputePassEncoderSetPipeline(WGPUComputePassEncoder e,WGPUComputePipeline p) {
    if (meter::enabled) meter::current=p;
    __real_wgpuComputePassEncoderSetPipeline(e,p);
}
void __real_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder,unsigned,unsigned,unsigned);
void __wrap_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder e,unsigned x,unsigned y,unsigned z) {
    if (meter::enabled) meter::compute_order.push_back(meter::current==meter::raster ? 'R' : meter::current==meter::palette ? 'L' : meter::current==meter::dense ? 'N' : '?');
    __real_wgpuComputePassEncoderDispatchWorkgroups(e,x,y,z);
}
WGPURenderPassEncoder __real_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder, const WGPURenderPassDescriptor*);
WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder e, const WGPURenderPassDescriptor* d) {
    if (meter::enabled) { ++meter::passes; meter::bound = nullptr; }
    return __real_wgpuCommandEncoderBeginRenderPass(e,d);
}
void __real_wgpuRenderPassEncoderSetVertexBuffer(WGPURenderPassEncoder, unsigned, WGPUBuffer, std::uint64_t, std::uint64_t);
void __wrap_wgpuRenderPassEncoderSetVertexBuffer(WGPURenderPassEncoder e, unsigned slot, WGPUBuffer b, std::uint64_t offset, std::uint64_t size) {
    if (meter::enabled && slot==0) { meter::valid &= !offset; meter::bound=b; }
    __real_wgpuRenderPassEncoderSetVertexBuffer(e,slot,b,offset,size);
}
void __real_wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder,unsigned,unsigned,unsigned,unsigned);
void __wrap_wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder e,unsigned x,unsigned y,unsigned w,unsigned h) {
    if (meter::enabled) meter::scissors.push_back({x,y,w,h});
    __real_wgpuRenderPassEncoderSetScissorRect(e,x,y,w,h);
}
void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder, unsigned, unsigned, unsigned, unsigned);
void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder e, unsigned n, unsigned instances, unsigned first, unsigned first_instance) {
    using namespace meter;
    if (enabled) {
        ++draws;
        if (!bound || bound!=uploaded || n%6 || instances!=1 || (first+n)*stride>vertices.size()) valid=false;
        else for (unsigned i=first;i<first+n;i+=6) {
            float color[4];
            std::memcpy(color,vertices.data()+i*stride+rgba_offset,sizeof color);
            order.push_back(unsigned(color[0]) | unsigned(color[1])<<8 | unsigned(color[2])<<16 | unsigned(color[3])<<24);
        }
    }
    __real_wgpuRenderPassEncoderDraw(e,n,instances,first,first_instance);
}
}

namespace ps2::gs { void build_tables(); extern std::uint32_t g_offz16s[64][64]; }
namespace ps2::gs::gpu { namespace {
using U = std::uint32_t;
using Sprite = std::array<Vertex,2>;
constexpr U W=64, H=48, pc_w=512, pc_h=192, src=0x3000, zbp=0x1000, capture=0x800;
constexpr U bg=0x00100c08, reader=0x00233951;
constexpr U red=0x20000080, green=0x20008000, white=0x10808080, blue=0x10800000;
constexpr U yellow=0x10008080, cyan=0x20808000, purple=0x10800080;
void need(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
void pixel(U got,U expected,const char* where) {
    if (got!=expected) {
        std::cerr<<where<<": got "<<std::hex<<got<<", expected "<<expected<<std::dec<<'\n';
        throw std::runtime_error(where);
    }
}
State frame(U bp,U psm,U w,U h) {
    State s{}; s.prmodecont=s.colclamp=1; s.prim=6;
    s.ctx[0].frame=(bp/32)|(1ull<<16)|(std::uint64_t(psm)<<24);
    s.ctx[0].scissor=(std::uint64_t(w-1)<<16)|(std::uint64_t(h-1)<<48);
    return s;
}
Sprite sprite(U x,U y,U w,U h,U color,U depth=0) {
    Sprite out{};
    for (U j=0;j<2;++j) {
        auto &p=out[j]; p.x=x+j*w; p.y=y+j*h; p.z=depth; p.q=1;
        p.r=color; p.g=color>>8; p.b=color>>16; p.a=color>>24;
    }
    return out;
}
void kick(const State &s,const Sprite &v) { ++g_setup_generation; draw(s,v.data(),2); }
void save(const std::string &path,const std::vector<U> &data) {
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(U));
    out.close(); need(bool(out),"save readback");
}
void enable_ordered_raster() {
    // Same windows renderer, but no surface. Bind the production native entry
    // headlessly with the immutable SCALE=1/TILE pair used on this adapter.
    WGPUShaderSourceWGSL wg=WGPU_SHADER_SOURCE_WGSL_INIT; wg.code=view(kGsShader);
    WGPUShaderModuleDescriptor sd=WGPU_SHADER_MODULE_DESCRIPTOR_INIT; sd.nextInChain=&wg.chain;
    const auto module=wgpuDeviceCreateShaderModule(g_device,&sd);
    WGPUConstantEntry cs[2]{WGPU_CONSTANT_ENTRY_INIT,WGPU_CONSTANT_ENTRY_INIT};
    cs[0].key=view("SCALE"); cs[0].value=1;
    cs[1].key=view("TILE"); cs[1].value=g_tile;
    WGPUComputePipelineDescriptor cd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cd.layout=g_pipeline_layout; cd.compute.module=module; cd.compute.entryPoint=view("raster_native");
    cd.compute.constantCount=2; cd.compute.constants=cs;
    g_raster_native=wgpuDeviceCreateComputePipeline(g_device,&cd);
    wgpuShaderModuleRelease(module);
    need(g_raster_native,"native ordered painter");
}
int ordered_classic() {
    enable_ordered_raster();
    WGPUBindGroupLayoutEntry e[2]{WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (unsigned i=0;i<2;++i) { e[i].binding=i; e[i].visibility=WGPUShaderStage_Fragment; }
    e[0].buffer.type=WGPUBufferBindingType_ReadOnlyStorage; e[1].buffer.type=WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT; ld.entryCount=2; ld.entries=e;
    g_blit_layout=wgpuDeviceCreateBindGroupLayout(g_device,&ld);
    g_blit_params=make_buffer(32,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
    g_surface_width=259; g_surface_height=143; g_render_percent=125;
    const auto fitted=original_output_rect();
    const auto s=native_video::scene_extent(fitted.width,fitted.height,g_render_percent);
    prepare_dense_classic(g_surface_width,g_surface_height,g_render_percent);
    const auto packed=g_dense_classic_pool;
    need(packed && packed->depth_at,"configured drawable reserves packed color and depth");
    need(wgpuBufferGetSize(packed->pixels)==std::uint64_t(packed->depth_at)*8,"one bounded two-plane allocation");
    native_scene_extent(s.width,s.height,W,H,false);
    auto solid=frame(0,PSMCT24,W,H);
    solid.ctx[0].zbuf=(0xaull<<24)|(zbp/32); solid.ctx[0].test=0x30000;
    kick(solid,sprite(0,0,W*16,H*16,bg,7));
    flush_all();
    need(g_dense_classic.target==packed && g_dense_classic.depth_ready &&
         g_param_records[g_commands.back().param][16]==packed->depth_at,"depth seed uses the prepared Z plane");
    solid.ctx[0].test=0x50000;
    solid.ctx[0].zbuf|=1ull<<32;
    kick(solid,sprite(0,0,32*16,H*16,reader,6));
    kick(solid,sprite(32*16,0,32*16,H*16,reader,8));
    flush_all();
    const DisplaySource source{.fbp=0,.fbw=1,.psm=PSMCT24,.width=W,.height=H};
    U blit[8]{};
    const auto seal=[&](const DisplaySource &d, native_video::Rect rect, std::uint64_t id, bool wide) {
        return seal_pc_scene(d,rect,blit,id,wide,wide);
    };
    need(seal(source,fitted,1,false),"a true 4:3 sprite source should seal the ordered raster");
    need(blit[0]==s.width && blit[1]==s.height && (blit[7]&kBlitScene),"ordered raster must be actual native extent");
    const auto pitch=blit[3];
    submit();
    std::vector<U> pixels(pitch*s.height);
    need(read_back(g_scene_pixels,pixels.size()*4,pixels.data()),"native classic readback");
    pixel(pixels[s.height/2*pitch+3]&0xffffff,bg,"masked lower depth rejects at native lattice");
    pixel(pixels[s.height/2*pitch+(s.width-3)]&0xffffff,reader,"masked higher depth passes at native lattice");
    // A writer outside the admitted setup still modifies the guest picture;
    // the previous retained native content must not masquerade as this source.
    auto alias=solid; alias.prim|=16|256;
    alias.ctx[0].tex0=(1ull<<14)|(1ull<<20)|(6ull<<26)|(6ull<<30);
    auto pair=sprite(8*16,8*16,16*16,16*16,0x80808080,8);
    pair[1].u=16*16; pair[1].v=16*16;
    kick(alias,pair); flush_all();
    need(!seal(source,fitted,2,false),"physical feedback must revoke retained native validity");
    submit(); need(wait_gpu(),"complete fallback negative control");

    const DisplaySource ct32{.fbp=0,.fbw=1,.psm=PSMCT32,.width=W,.height=H};
    std::vector<U> guest(kMemorySize/4);
    for (bool wrap : {false,true}) {
        auto clear=frame(0,PSMCT32,W,H);
        kick(clear,sprite(0,0,W*16,H*16,bg)); flush_all();
        auto writer=wrap?frame(0x3fe0,PSMCT32,W,H):frame(0,PSMCT32,65,H);
        kick(writer,sprite(wrap?0:64*16,wrap?32*16:0,16,16,reader)); flush_all();
        need(!seal(ct32,fitted,wrap?4:3,false),"aliased row must revoke the native attachment");
        submit();
        need(read_back(g_vram,guest.size()*4,guest.data()),"alias guest readback");
        U fmt[5]; fmt_words(PSMCT32,0,1,fmt);
        pixel(guest[word_at(fmt,0,wrap?0u:32u)]&0xffffff,reader,"canonical alias still reaches the visible row");
    }
    auto repeat=frame(0,PSMCT32,W,H);
    kick(repeat,sprite(0,0,W*16,H*16,0x0080a0c0)); flush_all();
    need(g_dense_classic.target==packed && !g_dense_classic.depth_ready &&
         g_param_records[g_commands.back().param][16]==0,"color seed does not expose old depth");
    repeat.prim|=16|256;
    repeat.ctx[0].tex0=0x3fe0u|(1ull<<14)|(6ull<<26)|(3ull<<30);
    repeat.ctx[0].clamp=(3ull<<2)|(32ull<<24); // region repeat wraps page 511 onto visible page 0
    auto sample=sprite(0,0,16,16,0x80404040);
    sample[0].v=sample[1].v=32*16;
    kick(repeat,sample); flush_all();
    need(!seal(ct32,fitted,5,false),"effective region repeat can alias outside nominal TEX0");
    submit();
    need(read_back(g_vram,guest.size()*4,guest.data()),"region repeat guest readback");
    pixel(guest[0]&0xffffff,0x405060,"canonical region repeat still samples the pre-draw pixel");

    g_options.widescreen=true;
    (void)seal(ct32,fitted,6,false);
    submit();
    need(!g_scene_target_wide && g_hardware_scene_wide,"a classic source must not turn off the prepared wide path");
    auto next=frame(0,PSMCT24,W,H);
    kick(next,sprite(0,0,W*16,H*16,bg)); flush_all();
    kick(next,sprite(16*16,16*16,32*16,16*16,reader)); flush_all();
    const auto wide=native_video::fit(static_cast<int>(g_surface_width),static_cast<int>(g_surface_height),true);
    const auto wide_size=native_video::scene_extent(wide.width,wide.height,g_render_percent);
    need(seal(source,wide,7,true),"first complete wide source after classic must not use 4:3 fallback");
    need(blit[0]==wide_size.width && blit[1]==wide_size.height,"wide source must use the wide projection target");
    submit(); need(wait_gpu(),"complete mixed-projection sequence");
    need(g_dense_classic_pool==packed && !g_dense_classic.target,"widescreen revokes content, not storage");
    native_scene_extent(s.width,s.height,W,H,false,wide_size,true);
    kick(next,sprite(16*16,16*16,32*16,16*16,reader)); flush_all();
    need(!g_dense_classic.target,"return to 4:3 must not revive an old bank from storage alone");
    kick(next,sprite(0,0,W*16,H*16,bg)); flush_all();
    need(g_dense_classic.target==packed,"a new 4:3 clear reuses the original packed buffer");
    submit(); need(wait_gpu(),"complete reseeded classic bank");
    native_scene_extent(259,143,W,H,true);
    need(g_dec_on && g_id.slot.size()==kClutSlots,"native effect key needs the production texture identity tracker");
    const auto paint=[&] {
        auto seed=frame(src,PSMCT16,32,32);
        kick(seed,sprite(0,0,32*16,32*16,0));
        seed.prim|=16|256; seed.texa=0x8000000080ull;
        seed.ctx[0].tex0=0x2000u|(2ull<<14)|(std::uint64_t(PSMT8)<<20)|(5ull<<26)|(5ull<<30);
        auto sample=sprite(0,0,16*16,16*16,0x80808080);
        sample[1].u=16*16; sample[1].v=16*16;
        kick(seed,sample); flush_all();
        need(g_dense_effect.target && g_dense_effect.immutable,"complete indexed producer should memoize its native painting");
        submit(); need(wait_gpu(),"complete native effect paint");
        return g_dense_effect.target;
    };
    const auto palette=[&](unsigned slot,U color,std::uint64_t id) {
        g_clut_slot=slot; g_id.slot[slot].fill(0xd00d); g_id.slot[slot][0]=id;
        wgpuQueueWriteBuffer(g_queue,g_clut,std::uint64_t(slot)*kClutEntries*4,&color,4);
    };
    palette(1,0x800000f8,1);
    const auto red_effect=paint(); need(!g_dense_effect.reuse,"first paint must encode the GPU producer");
    std::vector<U> effect_pixels(red_effect->pitch*red_effect->height);
    need(read_back(red_effect->pixels,effect_pixels.size()*4,effect_pixels.data()),"first native CT16 paint readback");
    pixel(effect_pixels[0],0x801f,"native paints the latched first red CLUT");
    pixel(effect_pixels.back(),0,"native clear-only tiles and padding stay zero");
    palette(2,0x800000f8,1);
    const auto same=paint();
    if (same!=red_effect && g_native_effect_paints.size()>=2) {
        const auto &a=g_native_effect_paints.front(), &b=g_native_effect_paints.back();
        for (std::size_t i=0;i<std::min(a.draws.size(),b.draws.size());++i)
            if(a.draws[i]!=b.draws[i]) std::cerr<<"memo draw difference "<<i<<": "<<a.draws[i]<<" / "<<b.draws[i]<<'\n';
        for (std::size_t i=0;i<std::min(a.inputs.size(),b.inputs.size());++i)
            if(a.inputs[i]!=b.inputs[i]) std::cerr<<"memo input difference "<<i<<": "<<a.inputs[i]<<" / "<<b.inputs[i]<<'\n';
    }
    need(same==red_effect && g_dense_effect.reuse,"equivalent latched CLUT slot should reuse immutable producer pixels");
    palette(2,0x8000f800,2);
    const auto green_effect=paint();
    need(green_effect!=red_effect && !g_dense_effect.reuse,"changing the exact CLUT invalidates the memo entry");
    need(read_back(green_effect->pixels,effect_pixels.size()*4,effect_pixels.data()),"changed native CT16 paint readback");
    pixel(effect_pixels[0],0x83e0,"native reads the new palette, not stale memo contents");
    stamp_pages(pages(0x2000,2,PSMT8,0,0,31,31),true);
    need(paint()!=green_effect && !g_dense_effect.reuse,"a texture writer revokes reuse even with identical draw/CLUT input");
    std::cout<<"ordered classic "<<s.width<<'x'<<s.height<<": depth, seal and four alias refusals passed\n";
    std::cout<<"native CT16 memo: clear, equal CLUT slots, palette and source mutations passed\n";
    return 0;
}
int dense_mirrors(const std::string &path, std::string_view scenario) {
    enable_ordered_raster();
    native_scene_extent(pc_w,pc_h,W,H,true);
    const bool coalesce=os::env("AT1_CT16_COALESCE")=="1";
    const bool alias=scenario=="dense-alias", seal=scenario=="dense-seal", indexed=scenario=="dense-indexed";
    constexpr unsigned groups=16;
    const auto seed=[&](U rgba) {
        kick(frame(src,PSMCT16,32,32),sprite(0,0,32*16,32*16,rgba));
        flush_all();
        need(g_dense_effect.target && g_dense_effect.generation,"real native CT16 producer");
    };
    seed(0x800000f8);
    constexpr U cbp=0x1800, index_tbp=0x2000, palette_color=0x80253257, indexed_tint=0x80808080;
    if (indexed) {
        kick(frame(cbp,PSMCT32,8,2),sprite(0,0,8*16,2*16,palette_color));
        flush_all();
    }
    const auto original=g_dense_effect.target;
    const auto generation=g_dense_effect.generation;
    auto clear=frame(0,PSMCT24,W,H);
    auto &c=clear.ctx[0]; c.zbuf=(0xaull<<24)|(zbp/32); c.test=0x30000;
    kick(clear,sprite(0,0,W*16,H*16,bg));
    kick(clear,sprite(0,24*16,W*16,24*16,bg,21));
    flush_all(); submit(); need(wait_gpu(),"complete dense seed and depth clear");

    auto wave=frame(0,PSMCT24,W,H); wave.prim=0x156; wave.texa=0x8000008080ull;
    auto &m=wave.ctx[0];
    m.tex0=src|(1ull<<14)|(2ull<<20)|(5ull<<26)|(5ull<<30)|(1ull<<34)|(0x1800ull<<37)|(1ull<<61);
    m.tex1=0x60; m.alpha=0x48; m.test=0x50000; m.zbuf=c.zbuf|(1ull<<32);
    auto indexed_draw=wave; indexed_draw.prim&=~0x40u;
    indexed_draw.ctx[0].tex0=index_tbp|(2ull<<14)|(std::uint64_t(PSMT8)<<20)|(5ull<<26)|(5ull<<30)|
        (3ull<<34)|(std::uint64_t(cbp)<<37)|(1ull<<61);
    indexed_draw.ctx[0].tex1=0;
    auto image=make_buffer(pc_w*pc_h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    auto interim=seal ? make_buffer(pc_w*pc_h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc) : nullptr;
    std::vector<U> expected_order;
    std::vector<std::array<unsigned,4>> expected_scissors;
    for (U i=0;i<groups;++i) {
        // Short horizontal bands with distinct coverage/scissors. Flush the
        // GS batch, not the submit, to replay dense interleaved GS/native work.
        const bool mixed=indexed && i==groups/2;
        load_clut(mixed ? indexed_draw.ctx[0].tex0 : m.tex0,0);
        const U tint=0x10808060+i;
        auto band=sprite(4*16,(2+i*2)*16,28*16,16,tint,20);
        band[0].u=8; band[1].u=456; band[0].v=8+i*16; band[1].v=24+i*16;
        kick(wave,band);
        expected_order.push_back(tint);
        expected_scissors.push_back({88,4*(2+i*2),168,4});
        if (mixed) {
            auto box=sprite(36*16,4*16,8*16,8*16,indexed_tint,20);
            box[0].u=box[0].v=8; box[1].u=box[1].v=136;
            kick(indexed_draw,box);
            need(g_batch.prims.size()/kPrimWords==2,"mixed native CT16 and indexed material share one GS packet");
            expected_order.push_back(indexed_tint);
            expected_scissors.push_back({0,0,pc_w,pc_h});
        }
        flush_all();
        if (i+1==groups/2) {
            if (alias) {
                // The producer aliases the view's storage, not just its GS
                // address. Early coalescing would sample the pre-write color.
                seed(0x8000f800);
                need(g_dense_effect.target==original && g_dense_effect.generation!=generation,"same view, different source version");
            }
            if (seal) {
                need(hw::scene_picture({0,1,PSMCT24,0,0,W,H,0,false,false,1},true,true).width==pc_w,
                    "select intermediate native picture");
                hw::scene_position(static_cast<U>(g_commands.size()));
                hw::scene_seal(interim,pc_w*4);
            }
        }
    }
    const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,W,H,0,false,false,1},true,true);
    need(pic.width==pc_w && pic.ct16_effects==groups,"all horizontal bands reach the real native CT16 route");
    hw::scene_position(static_cast<U>(g_commands.size())); hw::scene_seal(image,pc_w*4);
    meter::vram=g_vram; meter::raster=g_pipelines[kRaster]; meter::palette=g_pipelines[kLoadClut]; meter::dense=g_raster_native;
    meter::enabled=true;
    submit(); need(wait_gpu(),"complete the dense mirror workload");
    meter::enabled=false;
    const std::string order(meter::compute_order.begin(),meter::compute_order.end());
    std::cout<<scenario<<' '<<(coalesce?"candidate":"reference")<<" raster/CLUT="<<order
             <<" render_passes="<<meter::passes<<" compute_passes="<<meter::compute_passes<<" draws="<<meter::draws<<'\n';
    need(meter::valid && meter::order==expected_order && meter::draws==expected_order.size(),"individual band geometry and kick order");
    need(meter::scissors==expected_scissors,"original individual draw scissors in kick order");
    need(std::count(order.begin(),order.end(),'R')==groups+unsigned(alias) &&
         std::count(order.begin(),order.end(),'N')==unsigned(alias) &&
         order.find('?')==std::string::npos && order.find('L')!=std::string::npos,"canonical work roster");
    need(meter::passes==(coalesce ? 1u+unsigned(alias || seal)+2u*unsigned(indexed) : groups),"dense mirror render boundaries");

    std::vector<U> v(kMemorySize/4),pc(pc_w*pc_h);
    need(read_back(g_vram,v.size()*4,v.data()),"dense GS full readback");
    need(read_back(image,pc.size()*4,pc.data()),"dense native readback");
    wgpuBufferRelease(image);
    const auto at=[&](unsigned y) { return (4*y+2)*pc_w+128; };
    const U first=pc[at(2)]&0xffffff, later=pc[at(18)]&0xffffff;
    need((first&255u)>(bg&255u) && (first&0xff00u)==(bg&0xff00u),"first band reads red CT16");
    need(alias ? (later&255u)==(bg&255u) && (later&0xff00u)>(bg&0xff00u) :
                 (later&255u)>(bg&255u) && (later&0xff00u)==(bg&0xff00u),"later band reads the exact CT16 version");
    pixel(pc[at(3)]&0xffffff,bg,"neighboring untouched scissor row");
    pixel(pc[at(24)]&0xffffff,bg,"masked depth rejects the lower band");
    if (indexed) {
        pixel(pc[(4*8+2)*pc_w+64+6*40]&0xffffff,palette_color&0xffffff,"mixed native draw observes the exact latched palette");
        pixel(v[address32(0,1,40,8)/4]&0xffffff,palette_color&0xffffff,"canonical indexed draw observes that palette too");
    }
    save(path+".gs",v); save(path+".native",pc);
    if (interim) {
        need(read_back(interim,pc.size()*4,pc.data()),"intermediate native observation");
        pixel(pc[at(2)]&0xffffff,first,"midstream seal sees previous native band");
        pixel(pc[at(18)]&0xffffff,bg,"midstream seal cannot see later band");
        wgpuBufferRelease(interim);
        save(path+".interim",pc);
    }
    return 0;
}
int run(const std::string &path, std::string_view scenario, U expected_scale) {
    const bool ref=clut_batch_reference();
    build_tables(); need(init(Mode::primary) && g_scale==expected_scale,"offscreen GS scale");
    auto adapter=WGPU_ADAPTER_INFO_INIT;
    need(wgpuAdapterGetInfo(g_adapter,&adapter)==WGPUStatus_Success,"adapter info");
    need(adapter.backendType==WGPUBackendType_Vulkan && adapter.adapterType==WGPUAdapterType_CPU,"expected software Vulkan");
    std::cout<<"adapter "<<std::string(adapter.device.data,adapter.device.length)<<'\n';
    wgpuAdapterInfoFreeMembers(adapter);
    hw::Context context{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    g_pc_scene=hw::scene_init(context); need(g_pc_scene,"initialize native scene");
    if (scenario=="ordered-classic") return ordered_classic();
    if (scenario.starts_with("dense-")) return dense_mirrors(path,scenario);
    hw::scene_extent(pc_w,pc_h,W,H,true);

    kick(frame(src,PSMCT16,32,32),sprite(0,0,32*16,32*16,0x80f8f8f8));
    flush_all(); // mark a real, separate GS-rendered and bilinearly sampled texture
    auto clear=frame(0,PSMCT24,W,H);
    auto &c=clear.ctx[0]; c.zbuf=(0xaull<<24)|(zbp/32); c.test=0x30000;
    kick(clear,sprite(0,0,W*16,H*16,bg));
    kick(clear,sprite(0,16*16,W*16,(H-16)*16,bg,21));
    flush_all();
    const auto before=g_dispatches[kRaster];
    submit(); need(wait_gpu(),"complete source and clear");
    const auto seed_rasters=g_dispatches[kRaster]-before;

    auto wave=frame(0,PSMCT24,W,H); wave.prim=0x156; wave.texa=0x8000008080ull;
    auto &m=wave.ctx[0];
    // The palette source is irrelevant to CT16 and physically disjoint from
    // FRAME/Z and the real rendered texture.
    m.tex0=src|(1ull<<14)|(2ull<<20)|(5ull<<26)|(5ull<<30)|(1ull<<34)|(0x1800ull<<37)|(1ull<<61);
    m.tex1=0x60; m.alpha=0x48; m.test=0x50000; m.zbuf=c.zbuf|(1ull<<32);
    const auto joined=g_wave_native_only_joined;
    const auto stripe=[&](U x,U width,U color,U z) {
        load_clut(m.tex0,0);
        auto v=sprite(x,2*16,width,32*16,color,z);
        v[0].u=8; v[1].u=24; v[0].v=8; v[1].v=520;
        kick(wave,v);
    };
    if (scenario!="mixed") {
        const bool alias=scenario=="source-alias", coalesce=os::env("AT1_CT16_COALESCE")=="1";
        constexpr unsigned groups=16;
        std::vector<U> expected_order;
        for (U i=0;i<groups;++i) {
            const U tint=0x04804020+i, side=0x04402080+(i<<8);
            stripe((8+2*i)*16-4,16,tint,20);
            stripe((8+2*i)*16+2,8,side,20);
            expected_order.insert(expected_order.end(),{tint,side});
            flush_all(); // end the live raster batch, NOT a submit/readback
            if (alias && i+1==groups/2) {
                // Change the live CT16 source through the canonical painter;
                // this off-target writer has no matching native scene op.
                kick(frame(src,PSMCT16,32,32),sprite(0,0,32*16,32*16,0x8000f800));
                flush_all();
            }
        }
        need(g_wave_native_only_joined-joined==groups,"missing live mixed strip group");
        const auto image=make_buffer(pc_w*pc_h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
        const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,W,H,0,false,false,1},true,true);
        need(pic.width==pc_w && pic.height==pc_h,"native scene did not retain the target");
        hw::scene_position(static_cast<U>(g_commands.size())); hw::scene_seal(image,pc_w*4);
        meter::vram=g_vram; meter::raster=g_pipelines[kRaster]; meter::palette=g_pipelines[kLoadClut];
        meter::enabled=true;
        submit(); need(wait_gpu(),"complete unbroken heavy strip workload");
        meter::enabled=false;
        const std::string order(meter::compute_order.begin(),meter::compute_order.end());
        std::cout<<scenario<<' '<<(coalesce?"candidate":"reference")<<" raster/CLUT="<<order
                 <<" render_passes="<<meter::passes<<" compute_passes="<<meter::compute_passes<<" draws="<<meter::draws<<'\n';
        need(meter::valid && meter::order==expected_order,"native kicked color/vertex order");
        need(std::count(order.begin(),order.end(),'R')==groups+unsigned(alias) &&
             order.find('?')==std::string::npos && order.find('L')!=std::string::npos,"canonical dispatch roster");
        need(meter::passes==(coalesce ? 1u+unsigned(alias) : groups),"native render boundaries");
        std::vector<U> v(kMemorySize*g_scale*g_scale/4),pc(pc_w*pc_h);
        need(read_back(g_vram,v.size()*4,v.data()),"GS full readback");
        need(read_back(image,pc.size()*4,pc.data()),"native pixels readback");
        wgpuBufferRelease(image);
        const auto native=[&](U x) { return pc[(4*8+2)*pc_w+68+6*x]&0xffffff; };
        pixel(native(8),bg+0x070301,"first stripe sees seeded white texture");
        pixel(native(8+groups),bg+(alias ? 0x000300 : 0x070302),"later stripe keeps exact CT16 epoch");
        save(path+".gs",v); save(path+".native",pc);
        return 0;
    }
    stripe(8*16-4,16,red,20);
    stripe(8*16+2,8,green,20);
    stripe(8*16+4,8,white,20); // same insertion position as green
    stripe(8*16-4,16,blue,20);
    stripe(12*16+2,8,cyan,22);
    stripe(12*16-4,16,yellow,22);
    stripe(15*16+2,8,purple,22); // trailing insertion
    need(g_wave_native_only_joined-joined==(ref?0u:4u),"native-only joins");
    need(ref || (g_batch.prims.size()/kPrimWords==3 && g_batch.scene_only.size()==4),"expected exactly 3 GS + 4 native-only shapes in one live batch");

    State copy{};
    copy.bitbltbuf=(1ull<<16)|(1ull<<24)|(std::uint64_t(capture)<<32)|(1ull<<48)|(1ull<<56);
    copy.trxreg=W|(std::uint64_t(H)<<32);
    local_copy(copy); // consumes the color before the last writer
    auto read_z=clear;
    read_z.ctx[0].test=0x50000; read_z.ctx[0].zbuf|=1ull<<32;
    kick(read_z,sprite(8*16,10*16,16,20*16,reader,20));
    flush_all();
    const auto image=make_buffer(pc_w*pc_h*4,WGPUBufferUsage_CopyDst|WGPUBufferUsage_CopySrc);
    const auto pic=hw::scene_picture({0,1,PSMCT24,0,0,W,H,0,false,false,1},true,true);
    need(pic.width==pc_w && pic.height==pc_h,"native scene did not retain the target");
    hw::scene_position(static_cast<U>(g_commands.size())); hw::scene_seal(image,pc_w*4);
    const auto raster_before=g_dispatches[kRaster];
    meter::enabled=true;
    submit(); need(wait_gpu(),"complete mixed stripes and ordered readers");
    meter::enabled=false;
    const auto rasters=g_dispatches[kRaster]-raster_before;
    std::cout<<(ref?"reference":"candidate")<<" seed_raster="<<seed_rasters<<" raster="<<rasters
             <<" render_passes="<<meter::passes<<" draws="<<meter::draws<<" joins="<<g_wave_native_only_joined-joined<<'\n';
    need(rasters==(ref?4u:2u),"unexpected actual raster dispatches");
    need(meter::valid && meter::order==std::vector<U>{red,green,white,blue,cyan,yellow,purple,reader},"native vertex submission order / count");
    need(meter::passes==(ref?8u:2u) && meter::draws==meter::passes,"unexpected native render pass / draw count");

    const auto lanes = g_scale*g_scale;
    std::vector<U> v((zbp*256+8192)*lanes/4), pc(pc_w*pc_h);
    need(read_back(g_vram,v.size()*4,v.data()),"GS colors and depth readback");
    need(read_back(image,pc.size()*4,pc.data()),"native pixels readback");
    wgpuBufferRelease(image);
    const auto gs=[&](U bp,U x,U y) { return v[address32(bp,1,x,y)/4*lanes]&0xffffff; }; // subpixel (0,0)
    const auto depth=[&](U x,U y) {
        const U a=zbp*256+g_offz16s[y][x];
        return (v[(a/4)*lanes]>>((a&2u)*8))&65535;
    };
    const auto native=[&](double x,U y) { return pc[(4*y+2)*pc_w+unsigned(64+6*x)]&0xffffff; };
    pixel(gs(capture,8,8),bg+0x1f003e,"GS color reader saw both covered stripes, no native-only stripes");
    pixel(gs(capture,8,12),bg+0x1f003e,"GS copy happened before later overwrite");
    pixel(gs(0,8,12),reader,"GS reader at passing depth");
    pixel(gs(0,8,22),bg,"GS reader and strips rejected below depth split");
    pixel(gs(0,12,22),bg+0x001f1f,"native-only stripe did not leak into GS");
    pixel(gs(0,15,22),bg,"trailing native-only stripe did not leak into GS");
    pixel(depth(8,8),0,"masked wave/reader depth stays zero");
    pixel(depth(8,22),21,"masked wave/reader depth stays 21");
    pixel(native(8.45,8),bg+0x3e5d5d,"overlapping covered and both native-only stripes");
    pixel(native(8.93,8),bg+0x1f003e,"native half-open edge: covered stripes only");
    pixel(native(8.45,12),reader,"native reader at passing depth");
    pixel(native(8.45,22),bg,"native reader and strips rejected below depth split");
    pixel(native(12.45,22),bg+0x3e5d1f,"inserted native-only stripe at passing depth");
    pixel(native(15.45,22),bg+0x1f001f,"trailing native-only stripe");
    pixel(native(16.45,22),bg,"untouched native neighbor");
    save(path+".gs",v); save(path+".native",pc);
    return 0;
}
}}
int main(int argc,char **argv) try {
    if (argc!=4 || (std::string_view(argv[3])!="1" && std::string_view(argv[3])!="2")) return 2;
    return ps2::gs::gpu::run(argv[1],argv[2],static_cast<unsigned>(argv[3][0]-'0'));
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
