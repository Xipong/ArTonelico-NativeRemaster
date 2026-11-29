// Real retail draw/transfer generation and real offscreen GIF/GPU consumers.
// The test-only kick interceptor is not installed in the player.
#include "gs_pair_fixture.inc"
#include "gs/gpu/gpu.cpp"
#include "ps2/generated.hpp"
#include "at1/wgpu_rgb24_compositor.hpp"
#include <fstream>
#include <stdexcept>

using namespace ps2;
using namespace ps2::gs;
namespace ng=ps2::gs::at1_new_game_transition;
namespace hwc=at1::wgpu_scene;
namespace {
constexpr unsigned base=0x200000, sp=0x710000, gp=0xa77a6c+28676, scratch=0x3000;
constexpr unsigned bank0=0x70000000, bank1=0x70002000, kMaxDepth=32;
constexpr unsigned w=ng::width, h=ng::height;
constexpr std::uint64_t tex=0x2000000568128000ull|scratch;
ng::Snapshot snapshot;
std::optional<ng::BackdropPair> pair;
unsigned deliveries{}, kicks{};
bool use_authored_scratch{};
void require(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
void chain(unsigned addr) {
    for (unsigned n=0;n<162;++n) {
        const auto tag=ld64(addr);
        const auto kind=unsigned(tag>>28)&7u, qwc=unsigned(tag)&65535u;
        addr+=16;
        if (kind==7) { require(!qwc && n==161,"complete 80-tile chain"); return; }
        require(kind==1 || kind==3,"unexpected DMA tag");
        const auto from=kind==1?addr:unsigned(tag>>32);
        const auto *data=fast<std::uint8_t>(from);
        if (use_authored_scratch)
            require(stage_new_game_scratch({queue::kGif,qwc*16,3,qwc},data),"authored scratch stream refused");
        else gif::render(3,data,qwc);
        if (kind==1) addr+=16*qwc;
    }
    require(false,"missing DMA END");
}
}

namespace ps2::gen {
void unit_0001(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &,unsigned,unsigned);
void unit_0004(Cpu &,unsigned,unsigned);
void unit_000D(Cpu &,unsigned,unsigned);
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    if (c.r[31].w[0]==0x1346dc && !c.r[19].w[0]) {
        const ng::Source mem({PS2_RAM,kRamSize});
        pair=snapshot.pair(c,mem);
        require(pair.has_value(),"exact retail old/current source at 1346DC");
        auto addr=base+0x4fc00+13*7936+64+79*96+84;
        const auto ref=ld32(addr);
        st32(addr,ref-768);
        require(!snapshot.pair(c,mem),"late REF alias admitted");
        st32(addr,ref);
    }
    if (entry==236) {
        if (use_authored_scratch) {
            require(pair && deliveries<28,"complete producer source at E upload");
            const auto rgb=pair->images()[deliveries%2].subspan(deliveries/2*ng::band_bytes,ng::band_bytes);
            require(!g_new_game_scratch.image,"previous E chain was incomplete");
            g_new_game_scratch.image.emplace(ng::ScratchImage{{rgb.begin(),rgb.end()},scratch});
            g_new_game_scratch.layout=authored_scene::source_stamp(1).layout;
        }
        chain(c.r[5].w[0]);
        require(!g_new_game_scratch.image,"production E did not finish the scratch chain");
        ++deliveries;
    }
    else if (entry==239) gif::render(3,fast<std::uint8_t>(c.r[5].w[0]),c.r[6].w[0]);
    else require(entry==132 || entry==253,"unexpected DMA SDK entry");
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) { require(entry==123,"cache flush"); c.pc=c.r[31].w[0]; }
void unit_0090(Cpu &c,unsigned entry,unsigned) { require(entry==314,"path wait"); c.pc=c.r[31].w[0]; }
#include "retail_pair.inc"
}
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
[[noreturn]] void unexpected_access(const char *op, unsigned addr) {
    std::fprintf(stderr,"unexpected AOT memory access %s %08x\n",op,addr);
    std::abort();
}
void watch_hit(std::uint32_t a,std::uint32_t,const char *op) { unexpected_access(op,a); }
std::uint8_t slow_ld8(unsigned a) { unexpected_access("ld8",a); }
std::uint16_t slow_ld16(unsigned a) { unexpected_access("ld16",a); }
std::uint32_t slow_ld32(unsigned a) { unexpected_access("ld32",a); }
std::uint64_t slow_ld64(unsigned a) { unexpected_access("ld64",a); }
void slow_ld128(unsigned a,Reg128 &) { unexpected_access("ld128",a); }
void slow_st16(unsigned a,std::uint16_t) { unexpected_access("st16",a); }
void slow_st32(unsigned a,unsigned v) { require((a>>28)==2,"RAM alias"); st32(a&0xfffffff,v); }
void slow_st64(unsigned a,std::uint64_t v) { require((a>>28)==2,"RAM alias"); st64(a&0xfffffff,v); }
void slow_st128(unsigned a,const Reg128 &) { unexpected_access("st128",a); }
bool preempt(Cpu &) { throw std::runtime_error("fixture unexpectedly exhausted EE budget"); }
#ifdef _WIN32
// COFF resolves host entrypoints retained by the monolithic GS/GIF objects.
// None belongs to this headless test boundary; fail if that changes.
std::uint64_t frames_run() { std::abort(); }
void native_pointer_submitted(std::uint64_t,bool) { std::abort(); }
namespace kernel {
void pace_picture() { std::abort(); }
Incarnation current_incarnation() noexcept { std::abort(); }
}
namespace hw { std::uint32_t crt_mode() { std::abort(); } }
namespace vu { void runaway_summary() { std::abort(); } }
namespace vif { void flush(int) { std::abort(); } }
namespace at1_widescreen {
Patch &session() noexcept { std::abort(); }
bool Patch::begin_frame(std::uint64_t) noexcept { std::abort(); }
FramePresentation Patch::finish_frame(std::uint64_t) noexcept { std::abort(); }
}
#endif
}

