// Real offscreen compute GS, with a synthetic direct fixture and an optional
// separately bound retail decoded image. Neither fixture stubs GPU commands.
#include "gs/gpu/gpu.cpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
void check(bool ok,const char *what) { if (!ok) throw std::runtime_error(what); }
void run() {
    build_tables();
    check(init(Mode::primary) && g_scale==2,"offscreen init at SCALE=2");
    constexpr U tbp=0x37c0, fbp=0x1180, fbw=10, cbp0=0x2c94, cbp1=0x2d00;
    const auto entry = [](U i,U phase) { return (i<<24)|((0x31u+phase)<<16)|((i^0xb3u)<<8)|(phase*73u+3u); };
    const auto index = [](U x,U y,U phase) { return (x*73u+y*129u+phase*37u+19u)&255u; };
    std::vector<U> seed(kMemorySize/4,0x80707070u), old(kClutEntries,0xd15ea5edu);
    for (U phase=0;phase<3;++phase) for (U i=0;i<256;++i) {
        const U at = (i&~24u)|((i&8u)<<1)|((i&16u)>>1);
        seed[address32(phase==0?cbp0:cbp1+phase*4u,1,at%16,at/16)/4] = entry(i,phase);
    }
    write_state(seed,1,old);
    State s{}; s.prmodecont=s.colclamp=1; s.prim=0x116;
    auto &c=s.ctx[0]; c.frame=fbp/32u|(std::uint64_t(fbw)<<16); c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=1ull<<32;
    s.bitbltbuf=(std::uint64_t(tbp)<<32)|(2ull<<48)|(std::uint64_t(PSMT8)<<56);
    s.trxreg=128ull|(128ull<<32);
    const auto serial=g_serial;
    const U prior=g_clut_slot;
    const auto cluts=g_dispatches[kLoadClut], rasters=g_dispatches[kRaster], uploads=g_dispatches[kUpload];
    for (U phase=0;phase<3;++phase) {
        std::array<std::uint8_t,128*128> image{};
        for (U y=0;y<128;++y) for (U x=0;x<128;++x) image[y*128+x]=static_cast<std::uint8_t>(index(x,y,phase));
        image_begin(s); image_data(image.data(),image.size());
        c.tex0=tbp|(2ull<<14)|(std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34)|(1ull<<35)|
               (std::uint64_t(phase==0?cbp0:cbp1+phase*4u)<<37);
        // Compress the natural slot ring wrap into the fixture without
        // substituting any GPU commands: real queue_pre -> kLoadClut.
        g_clut_slot=prior;
        load_clut(c.tex0,0);
        if (phase==2) { flush_all(); break; }
        Vertex v[2]{}; v[0].x=phase*32; v[1].x=v[0].x+16; v[1].y=16;
        for (auto &x : v) { x.u=19*16; x.v=77*16; x.r=x.g=x.b=x.a=128; }
        ++g_setup_generation;
        draw(s,v,2); flush_all();
        check(!g_commands.empty() && g_commands.back().pipeline==kRaster,"reader reached original raster queue");
        const auto &p=g_param_records[g_commands.back().param];
        check(g_arena[p[2]+24]==~0u,"fixture must be direct");
        std::cout<<"reader "<<serial<<':'<<p[2]<<':'<<g_clut_slot<<":37c0 command="<<g_commands.size()-1<<'\n';
    }
    submit(); post::drain();
    const bool posted=post::g_state && post::g_state->jobs!=0;
    check(posted==post::enabled(),"forced submit worker did not actually submit");
    std::cout<<"submit_worker="<<unsigned(posted)<<'\n';
    check(g_dispatches[kLoadClut]==cluts+3 && g_dispatches[kRaster]==rasters+2 && g_dispatches[kUpload]==uploads+3,
          "all writers and consumers must actually dispatch");
    std::vector<U> mem,pal; U scale=0;
    read_state(mem,scale,pal);
    check(scale==2,"pixel output scale");
    for (U phase=0;phase<2;++phase)
        for (U k=0;k<4;++k)
            check(mem[(address32(fbp,fbw,phase*2u,0)/4)*4+k]==entry(index(19,77,phase),phase),"actual raster pixel mismatch");
    for (U i=0;i<256;++i) check(pal[i]==entry(i,2),"later same-slot overwrite not executed");
    std::cout<<"PASS original raster pixels; final same-slot CLUT overwritten, both early readers distinct\n";
}

