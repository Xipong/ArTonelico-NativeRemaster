// Headless differential: real GIF parser, native transition admission and GPU upload.
#include "gs/gs.cpp"
#include "gs/gpu/gpu.cpp"
#include <fstream>
#include <stdexcept>

namespace ps2::gs::gpu {
namespace {
namespace ng = at1_new_game_transition;
using FrameWords = std::vector<std::uint32_t>;
void require(bool v, const char *why) { if (!v) throw std::runtime_error(why); }

std::vector<Reg128> packet(std::span<const std::uint8_t> rgb, unsigned bank) {
    std::vector<Reg128> q;
    const auto add = [&](std::uint64_t lo, std::uint64_t hi) { Reg128 r{}; r.d[0]=lo; r.d[1]=hi; q.push_back(r); };
    add(0x1000000000000002,0xe); add(0x010a000000000000,0x50); add(0x0000001000000010,0x52);
    for (unsigned j=0;j<1120;++j) {
        const unsigned x=j%40*16, y=j/40*16;
        add(0x1000000000000002,0xe); add((std::uint64_t(y+448*bank)<<48)|(std::uint64_t(x)<<32),0x51);
        add(0,0x53); add(j==1119?0x0800000000008030:0x0800000000000030,0);
        const auto n=q.size(); q.resize(n+48);
        for (unsigned row=0;row<16;++row)
            std::memcpy(reinterpret_cast<std::uint8_t *>(q.data()+n)+48*row,rgb.data()+((y+row)*640+x)*3,48);
    }
    return q;
}

ng::Frame producer(const std::vector<Reg128> &q, std::span<const std::uint8_t> rgb, unsigned bank, ng::Snapshot &snapshot) {
    constexpr unsigned alloc=0x200000, current=alloc+0x6b640, sp=0x710000;
    std::vector<std::uint8_t> ram(0xc3ef00);
    const ng::Source source(ram);
    const auto store=[&](unsigned a, auto v) { std::memcpy(ram.data()+a,&v,sizeof v); };
    store(0x58e058,alloc); store(0xade9e0,bank);
    store(0xc3ee20,4096u); store(0xc3ee24,4096u); store(0xc3ee28,128u); store(0xc3ee30,0x808080u);
    store(sp+64,0x2d3c7cu);
    Cpu cpu{}; cpu.r[29].w[0]=sp; cpu.r[17].w[0]=0xade9c0;
    unsigned dma=alloc+bank*0x1a500;
    store(dma,0x10000003ull); std::memcpy(ram.data()+dma+16,q.data(),48); dma+=64;
    for (unsigned i=0;i<1120;++i,dma+=96) {
        const auto *tile=q.data()+3+i*52;
        store(dma,0x10000004ull); std::memcpy(ram.data()+dma+16,tile,64);
        const auto ref=current+i*768;
        store(dma+80,0x30000030u); store(dma+84,ref);
        std::memcpy(ram.data()+ref,tile+4,768); // post-134420 current, two different page patterns in tiles
    }
    store(dma,0x70000000ull);
    require(snapshot.freeze(cpu,source),"snapshot after 134420");
    cpu.r[29].w[0]=sp-128; cpu.r[16].w[0]=0xade9c0;
    store(sp-120,0x134804u); store(sp-40,0x134ca0u); store(sp-16,0x2cdd34u);
    const auto frozen=snapshot.direct(cpu,source);
    require(frozen.page==140*bank && frozen.rgb.size()==rgb.size() && std::equal(frozen.rgb.begin(),frozen.rgb.end(),rgb.begin()),
            "mixed-source snapshot and exact destination bank");
    store(sp-16,0x2d34f0u);
    require(snapshot.direct(cpu,source).rgb.empty(),"ordinary title owner not admitted");
    store(sp-16,0x2cdd34u);
    store(dma-12,current+(1118*768));
    require(snapshot.direct(cpu,source).rgb.empty(),"last REF source rejected");
    store(dma-12,current+(1119*768));
    ram[current+rgb.size()-1]^=1;
    require(snapshot.direct(cpu,source).rgb.empty() && frozen.rgb.back()==rgb.back(),"writable current changed; immutable snapshot did not");
    ram[current+rgb.size()-1]^=1;
    store(0xc3ee28,124u);
    require(snapshot.direct(cpu,source).rgb.empty(),"two-layer path not admitted");
    store(0xc3ee28,128u); store(0xc3ee34,7u);
    require(snapshot.direct(cpu,source).rgb.empty(),"shifted path not admitted");
    return frozen;
}

void send(std::span<const Reg128> q) {
    const auto *p=reinterpret_cast<const std::uint8_t *>(q.data());
    const auto n=unsigned(q.size());
    if (!g_new_game_capture.id || !stage_new_game_gif({queue::kGif,n*16,3,n},p)) gif::render(3,p,n);
}
void upload_seed(const FrameWords &seed) {
    State state{};
    state.bitbltbuf=10ull<<48;
    state.trxreg=640ull|(896ull<<32);
    image_begin(state); image_data(reinterpret_cast<const std::uint8_t *>(seed.data()),seed.size()*4);
    emit_all();
}
void fade(unsigned bank) {
    // Ordered, separate black coat; no clipping or fade math in the replacement.
    State s{}; s.prim=0x46; s.prmodecont=s.colclamp=1;
    auto &c=s.ctx[0]; c.frame=bank*140|(10ull<<16)|(1ull<<24); c.scissor=(639ull<<16)|(447ull<<48);
    c.alpha=0x44; c.zbuf=1ull<<32;
    Vertex v[2]{}; v[1].x=640*16; v[1].y=448*16; v[0].a=v[1].a=48;
    ++g_setup_generation; draw(s,v,2); emit_all();
}
void ppm(const std::string &path, const FrameWords &rgb) {
    std::ofstream f(path,std::ios::binary);
    f<<"P6\n640 448\n255\n";
    for (const auto p:rgb) for (unsigned c=0;c<3;++c) f.put(char(p>>(c*8)));
    require(bool(f),"write 1:1 comparison");
}
int run(const std::string &out, unsigned requested_scale, bool original_control) {
    build_tables(); require(init(Mode::primary),"headless GPU");
    require(wgpuGetVersion()==0x1d000101,"pinned WebGPU ABI");
    require(g_scale==requested_scale,"requested lattice");
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    g_pc_scene=hw::scene_init(ctx); require(g_pc_scene,"PC scene init");
    hw::scene_extent(640,448,640,448);
    std::vector<std::uint8_t> rgb(640*448*3);
    FrameWords seed(640*896);
    for (unsigned y=0;y<896;++y) for (unsigned x=0;x<640;++x) {
        seed[y*640+x] = (((x*5+y*3+77)&255)<<24)|0x00532b09u;
        if (y>=448) continue;
        const auto a=(y>=224?101u:43u); // distinct source page after tile 560
        const auto i=(y*640+x)*3;
        rgb[i]=(x/3+y/9+a)&255; rgb[i+1]=(y/2+x/13+a)&255; rgb[i+2]=(x/8+y/4+a)&255;
    }
    for (unsigned bank=0;bank<2;++bank) {
        auto q=packet(rgb,bank);
        ng::Snapshot snapshot;
        auto frozen=producer(q,rgb,bank,snapshot);
        const auto replay = [&](bool native, bool poison, bool interrupt, bool coat) {
            upload_seed(seed);
            g_state={}; gif::render_reset();
            NativeUiRequest req;
            req.new_game_id=1;
            req.new_game_op=NewGameOp::begin;
            const bool admitted=native && render_new_game(req,false);
            require(admitted==(native&&!original_control),"begin native or refuse for original control");
            const auto uploads_before=g_image_ids;
            if (poison) q.back().d[1]^=0x0100000000000000ull;
            send(std::span(q).first(3));
            for (unsigned i=0;i<1120;++i) {
                const auto tile=std::span(q).subspan(3+i*52,52);
                if (interrupt && i==560 && admitted)
                    require(!stage_new_game_gif({queue::kVblank,0,0,0},nullptr),"flush before foreign message");
                send(tile.first(4)); send(tile.subspan(4)); // authored CNT / REF split
            }
            req.new_game_op=NewGameOp::finish;
            req.new_game_frame=frozen;
            const bool exact_commit=admitted&&!poison&&!interrupt;
            const auto cache_key=content_key(frozen.rgb.data(),frozen.rgb.size());
            std::uint32_t cache_offset{};
            const bool resident=exact_commit && cache_find(cache_key,frozen.rgb.data(),frozen.rgb.size(),cache_offset);
            const auto entries_before=g_cache_uids;
            if (admitted) require(render_new_game(req,false)==exact_commit,"commit/refusal");
            if (exact_commit) {
                require(g_cache_uids==entries_before+(!resident),"one resident write on change; none for identical bytes");
                require(cache_find(cache_key,frozen.rgb.data(),frozen.rgb.size(),cache_offset),"first whole frame resident");
            }
            require(g_image_ids-uploads_before==(admitted&&!poison&&!interrupt ? 1u : 1120u),"GPU image count");
            if (poison) q.back().d[1]^=0x0100000000000000ull;
            require(gif::native_ui_render_ready() && g_state.trxdir==0 && g_state.bitbltbuf==0x010a000000000000ull &&
                g_state.trxreg==0x0000001000000010ull && g_state.trxpos==((std::uint64_t(432+448*bank)<<48)|(624ull<<32)),
                "unchanged final GIF/GS register state");
            if (coat) fade(bank);
            FrameWords raw,clut; unsigned scale{};
            read_state(raw,scale,clut); require(scale==g_scale,"full VRAM lattice readback");
            return raw;
        };
        const auto baseline=replay(false,false,false,false), native=replay(true,false,false,false);
        require(baseline==native,"entire raw VRAM differs: CT24, high byte, or page alias");
        if (original_control) {
            std::printf("PASS original control bank=%u: all 1120 uploads and full raw VRAM\n",bank);
            continue;
        }
        FrameWords original, candidate;
        for (unsigned y=0;y<896;++y) for (unsigned x=0;x<640;++x) {
            const auto addr=address32(0,10,x,y)/4;
            const bool owned=y/448==bank;
            const unsigned i=(y%448*640+x)*3;
            const auto expected=owned ? ((seed[y*640+x]&0xff000000u)|rgb[i]|(unsigned(rgb[i+1])<<8)|(unsigned(rgb[i+2])<<16)) : seed[y*640+x];
            for (unsigned s=0;s<g_scale*g_scale;++s) require(native[addr*g_scale*g_scale+s]==expected,"independent CT24/CT32 oracle");
            if (owned && g_scale==1) { original.push_back(baseline[addr]); candidate.push_back(native[addr]); }
        }
        if (g_scale==1) {
            const auto prefix=out+"/page-"+std::to_string(bank*140);
            ppm(prefix+"-original.ppm",original); ppm(prefix+"-whole.ppm",candidate);
            require(replay(false,true,false,false)==replay(true,true,false,false),"last REF payload mismatch replays original");
            require(baseline==replay(true,false,true,false),"interrupted stream replays original");
        }
        const auto coated=replay(false,false,false,true);
        require(coated!=baseline && coated==replay(true,false,false,true),"separate fade order after IMAGE");
        if (bank==1) {
            auto changed=rgb;
            changed.back()^=0x80;
            q=packet(changed,bank);
            frozen=producer(q,changed,bank,snapshot);
            const auto changed_original=replay(false,false,false,false);
            require(changed_original!=baseline && changed_original==replay(true,false,false,false) &&
                    changed_original==replay(true,false,false,false),"one-pixel change replaces the resident source");
        }
        if(g_scale==1) std::printf("PASS bank=%u scale=%u full raw VRAM, RGB, distinct high bytes, other page, fade, fallback\n",bank,g_scale);
        else std::printf("PASS bank=%u scale=%u full raw VRAM, RGB, distinct high bytes, other page, fade\n",bank,g_scale);
    }
    return 0;
}
}
}
int main(int argc,char **argv) {
    if (argc!=3 && argc!=4) return 2;
    try { return ps2::gs::gpu::run(argv[1],unsigned(std::stoul(argv[2])),argc==4); }
    catch (const std::exception &e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