namespace ps2::gs::gpu {
namespace {
using RawWords=std::vector<std::uint32_t>;
std::array<hwc::RGB24Coat,2> coats;
WGPUBuffer layout{};
auto &painter=g_ordered_rgb24.painter;
std::unique_ptr<hwc::RGB24Compositor::Source> coat_source;
unsigned source_uploads{}, coat_jobs{};
unsigned mode{}; // 0/1/2 packed A/B + negative; 3/4/5/6 PC band baseline, candidate, full tape, stale painter
constexpr unsigned kWholePcCandidate=8;
constexpr unsigned kWholePcInterrupted=9;
constexpr unsigned kWholePcMixedReference=10, kWholePcMixed=11;
bool compare_whole_pc{};

constexpr unsigned scene_w=3200, scene_h=1800, scene_pitch=scene_w*4;
WGPUBuffer band_readback{};
WGPUBuffer frontier_readback{};
bool band_prepared{};
void read_packed_frontier(WGPUCommandEncoder encoder, std::span<const void *const> work) noexcept {
    for (auto *w : work)
        wgpuCommandEncoderCopyBufferToBuffer(encoder,g_vram,*static_cast<const std::uint64_t *>(w),frontier_readback,0,4);
}
void seal_scene(unsigned page) {
    flush_all();
    const auto picture=hw::scene_picture({page*32u,10,1,0,0,w,h,0,false,false,721,false,true,true},true);
    require(picture.width==scene_w && picture.height==scene_h,"PC scene not admitted at the late reader");
    hw::scene_position(static_cast<unsigned>(g_commands.size()));
    hw::scene_seal(band_readback,scene_pitch);
}

void depth_readers(const State &state) {
    auto s=state;
    s.prim=6;
    s.ctx[0].test=0x70000; // GREATER; against the full-clear value 128
    for (unsigned i=0; i<2; ++i) {
        Vertex v[2]{};
        v[0].x=ng::pair_x+i*16; v[0].y=ng::pair_y+4*16;
        v[1].x=v[0].x+16; v[1].y=v[0].y+16;
        for (auto &a : v) { a.z=i ? 192 : 64; a.g=255; a.a=128; }
        ++g_setup_generation; draw(s,v,2);
    }
}

void paint(unsigned first,unsigned rows,unsigned layers) {
    require(pair.has_value(),"owned source pair");
    if (!coat_source) {
        coat_source=painter.prepare_source(pair->images(),w,h);
        require(bool(coat_source),"snapshot immutable native source");
        ++source_uploads;
    }
    // The original producer can retire its CPU pixels before any of the
    // ordered jobs. Seeding a divergent texel catches a late CPU reread.
    auto &pixel=pair->rgb[layers==1?0:1][std::size_t(first)*w*3];
    pixel^=0xffu;
    auto job=painter.prepare(*coat_source,coats,g_vram,layout,first,rows,layers);
    pixel^=0xffu;
    require(bool(job),"prepare native coat");
    flush_all();
    require(g_ordered_rgb24.append(std::move(job)),"commit native coat at the current command frontier");
    ++coat_jobs;
}

void kick_pair(const State &s,const Vertex *v) {
    const unsigned i=kicks++, layer=i%2, y=i/2*32*16;
    const auto &c=s.ctx[0];
    const auto rgba=[](const auto &v) { return v.r | unsigned(v.g)<<8 | unsigned(v.b)<<16 | unsigned(v.a)<<24; };
    require(i<28 && pair && s.prim==0x156 && s.prmodecont==1 && c.tex0==tex && !c.tex1 && !c.clamp &&
            (c.frame&0x00fffe00u)==(10ull<<16) && (c.frame>>24&63)==1 && c.zbuf>>32&1 &&
            v[0].x==unsigned(c.xyoffset&65535u) && v[1].x==v[0].x+w*16 &&
            v[0].y==(c.xyoffset>>32&65535u)+y && v[1].y==v[0].y+32*16 &&
            v[0].u==8 && v[0].v==8 && v[1].u==w*16+8 && v[1].v==32*16+8 &&
            rgba(v[0])==pair->rgba[layer] && rgba(v[1])==pair->rgba[layer],"live authored sprite or material drift");
    hwc::RGB24Coat m{rgba(v[1]),unsigned(c.alpha),unsigned(c.test),unsigned(c.frame>>32),
                     std::uint8_t(s.texa),bool(s.texa&0x8000),bool(s.colclamp),bool(s.pabe)};
    if (i<2) coats[layer]=m;
    else require(coats[layer].rgba==m.rgba && coats[layer].alpha==m.alpha && coats[layer].test==m.test &&
                 coats[layer].mask==m.mask && coats[layer].texture_alpha==m.texture_alpha &&
                 coats[layer].alpha_nonzero==m.alpha_nonzero && coats[layer].color_clamp==m.color_clamp &&
                 coats[layer].per_pixel_blend==m.per_pixel_blend,"material changes inside pair");
    if (compare_whole_pc) {
        draw(s,v,2); // every actual kick reaches the production planner
        if (mode==kWholePcInterrupted && i==1) {
            flush_all();
            auto target=hw::scene_attachment_for_color({unsigned(c.frame&511u)*32u,10,PSMCT24});
            const auto witness=std::make_shared<const std::uint64_t>(address32(0,10,0,0));
            hw::scene_position(static_cast<unsigned>(g_commands.size()));
            require(hw::scene_append(target.generation,witness,read_packed_frontier),"intervening ordered reader");
        }
        return;
    }
    if (mode>=3) {
        if (i==1 && !compare_whole_pc) { // after the next original TEX0/CLD
            depth_readers(s);
            seal_scene(unsigned(c.frame&511u));
        }
        if (mode>=4 && !i) {
            flush_all();
            const auto page=unsigned(c.frame&511u);
            require(!g_ordered_rgb24.band_frontier({(page==0 ? 140u : 0u)*32u,10,PSMCT24}).scene.generation &&
                    !g_ordered_rgb24.band_frontier({page*32u,11,PSMCT24}).scene.generation &&
                    !g_ordered_rgb24.band_frontier({page*32u,10,PSMCT32}).scene.generation,
                    "same-sized scene must not authorize a different bank, pitch or format");
            const auto frontier=g_ordered_rgb24.band_frontier({page*32u,10,PSMCT24});
            const auto &target=frontier.scene;
            require(target.color && target.width==scene_w && target.height==scene_h,"initialized production scene attachment");
            const auto rgb=std::span(pair->rgb[0]).first(w*32*3);
            if (mode==7) {
                auto wrong=s;
                wrong.ctx[0].frame^=140u;
                require(!draw_authored_rgb24_band(wrong,v,rgb),"wrong bank accepted by production band consumer");
                band_prepared=draw_authored_rgb24_band(s,v,rgb);
                require(band_prepared,"production band consumer refused an exact CT24 write");
                require(hw::scene_append(target.generation,std::make_shared<const std::uint64_t>(address32(0,10,0,0)),read_packed_frontier),
                        "following packed reader at the production band frontier");
                return;
            }
            auto source=painter.prepare_source({rgb,rgb},w,32);
            require(bool(source),"first band immutable source");
            auto work=painter.prepare_band_publication(*source,m,g_vram,layout,target.color,{scene_w,scene_h,w,h,0,0});
            require(bool(work),"both publications valid before admission");
            if (mode==5) {
                // Exhaust the real consumer, not preparation. Every slot
                // must be used to hit the correct admission refusal.
                hw::scene_position(frontier.command);
                const auto filler=std::make_shared<const unsigned>(0);
                for (std::size_t n=0;n<hw::kSceneAuthoredLimit;++n)
                    require(hw::scene_append(target.generation,filler,[](auto,auto) noexcept {}),"fill the ordered scene tape");
            }
            if (mode==6) {
                painter.reset();
                require(painter.init(g_device) && painter.init_scene_pipeline(),"next painter epoch initialized");
            }
            band_prepared=g_ordered_rgb24.append_band(frontier,std::move(work));
            require(band_prepared==(mode==4),"atomic admission / no partial commit on full tape or stale epoch");
            if (band_prepared) {
                // The accepted op must survive even though new preparations
                // no longer belong to its painter epoch.
                painter.reset();
                require(hw::scene_append(target.generation,std::make_shared<const std::uint64_t>(address32(0,10,0,0)),read_packed_frontier),
                        "following packed reader at the same command index");
                return;
            }
        }
        draw(s,v,2);
    } else if (!mode) draw(s,v,2);
    else if (mode==2 && i<2) paint(0,32,1u<<i); // page zero is read by the intervening CBP=0 CLUT
}

void indexed_reader(unsigned target, unsigned psm, unsigned source_base, bool palette) {
    State s{}; s.prim=0x116; s.prmodecont=s.colclamp=1; s.texa=128;
    auto &c=s.ctx[0]; c.frame=target|(1ull<<16);
    c.scissor=63ull<<16 | 31ull<<48;
    c.zbuf=1ull<<32;
    c.tex0=source_base | (std::uint64_t(palette?1:10)<<14) | (std::uint64_t(psm)<<20) | (1ull<<34) | (1ull<<35);
    Vertex v[2]{}; v[1].x=v[1].y=16;
    for(auto &p:v) p.r=p.g=p.b=p.a=128;
    ++g_setup_generation; draw(s,v,2);
}


void require_scene_parity(const RawWords &reference,const RawWords &result,bool wide) {
    if (reference==result) return;
    const auto inset=wide ? scene_w/8 : 0u;
    unsigned differences{}, single_lsb{}, other{};
    for (unsigned y=0; y<scene_h; ++y) for (unsigned x=0; x<scene_w; ++x) {
        const auto a=reference[y*scene_w+x], b=result[y*scene_w+x];
        if (x<inset || x>=scene_w-inset || a>>24!=b>>24) other+=a!=b;
        if (x<inset || x>=scene_w-inset) continue;
        const int delta=std::max({std::abs(int(a&255)-int(b&255)),std::abs(int(a>>8&255)-int(b>>8&255)),
                                 std::abs(int(a>>16&255)-int(b>>16&255))});
        differences+=delta!=0;
        single_lsb+=delta==1;
    }
    constexpr unsigned sample=2*scene_w+417;
    std::fprintf(stderr,"full PC scene: %u/%u in-aperture RGB differences (%u single-LSB), %u aperture/alpha errors; (417,2) original=%06x compositor=%06x\n",
                 differences,(scene_w-2*inset)*scene_h,single_lsb,other,reference[sample]&0xffffffu,result[sample]&0xffffffu);
    require(false,"full PC compositor must match the original scene color");
}

void production_scene_band(const RawWords &seed, const RawWords &clut, bool wide, unsigned page=0) {
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    require(g_pc_scene=hw::scene_init(ctx),"production scene startup");
    const auto zbuf=(page==0 ? 140u : 0u)|(1u<<24); // disjoint 24-bit depth bank
    const auto map0=g_ordered_rgb24.band_map({0,10,PSMCT24},w,32);
    const auto map1=g_ordered_rgb24.band_map({140*32,10,PSMCT24},w,32);
    require(map0 && map1 && map0!=map1 && g_ordered_rgb24.band_map({0,10,PSMCT24},w,32)==map0 &&
            g_ordered_rgb24.band_map({140*32,10,PSMCT24},w,32)==map1 &&
            !g_ordered_rgb24.band_map({0,10,PSMCT32},w,32),"immutable CT24 address maps reused only by the same bank");

    constexpr std::uint64_t bytes=std::uint64_t(scene_pitch)*scene_h;
    band_readback=make_buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    frontier_readback=make_buffer(4,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    RawWords reference, reference_vram, reference_clut;
    std::uint64_t reference_rasters{};
    const bool original=compare_whole_pc && original_rgb24_pair_requested();
    for (mode=3; mode<=(compare_whole_pc ? (original ? kWholePcCandidate : kWholePcMixed) : 7u); ++mode) {
        if (compare_whole_pc ? mode!=3 && mode<kWholePcCandidate : wide && mode!=3 && mode!=7) continue;
        require(painter.init(g_device) && painter.init_scene_pipeline(),"native color pass startup");
        if (compare_whole_pc) require(painter.init_scene_pair_pipeline(),"pair color pass startup");
        write_state(seed,1,clut);
        hw::scene_extent(scene_w,scene_h,w,h,wide);
        gif::render_reset(); g_state={}; g_state.prmodecont=g_state.colclamp=1; g_state.texa=128;
        auto &s=g_state.ctx[0];
        s.frame=page|(10ull<<16)|(1ull<<24); s.scissor=639ull<<16|447ull<<48;
        s.xyoffset=ng::pair_x|std::uint64_t(ng::pair_y)<<32;
        s.zbuf=zbuf; s.test=0x30000; g_state.prim=6;
        Vertex v[2]{}; v[0].x=ng::pair_x; v[0].y=ng::pair_y;
        v[1].x=ng::pair_x+w*16; v[1].y=ng::pair_y+h*16;
        for(auto &p:v) { p.r=43; p.g=61; p.b=113; p.a=128; p.z=128; }
        ++g_setup_generation; draw(g_state,v,2); flush_all();
        require(hw::scene_attachment().generation,"original full clear did not own depth and color");
        s.zbuf=zbuf|(1ull<<32); s.alpha=0x8000000044ull; g_state.texa=0x8000000080ull;
        ++g_setup_generation;
        if (compare_whole_pc) {
            // Admit the scene independently of either backdrop leg. Both
            // replace this marker; neither comparison injects a mid-fade read.
            Vertex marker[]{v[0],v[0]};
            marker[1].x+=16; marker[1].y+=16;
            draw(g_state,marker,2); flush_all();
        }
        st32(ng::backdrop+8,100); st32(ng::backdrop+12,std::uint32_t(-17));
        st32(ng::packet_owner,bank0); st32(ng::packet_owner+4,bank0);
        st32(ng::packet_owner+48,0); st32(ng::packet_owner+64,0);
        Cpu c{}; c.budget=1'000'000;
        set32(c.r[29],sp); set32(c.r[17],ng::packet_owner); set32(c.r[28],gp);
        require(snapshot.freeze(c,ng::Source({PS2_RAM,kRamSize})),"band A/B captured source");
        pair.reset(); coat_source.reset();
        kicks=deliveries=source_uploads=coat_jobs=0; band_prepared=false;
        set32(c.r[31],0x2cdd34); set32(c.r[4],ng::packet_owner);
        const auto submissions=g_submits, rasters=g_dispatches[kRaster], native_pairs=g_native_rgb24_pairs;
        use_authored_scratch=compare_whole_pc && mode>=kWholePcCandidate && mode!=kWholePcMixedReference;
        g_pair_fixture_kick=kick_pair; gen::unit_000D(c,91,0); g_pair_fixture_kick=nullptr;
        use_authored_scratch=false;
        require(c.pc==0x2cdd34 && kicks==28 && deliveries==28 && band_prepared==(mode==4 || mode==7),"one old kick candidate only");
        if (mode>=kWholePcMixedReference) {
            // Match the later fade's untextured 0x46 rectangle and let the
            // original planner batch it with the last current sprite.
            auto fade=g_state;
            fade.prim=0x46;
            for (auto &p:v) { p.r=p.g=p.b=0; p.a=32; }
            ++g_setup_generation;
            draw(fade,v,2);
        }
        flush_all();
        if (compare_whole_pc) {
            require(g_dispatches[kRaster]==rasters && g_native_rgb24_pairs==native_pairs,"cut must not commit during intake");
            if (mode>=kWholePcMixedReference) require(g_commands.back().pipeline==kRaster && g_commands.back().primitives==2,
                "the last current must share the actual raster with the separate fade");
            seal_scene(page);
        }
        submit();
        const auto count=g_dispatches[kRaster]-rasters;
        require(g_submits-submissions==1,"old-band replacement added a submit");
        RawWords color(scene_w*scene_h);
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        std::atomic<WGPUMapAsyncStatus> mapped{};
        cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
        cb.callback=[](auto status,WGPUStringView,void *p,void*) { *static_cast<std::atomic<WGPUMapAsyncStatus> *>(p)=status; };
        if (mode==4 || mode==7) {
            wgpuBufferMapAsync(frontier_readback,WGPUMapMode_Read,0,4,cb);
            while (!mapped.load()) pump();
            require(mapped==WGPUMapAsyncStatus_Success,"same-frontier packed readback");
            const auto word=*static_cast<const std::uint32_t *>(wgpuBufferGetConstMappedRange(frontier_readback,0,4));
            wgpuBufferUnmap(frontier_readback);
            const auto *rgb=pair->rgb[0].data();
            require((word&0xffffffu)==(rgb[0]|unsigned(rgb[1])<<8|unsigned(rgb[2])<<16),
                    "a later scene-tape reader overtook the packed half of the admitted kick");
            mapped=WGPUMapAsyncStatus{};
        }
        wgpuBufferMapAsync(band_readback,WGPUMapMode_Read,0,bytes,cb);
        while (!mapped.load()) pump();
        require(mapped==WGPUMapAsyncStatus_Success,"scene band readback");
        std::memcpy(color.data(),wgpuBufferGetConstMappedRange(band_readback,0,bytes),bytes);
        wgpuBufferUnmap(band_readback);
        if (compare_whole_pc) {
            indexed_reader(0x1f0,PSMCT24,scratch,false);
            indexed_reader(0x1f1,PSMT4HL,0x3600,true);
            RawWords vram,palette; unsigned scale{}; read_state(vram,scale,palette);
            require(scale==1 && palette.size()==512,"full pair packed readback");
            if (mode==3 || mode==kWholePcMixedReference) {
                require(count>=kicks && g_native_rgb24_pairs==native_pairs,"all original rasters in the PC reference");
                reference_rasters=count;
                reference=std::move(color); reference_vram=std::move(vram); reference_clut=std::move(palette);
            } else {
                const unsigned retired=mode==kWholePcMixed ? 26u : mode==kWholePcCandidate && !original ? 28u : 0u;
                require(count+retired==reference_rasters && !g_ordered_rgb24.size && g_native_rgb24_pairs-native_pairs==bool(retired),
                        "terminal pair admission or ordered-reader refusal");
                require(vram==reference_vram && palette==reference_clut,"full PC pair changed packed VRAM, CLUT or late readers");
                require_scene_parity(reference,color,wide);
                std::printf("PASS full PC pair page=%u wide=%u: exact RGBA8 + 4 MiB CT24 and CLUT; %s, one submit\n",page,unsigned(wide),
                    retired==28 ? "28 raster -> three packed jobs and one PC publication" :
                    retired==26 ? "26 raster retired; last pair and mixed fade original" :
                    original ? "QA original preserved raster" : "ordered reader refused native cut");
            }
            continue;
        }
        indexed_reader(0x1f1,PSMT4HL,0x3600,true);
        RawWords vram,palette; unsigned scale{}; read_state(vram,scale,palette);
        if (mode==3) {
            reference=std::move(color); reference_vram=std::move(vram); reference_clut=std::move(palette);
            reference_rasters=count;
            continue;
        }
        require(vram==reference_vram && palette==reference_clut,"packed VRAM/CBP0 or late indexed result drift");
        if (mode==5 || mode==6) {
            require(count==reference_rasters && color==reference,"refused band left a partial write instead of fallback");
            std::printf("PC band refusal %s: full original raster, VRAM, CLUT and scene unchanged\n",mode==5 ? "full scene tape" : "stale painter epoch");
            continue;
        }
        require(count+1==reference_rasters,"first legacy raster was not retired");
        unsigned differences{}, sensitive_taps{};
        const auto viewport=wide ? scene_w*3/4 : scene_w, inset=(scene_w-viewport)/2;
        for (unsigned y=0; y<scene_h; ++y) for (unsigned x=0; x<scene_w; ++x) {
            const auto pos=y*scene_w+x;
            const bool covered=x>=inset && x<inset+viewport && (2u*y+1u)*h < 64u*scene_h;
            if (color[pos]!=reference[pos]) {
                ++differences;
                require(covered,"scene band changed pixels outside its viewport");
                const bool exact_tie=((2u*(x-inset)+1u)*w+viewport)%(2u*viewport)==0 ||
                    ((2u*y+1u)*h+scene_h)%(2u*scene_h)==0;
                require(covered && exact_tie && (color[pos]>>24)==(reference[pos]>>24),
                        "scene drift outside an exact hardware interpolation tie");
            }
            if (!covered) continue;
            const unsigned sy=std::min(31u,((2u*y+1u)*h+scene_h)/(2u*scene_h));
            const auto xcentre=(2u*(x-inset)+1u)*w;
            const unsigned sx=std::min(w-1,(xcentre+viewport)/(2u*viewport));
            const auto *texel=pair->rgb[0].data()+(sy*w+sx)*3;
            const bool near=xcentre>=2u*viewport && xcentre<4u*viewport && (2u*y+1u)*h>=8u*scene_h && (2u*y+1u)*h<10u*scene_h;
            const auto rgb=near ? 0xff00u : texel[0]|unsigned(texel[1])<<8|unsigned(texel[2])<<16;
            require((color[pos]&0xffffffu)==rgb,"new band did not sample exact logical lattice");
            sensitive_taps+=std::min(31u,((8u*y+4u)*32u+1029u/2u)/1029u)!=sy;
        }
        require(sensitive_taps,"no sensitive taps in non-representable 900/7 edge control");
        std::printf("PC band %ux%u, viewport x=%u width=%u: original raster %llu->%llu, one submit; same-frontier packed read, original TEX0/CLD, late depth and indexed RGB match; %u taps changed by eighth-grid quantization, %u differences at exact interpolation ties\n",
                    scene_w,scene_h,inset,viewport,static_cast<unsigned long long>(reference_rasters),static_cast<unsigned long long>(count),sensitive_taps,differences);
    }
    wgpuBufferRelease(frontier_readback);
    wgpuBufferRelease(band_readback);
}

int run(const char *template_filename) {
    std::ifstream templates(template_filename,std::ios::binary);
    for (auto a:{0x94b2e0,0x94b300,0x94b530}) templates.read(reinterpret_cast<char *>(PS2_RAM+a),16);
    require(bool(templates),"pinned templates");
    st32(0x58e058,base); st32(0x58e05c,scratch);
    st32(0xadec20,0x13000000); st64(0xadec40,tex);
    st32(gp-32408,bank0); st32(gp-32404,bank1);
    st32(gp-32400,bank0); st32(gp-32396,bank1);
#include "retail_pair_desc.inc"
    for (unsigned layer=0;layer<2;++layer) for (unsigned n=0;n<ng::rgb_bytes;++n)
        PS2_RAM[base+(layer?ng::current_offset:ng::old_offset)+n]=std::uint8_t(n*7+n/31+layer*41+19);
    for (unsigned layer=0;layer<2;++layer) for (unsigned row=0;row<14;++row) {
        Cpu c{}; c.budget=1'000'000;
        set32(c.r[29],sp); set32(c.r[31],0x1234);
        set32(c.r[4],base+(layer?0x4fc00:0x34a00)+7936*row);
        set32(c.r[5],base+(layer?ng::current_offset:ng::old_offset)+640*32*3*row);
        set32(c.r[8],640); set32(c.r[9],32); set32(c.r[10],scratch);
        gen::unit_000D(c,102,0);
        require(c.pc==0x1234 && c.r[29].w[0]==sp,"retail chain generator returned");
    }
    build_tables(); require(init(Mode::primary) && g_scale==1,"headless canonical device");
    require(painter.init(g_device),"native compositor startup");
    // The sealed runtime cut uses production decode and palette admission.
    // The older isolated packed controls still need one physical slot per CLD.
    if (!compare_whole_pc) g_dec_on=false;
    RawWords seed(kMemorySize/4), clut(512), map(w*h);
    for(unsigned i=0;i<seed.size();++i) seed[i]=0x804f5bdfu ^ (i*0x10203u);
    for(unsigned i=0;i<clut.size();++i) clut[i]=0x90ff0000u+i;
    constexpr unsigned indexed=0x3600;
    seed[address32(indexed,1,0,0)/4]=0x80000000u;
    if (compare_whole_pc) {
        st32(ng::backdrop,4096); st32(ng::backdrop+4,4096);
        st32(ng::backdrop+16,0x518f74);
        st32(sp+64,0x2d3c7c);
        production_scene_band(seed,clut,true);
        production_scene_band(seed,clut,false,140);
        return 0;
    }
    layout=make_buffer(map.size()*4,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
    for (unsigned page:{0u,140u}) for (unsigned controls:{0u,1u}) {
        for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) map[y*w+x]=address32(page*32u,10,x,y)/4;
        wgpuQueueWriteBuffer(g_queue,layout,0,map.data(),map.size()*4);
        RawWords reference, original_clut;
        for(mode=0;mode<3;++mode) {
            write_state(seed,1,clut);
            gif::render_reset(); g_state={}; g_state.prmodecont=g_state.colclamp=1; g_state.texa=128;
            g_state.texclut=0x8000005001ull;
            auto &s=g_state.ctx[0];
            s.xyoffset=ld32(0xc3ee40+32)|(std::uint64_t(ld32(0xc3ee40+36))<<32);
            s.frame=page|(10ull<<16)|(1ull<<24)|(controls?0x00f00000ull<<32:0ull);
            s.scissor=639ull<<16|447ull<<48; s.zbuf=1ull<<32;
            s.alpha=controls?0x58:0x44; // source-over or destination-alpha selector
            s.test=controls?(1ull|(2ull<<1)|(100ull<<4)):0ull; // rejects old, accepts current
            st32(ng::backdrop,4096); st32(ng::backdrop+4,4096);
            st32(ng::backdrop+8,100); st32(ng::backdrop+12,std::uint32_t(-17));
            st32(ng::backdrop+16,0x518f74);
            st32(sp+64,0x2d3c7c);
            st32(ng::packet_owner,bank0); st32(ng::packet_owner+4,bank0);
            st32(ng::packet_owner+48,0); st32(ng::packet_owner+64,0);
            Cpu c{}; c.budget=1'000'000;
            set32(c.r[29],sp); set32(c.r[17],ng::packet_owner); set32(c.r[28],gp);
            require(snapshot.freeze(c,ng::Source({PS2_RAM,kRamSize})),"freeze previous retail capture");
            pair.reset(); coat_source.reset(); kicks=deliveries=source_uploads=coat_jobs=0;
            set32(c.r[31],0x2cdd34); set32(c.r[4],ng::packet_owner);
            const auto counter=g_dispatches[kRaster];
            const auto submits=g_submits;
            g_pair_fixture_kick=kick_pair; gen::unit_000D(c,91,0); g_pair_fixture_kick=nullptr;
            require(c.pc==0x2cdd34 && kicks==28 && deliveries==28,"full ordered AOT producer and GIF stream");
            if(mode) paint(mode==2?32:0,mode==2?h-32:h,3);
            require(source_uploads==bool(mode) && coat_jobs==(mode==2?3u:mode),"one source upload for all ordered coats");
            flush_all(); submit();
            require(g_submits-submits==1 && !g_ordered_rgb24.size,"native coats must not add a submit");
            require(g_dispatches[kRaster]-counter==(mode?0u:28u),"original raster retirement");
            indexed_reader(0x1f0,PSMCT24,scratch,false);
            indexed_reader(0x1f1,PSMT4HL,indexed,true);
            RawWords result,palette; unsigned scale{};
            read_state(result,scale,palette);
            require(scale==1 && palette.size()==512,"raw GPU readback");
            const auto at=address32(scratch,10,0,0)/4;
            const auto *rgb=pair->rgb[1].data()+(h-32)*w*3;
            const auto last=rgb[0]|unsigned(rgb[1])<<8|unsigned(rgb[2])<<16;
            require(result[at]==(seed[at]&0xff000000u|last),"scratch keeps last current strip and raw CT24 high lane");
            require((result[address32(0x1f0*32,1,0,0)/4]&0xffffffu)==last,"subsequent textured reader sees scratch");
            if(!mode) { reference=result; original_clut=palette; }
            else if(mode==1 && !page) {
                require(palette!=original_clut && result[address32(0x1f1*32,1,0,0)/4]!=reference[address32(0x1f1*32,1,0,0)/4],
                        "late paint must expose CBP0 feedback corruption");
                std::copy_n(reference.data()+address32(0x1f1*32,1,0,0)/4,1,result.data()+address32(0x1f1*32,1,0,0)/4);
                require(result==reference,"late paint differs beyond the proven indexed read");
            } else require(result==reference && palette==original_clut,"native composite changed raw VRAM or CLUT");
        }
        std::printf("PASS page=%u live-state=%u original-raster=28->0; one submit, one source upload / three jobs; full VRAM, scratch, indexed reader, and late-paint alias control\n",page,controls);
    }
    for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) map[y*w+x]=address32(0,10,x,y)/4;
    wgpuQueueWriteBuffer(g_queue,layout,0,map.data(),map.size()*4);
    const auto stale_source=std::move(coat_source);
    auto stale_job=painter.prepare(*stale_source,coats,g_vram,layout,0,32,1);
    require(bool(stale_job),"prepare epoch control");
    painter.reset();
    require(painter.init(g_device),"reset native compositor");
    auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
    require(!painter.prepare(*stale_source,coats,g_vram,layout,0,32,1) && !painter.record(enc,*stale_job),
            "previous device epoch must not be used to stage or record coats");
    wgpuCommandEncoderRelease(enc);
    production_scene_band(seed,clut,false);
    production_scene_band(seed,clut,true);
    wgpuBufferRelease(layout); painter.reset();
    return 0;
}
}
}
int main(int argc,char **argv) {
    if(argc!=2 && !(argc==3 && std::string_view(argv[2])=="--pc-pair-parity")) return 2;
    ps2::gs::gpu::compare_whole_pc=argc==3;
    try { return ps2::gs::gpu::run(argv[1]); }
    catch(const std::exception &e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
