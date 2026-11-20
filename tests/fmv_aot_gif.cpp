// Original pinned AOT authors both IMAGE and sprite streams. Control, DMA
// delivery timing and selected inherited GS state are supplied by this fixture;
// original and staged replay both execute the production GIF and GS consumers.
#include "gs/gs.cpp"
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>

using namespace ps2;
using namespace ps2::gs;
using namespace ps2::gs::at1_fmv;
namespace {
constexpr unsigned gp = 0xa77a6c+28676;
constexpr unsigned object=0x1e100d0, ready_addr=object+56, decoded=0x1400000;
constexpr unsigned bank0=0x70000000, bank1=0x70002000, tbp=0x3000, upload_chain=0x1600000;
static_assert(decoded+image_bytes <= upload_chain);
constexpr unsigned ox=1728*16, oy=1824*16;
constexpr unsigned material6=0x00ae0000-5408+6*320;
constexpr unsigned builder=0x00ae0000-5696, tex_handle=0x13000000;
constexpr unsigned returned=0x14cec0, draw_flush=0x1069cc;
enum Trial { good, repeat, foreign, depth, path1, path2, external_present, alpha, texture, payload,
             late_ad, missing, overflow, backend, new_content, opening, opening_wrong_name,
             roll, roll_linear, roll_payload };
Trial trial;
Geometry shape{1};
std::uint64_t scratch_tex0() { return tbp|(1ull<<14)|(6ull<<26)|(std::uint64_t(shape.scale==2?8:9)<<30)|(1ull<<34); }
std::shared_ptr<const at1::hd::Image> first_image;
unsigned sent, submitted, uploads, strips, kicks, texflushes, cleanup, whole_draws, overlays, presents, syncs, commits;

void dispatch(queue::Header h, const std::uint8_t *data) {
    if (stage_fmv_gif(h,data)) return;
    if (h.type == queue::kGif) gif::render(h.arg0,data,h.arg1);
    else {
        assert(h.type == queue::kPresent && trial==external_present && strips==39);
        ++presents;
    }
}
void send(unsigned path, const void *data, unsigned n) {
    dispatch({queue::kGif,n*16,path,n},static_cast<const std::uint8_t *>(data));
}

void bind_material(Cpu &c) {
    assert(c.r[31].w[0]==0x1118a0);
    st64(material6+32,scratch_tex0());
    c.pc=c.r[31].w[0];
}

void ad(const std::initializer_list<std::pair<std::uint64_t,std::uint64_t>> &regs, unsigned path=3) {
    std::array<Reg128,12> q{};
    assert(regs.size()<q.size());
    q[0].d[0]=(1ull<<60)|0x8000|regs.size(); q[0].d[1]=0xe;
    unsigned i=1;
    for(const auto [v,a]:regs) {q[i].d[0]=v; q[i++].d[1]=a;}
    send(path,q.data(),i);
}

void upload(unsigned chain) {
    // The unmodified 14D078/34xxxx built the chain. Interpret only its two
    // known DMAC roles here: two CNT runs then external REF payload.
    chain=source::physical(chain);
    assert(chain==upload_chain && sent==submitted && sent<shape.strips());
    assert(ld32(chain)==0x10000003u && ld32(chain+64)==0x10000004u);
    const auto ref=chain+16*(2+upload_header_qwc);
    assert(ld32(ref)==shape.strip_size()/16 && source::physical(ld32(ref+4))==decoded+sent*shape.strip_size());
    ++submitted;
    send(3,PS2_RAM+chain+16,3);
    send(3,PS2_RAM+chain+80,4);
    auto *pixels=PS2_RAM+source::physical(ld32(ref+4));
    if ((trial==payload || trial==roll_payload) && sent+1==shape.strips()) {
        pixels[shape.strip_size()-1]^=4; // one changed raw alpha byte, last pixel
        send(3,pixels,shape.strip_size()/16);
        pixels[shape.strip_size()-1]^=4;
    } else send(3,pixels,shape.strip_size()/16);
}

void overlay(unsigned path) {
    // Distinct sprite and ALPHA write just before the final strip. Any
    // original-path rewrite must restore the 39 precedents before this.
    ad({{6,0x00},{0x80112233,0x01},{ox+256|(std::uint64_t(oy)<<16),0x05},
        {ox+512|(std::uint64_t(oy+16)<<16),0x05},{0x48,0x42}},path);
}
}