void run_decoded(const char *path) {
    build_tables();
    check(init(Mode::primary) && g_scale==2 && g_decode && g_dec_on && g_dec_small,"decoded fixture init");
    check(bool(wgpuBufferGetUsage(g_decoded)&WGPUBufferUsage_CopySrc)==direct_material::probe().decoded,
          "decoded CopySrc must be opt-in");
    constexpr U tbp=0x3780, decoy_tbp=0x3840, fbp=0x1180, fbw=10, cbp=0x2c90, other_cbp=0x2d00;
    constexpr U x=19, y=77;
    std::array<std::uint8_t,0x4440> tim{};
    std::ifstream file(path,std::ios::binary);
    check(bool(file.read(reinterpret_cast<char *>(tim.data()),tim.size())) && file.get()==EOF,"fixture TIM2 bytes");
    auto image = std::span(tim).subspan(0x40,128*128);
    const bool mutate = !os::env("AT1_TEST_MUTATE_RGBA").empty();
    const bool invalid = !os::env("AT1_TEST_INVALID_OFFSET").empty();
    const auto entry = [&](U i) {
        const auto at=(i&~24u)|((i&8u)<<1)|((i&16u)>>1);
        U pixel;
        std::memcpy(&pixel,tim.data()+0x4040+4*at,4);
        return pixel ^ (mutate && i==image[y*128+x] ? 0x01000000u : 0u);
    };
    constexpr U later_color=0xf00dce11u;
    std::vector<U> seed(kMemorySize/4,0x80707070u), old(kClutEntries,0xd15ea5edu);
    for (U i=0;i<256;++i) {
        const auto at=(i&~24u)|((i&8u)<<1)|((i&16u)>>1);
        seed[address32(cbp,1,at%16,at/16)/4]=entry(i);
        seed[address32(other_cbp,1,at%16,at/16)/4]=later_color;
    }
    write_state(seed,1,old);
    State s{}; s.prmodecont=s.colclamp=1; s.prim=0x116;
    auto &c=s.ctx[0]; c.frame=fbp/32u|(std::uint64_t(fbw)<<16); c.scissor=(639ull<<16)|(447ull<<48); c.zbuf=1ull<<32;
    s.trxreg=128ull|(128ull<<32);
    c.tex0=decoy_tbp|(2ull<<14)|(std::uint64_t(PSMT8)<<20)|(7ull<<26)|(7ull<<30)|(1ull<<34)|(1ull<<35)|
           (std::uint64_t(cbp)<<37);
    c.tex1=0x260;
    const U prior=g_clut_slot;
    const auto upload = [&](U base,std::span<const std::uint8_t> bytes) {
        s.bitbltbuf=(std::uint64_t(base)<<32)|(2ull<<48)|(std::uint64_t(PSMT8)<<56);
        image_begin(s); image_data(bytes.data(),bytes.size());
    };
    std::array<std::uint8_t,128*128> decoy{};
    decoy.fill(static_cast<std::uint8_t>(image[y*128+x]^0xffu));
    upload(decoy_tbp,decoy);
    load_clut(c.tex0,0);
    const U slot=g_clut_slot;
    auto reader = [&](U start, U prims, const char *kind) {
        Vertex v[2]{}; v[0].x=start*16; v[1].x=v[0].x+16*16; v[1].y=16*16;
        for (auto &q : v) { q.u=x*16+8; q.v=y*16+8; q.r=q.g=q.b=q.a=128; }
        ++g_setup_generation;
        for (U i=0;i<prims;++i) draw(s,v,2);
        flush_all();
        check(!g_commands.empty() && g_commands.back().pipeline==kRaster,"decoded reader reached original raster queue");
        const U setup=g_param_records[g_commands.back().param][2], offset=g_arena[setup+24];
        check(offset<kCachedWords && g_arena[setup+22]==slot,"128x128 kept decode selected");
        std::cout<<kind<<' '<<g_serial<<':'<<setup<<':'<<slot<<':'<<std::hex<<g_arena[setup+12]<<std::dec
                 <<" command="<<g_commands.size()-1<<" offset="<<offset<<'\n';
        return std::pair{setup,offset};
    };
    // Occupy offset zero with a different actual decoded texture; an
    // observer that always copied from zero cannot pass the positive case.
    const auto decoy_offset=reader(64,kDecodePrims+1,"decoy").second;
    submit();
    const auto decodes=g_dispatches[kDecode], rasters=g_dispatches[kRaster], hits=g_dec_count.found;
    check(decodes==1 && decoy_offset==0,"decoy decode did not occupy zero");
    c.tex0=(c.tex0&~0x3fffull)|tbp;
    tail_trace::source_frame=44;
    upload(tbp,image);
    const auto first_offset=reader(0,kDecodePrims+1,"fresh").second;
    check(first_offset,"selected decoded offset must be distinct from decoy");
    submit();
    check(g_dispatches[kDecode]==decodes+1,"first real kDecode did not execute");
    const auto [setup,offset]=reader(32,1,"kept");
    check(first_offset==offset && g_dec_count.found==hits+1 && g_decodes.empty(),"next submit did not use the retained cache entry");
    // It starts in bounds, but the complete 128x128 interval does not fit.
    // Alter only the fixture's submitted reader setup, after the offer.
    if (invalid) g_arena[setup+24]=kCachedWords+kDecodedWords-1;
    g_clut_slot=prior;
    load_clut((c.tex0&~(0x3fffull<<37))|(std::uint64_t(other_cbp)<<37),0);
    check(g_clut_slot==slot,"later CLUT did not address the same slot");
    // The actual submit belongs to 45; the setup was offered at marker 44.
    tail_trace::source_frame=45;
    flush_all(); submit(); post::drain();
    const bool posted=post::g_state && post::g_state->jobs!=0;
    check(posted==post::enabled(),"forced decoded submit worker did not actually submit");
    std::cout<<"submit_worker="<<unsigned(posted)<<'\n';
    check(g_dispatches[kDecode]==decodes+1 && g_dispatches[kRaster]==rasters+2,"unexpected decoded/raster dispatch count");
    std::vector<U> mem,pal; U scale=0;
    read_state(mem,scale,pal);
    check(scale==2 && std::ranges::all_of(pal.begin(),pal.begin()+256,[](U px){return px==later_color;}),"later latch overwrite missing");
    for (U lane=0;lane<4;++lane) {
        check(mem[(address32(fbp,fbw,0,0)/4)*4+lane]==entry(image[y*128+x]),"fresh decoded raster pixel");
        if (!invalid) check(mem[(address32(fbp,fbw,32,0)/4)*4+lane]==entry(image[y*128+x]),"kept decoded raster pixel");
    }
    std::cout<<"PASS original raster pixels; production decoded color with one fresh dispatch and one kept hit\n";
}
} // namespace
} // namespace ps2::gs::gpu
int main(int argc,char **argv) {
    try { if (argc==2) ps2::gs::gpu::run_decoded(argv[1]); else ps2::gs::gpu::run(); return 0; }
    catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