namespace gen {
void unit_0001(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &,unsigned,unsigned);
void unit_0004(Cpu &,unsigned,unsigned);
void unit_0090(Cpu &,unsigned,unsigned);
void unit_000D(Cpu &c,unsigned entry,unsigned) {
    assert(entry==131 && c.r[31].w[0]==0x14d51c);
    upload(c.r[4].w[0]);
    c.pc=c.r[31].w[0];
}
void unit_0020(Cpu &c,unsigned entry,unsigned) {
    assert(c.r[4].w[0]==object-208);
    if(entry==211) st16(c.r[4].w[0]+20,tbp);
    else if(entry==216) ++cleanup;
    else assert(entry==210);
    c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    if(entry==239) {
        assert(c.r[31].w[0]==draw_flush && c.r[6].w[0]==9 && submitted==sent+1);
        const auto addr=c.r[5].w[0];
        assert(addr==(sent&1?bank1:bank0));
        auto *bytes=fast<std::uint8_t>(addr);
        assert(bytes);
        if(sent==39) {
            if (trial==path1 || trial==path2) overlay(trial==path1?1:2);
            if (trial==external_present) dispatch({queue::kPresent,0,0,0},nullptr);
            if (trial==alpha) bytes[3*16+12]=64;
            if (trial==texture) bytes[4*16+4]^=4;
            if (trial==late_ad) { bytes[16]=0x48; bytes[24]=0x42; }
        }
        if (sent!=39 || trial!=missing) for(unsigned q=0;q<9;++q) send(3,bytes+q*16,1);
        if (sent==39 && trial==overflow) {
            ad({{0x48,0x42}});
            assert(strips==40 && !whole_draws && g_state.ctx[0].alpha==0x48);
        }
        ++sent;
    } else {
        assert(entry==132 || entry==253);
        if (c.r[31].w[0]==0x14d58c) ++syncs;
    }
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {assert(entry==123); c.pc=c.r[31].w[0];}
#include "fmv_bound_aot.inc"
}

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { std::abort(); }
void breakpoint(Cpu &,std::uint32_t) {std::abort();}
std::uint16_t slow_ld16(unsigned) {std::abort();}
std::uint8_t *aliased_ram(unsigned a) {
    auto *p=fast<std::uint8_t>(source::physical(a));
    assert((a>>28)==2 && p); return p;
}
std::uint32_t slow_ld32(unsigned a) {return load<std::uint32_t>(aliased_ram(a));}
std::uint64_t slow_ld64(unsigned a) {return load<std::uint64_t>(aliased_ram(a));}
void slow_ld128(unsigned,Reg128&) {std::abort();}
void slow_st16(unsigned,std::uint16_t) {std::abort();}
void slow_st32(unsigned a,unsigned v) {store(aliased_ram(a),v);}
void slow_st64(unsigned a,std::uint64_t v) {store(aliased_ram(a),v);}
void slow_st128(unsigned a,const Reg128 &v) {store(aliased_ram(a),v);}
bool preempt(Cpu&) {std::abort();}
std::uint64_t now(){return 0;}
std::uint64_t scheduled_at(int){std::abort();}
void schedule(int,std::uint64_t,std::function<void()>){std::abort();}
std::uint64_t frame_count(){return 0;}
}
namespace ps2::os { FILE *open(const char *path,const char *mode){return std::fopen(path,mode);} }
namespace ps2::hw { void intc_raise(unsigned){std::abort();} }
namespace ps2::vu { unsigned g_trace_vu1_pc; void trace_dump(const char*){std::abort();} }
namespace ps2::gs::queue {
bool active(){return true;}
bool vu_active(){return false;}
Role &role(){static Role value=Role::Emulation; return value;}
Ring &outbox(){static Ring ring; return ring;}
void wait(std::atomic<std::uint32_t>&,std::uint32_t){std::abort();}
void Ring::publish(){std::abort();}
void post(Type type,std::uint32_t arg0,std::uint32_t arg1,const void *data,std::uint32_t bytes) {
    assert(type==kNativeUi && !arg0 && !arg1 && bytes==sizeof(std::uintptr_t));
    std::uintptr_t ptr{};
    std::memcpy(&ptr,data,bytes);
    auto &req=*reinterpret_cast<NativeUiRequest *>(ptr);
    assert(!stage_fmv_gif({type,bytes,arg0,arg1},static_cast<const std::uint8_t *>(data)));
    if (req.movie_op==FmvOp::begin) assert(!sent && !uploads && !kicks);
    else {
        assert(req.movie_op==FmvOp::finish && syncs==1 && sent==shape.strips() && submitted==sent);
        assert(req.movie_frame && req.movie_frame->object==object && req.movie_frame->picture==31 && req.movie_frame->tbp==tbp);
        if (g_fmv_capture.id) assert(!kicks && !uploads && !texflushes);
    }
    req.accepted=render_fmv(req,false);
    if (req.movie_op==FmvOp::finish) commits+=req.accepted;
    req.done.store(1);
}
}
namespace ps2::gs::gpu {
Mode g_current_mode=Mode::primary;
bool draw_title_sprite(const State &,const Vertex *,int){ std::abort(); }
void consume_title_sprite(const State &,const Vertex *){ std::abort(); }
void draw(const State &s,const Vertex *v,int count) {
    if(s.prim==6) {assert((trial==path1 || trial==path2) && kicks==39); ++overlays; return;}
    const auto i=kicks++;
    const auto tex0=scratch_tex0();
    assert(count==2 && s.prim==0x156 && s.ctx[0].tex0==(i==39 && trial==texture ? tex0^(1ull<<34) : tex0) && uploads==i+1);
    assert(v[0].x==ox+i*shape.strip_dx() && v[1].x==v[0].x+shape.strip_dx());
    assert(v[0].y==oy && v[1].y==oy+height*16);
    const auto phase=shape.phase();
    assert(v[0].u==phase && v[1].u==256+phase && v[0].v==phase && v[1].v==shape.decoded_height()*16+phase);
    assert(s.ctx[0].alpha==((trial==path1 || trial==path2 || trial==late_ad) && i==39 ? 0x48 : 0x44));
    assert(v[0].a==(trial==alpha && i==39?64:128) && v[1].a==v[0].a);
    ++strips;
}
bool can_draw_fmv(){return trial!=backend || sent<40;}
void draw_fmv(const State &whole,const Vertex (&v)[2],std::shared_ptr<const at1::hd::Image> image) {
    ++whole_draws;
    assert(texflushes==1 && uploads==1 && !strips && !kicks);
    const auto w=shape.decoded_width(), h=shape.decoded_height();
    assert(whole.ctx[0].alpha==0x44 && (whole.ctx[0].tex0>>26&15u)==(shape.scale==2?9:10));
    assert(v[1].x==ox+width*16 && v[1].u==w*16+shape.phase());
    assert(image && image->width==w && image->height==h && image->blocks.size()==w*h);
    if(trial==good) first_image=image;
    if(trial==repeat) assert(image==first_image);
    if(trial==new_content) assert(image!=first_image && image->blocks.back()==0x81000027u);
}
void image_begin(const State &s) { assert((s.trxdir&3)==0 && s.trxreg==(strip_width|(std::uint64_t(shape.decoded_height())<<32))); }
void image_data(const std::uint8_t *data,std::size_t bytes) {
    assert(bytes==shape.strip_size() && load<std::uint32_t>(data)==(uploads|0x80000000u));
    ++uploads;
}
void texflush(){assert(uploads==texflushes+1); ++texflushes;}
void flush(){}
void wait_idle(){}
void local_copy(const State &){std::abort();}
void load_clut(std::uint64_t,std::uint64_t){std::abort();}
void download(std::uint8_t*,unsigned,unsigned){std::abort();}
bool download_async(std::uint8_t*,unsigned,unsigned,unsigned){std::abort();}
void reset_title(){std::abort();}
void reset_downloads(bool){std::abort();}
}

int main(int argc,char **argv) {
    assert(argc==3);
    const std::string_view mode=argv[2];
    const auto playback=mode=="whole-qa" ? Playback::qa_whole : mode=="original" ? Playback::original : Playback::player;
    if (playback==Playback::player) assert(!unsetenv("PS2_AT1_FMV_MODE"));
    else assert(!setenv("PS2_AT1_FMV_MODE",argv[2],1));
    static_assert(use_whole_frame(35,Playback::player) && !use_whole_frame(94,Playback::player));
    static_assert(!use_whole_frame(35,Playback::original) && !use_whole_frame(94,Playback::original));
    static_assert(use_whole_frame(94,Playback::qa_whole) && !use_whole_frame(95,Playback::qa_whole));
    static_assert(use_whole_frame(85,Playback::qa_whole) && use_whole_frame(85,Playback::player) && !use_whole_frame(85,Playback::original));
    std::ifstream elf(argv[1],std::ios::binary);
    for(const auto [addr,n]: {std::pair{source::movie_table+94*20,20u}, {0x990f58u,22u},
        {source::movie_table+85*20,20u}, {0x990e80u,22u},
        {source::movie_table+35*20,20u}, {0x990910u,18u}, {0xa77a74u,12u},
        {0x94b530u,16u},{0x94b2e0u,16u},{0x9910e0u,16u}}) elf.read(reinterpret_cast<char*>(PS2_RAM+addr),n);
    assert(elf && elf.peek()==EOF);
    for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x)
        st32(decoded+4*(x/strip_width*height*strip_width+y*strip_width+x%strip_width),x/strip_width|0x80000000u);
    st32(object+200,31);
    st32(ready_addr,decoded); st32(ready_addr+12,width); st32(ready_addr+16,height);
    for(unsigned i=388;i<=400;i+=4) st32(object+i,128);
    for(unsigned i=0;i<40;++i) st32(object+228+i*4,upload_chain);
    st16(0x00ae0000-5642,height);
    st32(object+412,source::one); st32(object+416,source::one);
    st32(gp-28688,width);
    st32(gp-32408,bank0); st32(gp-32404,bank1);
    st32(gp-32400,bank0); st32(gp-32396,bank1);
    st32(material6,tex_handle);
    for (auto run:{good,repeat,foreign,depth,path1,path2,external_present,alpha,texture,payload,late_ad,missing,overflow,backend,new_content,opening,opening_wrong_name,roll,roll_linear,roll_payload}) {
        if (playback!=Playback::qa_whole && run!=good && run!=opening && run!=opening_wrong_name &&
            run!=roll && run!=roll_linear && run!=roll_payload) continue;
        trial=run;
        const bool half=trial==roll || trial==roll_linear || trial==roll_payload;
        shape={half?2u:1u};
        if (half) {
            const auto w=shape.decoded_width(), h=shape.decoded_height();
            for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x)
                st32(decoded+4*(x/strip_width*h*strip_width+y*strip_width+x%strip_width),x/strip_width|0x80000000u);
            st32(ready_addr+12,w); st32(ready_addr+16,h); st16(0x00ae0000-5642,h);
            st32(gp-28688,w); // original descriptor reservation uses validated decoder width
            st32(object+412,shape.scale_bits()); st32(object+416,shape.scale_bits());
        }
        sent=submitted=uploads=strips=kicks=texflushes=cleanup=whole_draws=overlays=presents=syncs=commits=0;
        if (trial==new_content) st32(decoded+image_bytes-4,0x81000027u);
        st32(builder,bank0); st32(builder+4,bank0); st32(builder+48,0); st32(builder+64,0);
        st32(source::current_record,half ? 85 : trial==foreign ? 95 : trial==opening || trial==opening_wrong_name ? 35 : 94);
        if (trial==opening_wrong_name) st32(source::movie_table+35*20,0x990f58u);
        st32(object-16,source::poll_return);
        gif::render_reset();
        g_state=State{};
        ad({{1,0x1a},{(std::uint64_t(oy)<<32)|ox,0x18},{(447ull<<48)|(639ull<<16),0x40},
            {(10ull<<16),0x4c},{trial==depth ? 0ull : (1ull<<32),0x4e},
            {0x44,0x42},{0x30000,0x47},{5,8},{1,0x46},{trial==roll_linear?0x60u:0u,0x14}});
        Cpu c{}; c.budget=300000; set32(c.r[29],object-32); set32(c.r[31],returned);
        set32(c.r[28],gp); set32(c.r[5],object+56); set32(c.r[6],object);
        gen::unit_0013(c,166,0);
        assert(c.pc==returned && c.r[29].w[0]==object-32 && cleanup==1 && syncs==1 && !g_fmv_capture.id);
        const bool accepted=(playback==Playback::qa_whole && (trial==good || trial==repeat || trial==new_content)) ||
                            (playback!=Playback::original && (trial==opening || trial==roll));
        const unsigned expected=shape.strips()-unsigned(trial==missing);
        assert(uploads==shape.strips() && texflushes==expected-unsigned(trial==late_ad) && kicks==(accepted ? 0 : expected));
        assert(commits==unsigned(accepted) && whole_draws==unsigned(accepted) && strips==(accepted?0:expected));
        assert(overlays==unsigned(trial==path1 || trial==path2) && presents==unsigned(trial==external_present));
        std::fprintf(stderr,"trial=%u images=%u texflush=%u strips=%u whole=%u\n",unsigned(trial),uploads,texflushes,strips,whole_draws);
    }
    assert(g_fmv_counts.opening==unsigned(playback!=Playback::original));
    assert(g_fmv_counts.ending==(playback==Playback::qa_whole ? 3u : 0u));
    assert(g_fmv_counts.roll==unsigned(playback!=Playback::original));
    assert(g_fmv_counts.roll_refused==(playback!=Playback::original ? 2u : 0u));
    assert(g_fmv_counts.accepted==g_fmv_counts.opening+g_fmv_counts.ending+g_fmv_counts.roll);
    std::puts("PASS retail AOT IMAGE + draw -> ordered PATH3 -> production GIF/GS; whole frame, content reuse and late original fallback");
}
