// Bounded CPU witness: private authenticated AOT -> real GIF/GS -> recording GPU.
#include "gs/gs.cpp"
#include "dmac.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <cassert>
#include <fstream>

using namespace ps2;
using namespace ps2::gs;
namespace title = ps2::gs::at1_title_backdrop;
namespace {
constexpr unsigned base=0x200000, packet=0x700000, sp=0x710000, returned=0x134ca0;
constexpr unsigned back=base+0x6b640, front=base+0x183640, globals=0xc3ee20;
constexpr unsigned bank0=0x70000000, bank1=0x70002000, gp=0xa77a6c+28676;
constexpr unsigned bp=0x3000, step=7936;
constexpr unsigned old_chain=base+0x34a00, new_chain=base+0x4fc00;
constexpr std::uint64_t tex=bp|(10ull<<14)|(1ull<<20)|(10ull<<26)|(5ull<<30);
constexpr unsigned kMaxDepth=32;
unsigned game_dma, authored, ordinary, uploads, commits, whole;
unsigned mutation;
unsigned accepted_id, whole_rgba[2];
bool strips_run;
unsigned palette, expected_rgb, scratch_calls, scratch_commits, scratch_source;
unsigned scratch_refusal;
bool prove_compact_upload;
unsigned compact_bands, typed_stages, compact_irqs, compact_posts, sdk_waits, sdk_reads, texflushes;
bool typed_commit;
bool wrong_strip, wrong_owner, changed_image;
constexpr unsigned changed_strip=6;
bool compact_vu, compact_masked, compact_full, compact_alias;
constexpr unsigned source_depth(unsigned strip, bool second) { return 0x11220000u + strip*37 + (second ? 11 : 0); }
void deliver(unsigned path,const std::uint8_t *p,unsigned n) {
    const queue::Header h{queue::kGif,n*16,path,n};
    if (g_new_game_scratch.image && stage_new_game_scratch(h,p)) return;
    if (!stage_title_gif(h,p)) gif::render(path,p,n);
}
void retail_dma(Cpu &,unsigned,unsigned);
void chain(Cpu &c,unsigned entry,unsigned depth) {
    auto addr=c.r[5].w[0];
    ++game_dma;
    if (prove_compact_upload) {
        constexpr unsigned dma=0x1000a000u;
        const auto irq=compact_irqs;
        const auto prior=compact_bands;
        // The ordinary DMAC resolves these RAM aliases to the same bytes.
        // The scoped descriptor verifier deliberately requires the retail REF.
        auto &ref=fast<Reg128>(addr+9*16)->d[0];
        if (compact_alias) ref^=std::uint64_t(kRamSize)<<32;
        const bool change=changed_image && game_dma==changed_strip+1;
        auto &last=PS2_RAM[scratch_source+(changed_strip+1)*title::CompactBandDma::byte_count-1];
        if (change) last^=0x80;
        retail_dma(c,entry,depth);
        if (change) last^=0x80;
        if (compact_alias) ref^=std::uint64_t(kRamSize)<<32;
        assert(compact_bands==prior+unsigned(!compact_masked && !compact_full && !compact_alias) && compact_irqs==irq+1);
        if (compact_masked) {
            const auto before=g_title_capture.used;
            assert(g_title_capture.id);
            queue::role()=queue::Role::Vu;
            gif::set_path3_masked(false);
            gif::vif1_idle();
            queue::role()=queue::Role::Emulation;
            assert(g_title_capture.used==before+3+80*(4+48));
        }
        assert(dmac::read(dma)==0x70000005u && dmac::read(dma+0x10)==addr+7760u &&
            !dmac::read(dma+0x20) && dmac::read(dma+0x30)==addr+7744u);
        assert(g_shadow.buf==title::CompactBandDma::transfer(bp) &&
               g_shadow.reg==title::CompactBandDma::tile_size && !g_shadow.offset &&
               g_shadow.pos==title::CompactBandDma::position(79));
        return;
    }
    for (unsigned tag_count=0;tag_count<2500;++tag_count) {
        const auto tag=ld64(addr);
        const auto kind=unsigned((tag>>28)&7), qwc=unsigned(tag)&65535;
        addr+=16;
        if (kind==7) {assert(!qwc); return;}
        if (kind==1) {deliver(3,fast<std::uint8_t>(addr),qwc); addr+=16*qwc;}
        else {assert(kind==3); deliver(3,fast<std::uint8_t>(unsigned(tag>>32)),qwc);}
    }
    std::abort();
}
}
namespace ps2::gen {
void unit_0001(Cpu &, unsigned, unsigned);
void unit_0003(Cpu &, unsigned, unsigned);
void unit_0004(Cpu &, unsigned, unsigned);
void unit_000D(Cpu &, unsigned, unsigned);
void unit_0091(Cpu &,unsigned,unsigned) { std::abort(); }
void unit_008F(Cpu &c,unsigned entry,unsigned depth);
void sdk_dma(Cpu &c,unsigned entry,unsigned depth) {
#include "title_sdk_dma.inc"
}
void unit_008F(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==236) {
        chain(c,entry,depth);
        if (prove_compact_upload) return;
    } else if (prove_compact_upload && (entry==253 || entry==219 || entry==227)) {
        if (entry==253) ++sdk_waits;
        sdk_dma(c,entry,depth);
        return;
    } else if (entry==239) {
        ++authored;
        const auto rr=c.r[5].w[0], n=c.r[6].w[0];
        assert(n>=9 && (rr==bank0 || rr==bank1));
        if (mutation==1 && authored==2) { // second sprite alpha in the actual bank
            assert(ld64(rr+(n-7)*16)==0x60ab400000008001ull);
            st32(rr+(n-6)*16+12, ld32(rr+(n-6)*16+12)^1u);
        } else if (mutation==2 && authored==1) { // intervening non-GIF event
            assert(!stage_title_gif({queue::kVblank,0,0,0},nullptr));
            assert(uploads==80 && !ordinary && !whole);
        } else if (mutation==3 && authored==1) { // first sprite TEX0 in actual bank
            assert(ld64(rr+(n-7)*16)==0x60ab400000008001ull);
            st64(rr+(n-5)*16,ld64(rr+(n-5)*16)^1u);
        } else if (mutation==10 && authored==1) {
            // Z came from the live source descriptor and is part of proof.
            st32(rr+(n-3)*16+8,source_depth(0,false)+1);
        }
        if ((mutation==5 || mutation==6) && authored==1) {
            // This packed one-loop, two-register A+D shape was seen in
            // the actual Windows title PATH3 at qword 4167. The second
            // control uses an ineligible PRIM write with the same value.
            assert(ld64(rr+(n-7)*16)==0x60ab400000008001ull);
            Reg128 ad[3]{};
            ad[0].d[0]=0x2000000000008001ull; ad[0].d[1]=0xee;
            ad[1].d[1]=0x42; // ALPHA_1
            ad[2].d[0]=mutation==5 ? 0 : 0x156;
            ad[2].d[1]=mutation==5 ? 0x47 : 0x00; // TEST_1 or PRIM
            deliver(3,fast<std::uint8_t>(rr),n-7);
            deliver(3,reinterpret_cast<const std::uint8_t *>(ad),3);
            deliver(3,fast<std::uint8_t>(rr+(n-7)*16),7);
            c.pc=c.r[31].w[0];return;
        }
        if (strips_run && authored==7 && mutation==13) {
            assert(!stage_title_gif({queue::kVblank,0,0,0},nullptr));
            assert(ordinary==6 && uploads==7*80 && !whole);
        }
        if (strips_run && authored==14 && mutation==12) {
            const auto flush=rr+(n-8)*16;
            assert(ld64(flush)==0 && ld64(flush+8)==0x3f);
            st64(flush,1); // Same register side effect, outside the byte-exact typed plan.
        }
        if (strips_run && authored==14 && mutation==7) {
            Reg128 ad[2]{};
            ad[0].d[0]=0x1000000000008001ull; ad[0].d[1]=0xe;
            ad[1].d[0]=0x48; ad[1].d[1]=0x42; // PATH1 ALPHA_1, after 13 original draws
            deliver(1,reinterpret_cast<const std::uint8_t *>(ad),2);
            assert(!g_title_capture.id && ordinary==13 && uploads==1120 && !whole);
        }
        if (strips_run && authored==7 && mutation==8) c.budget=-1;
        if (mutation==11 || (strips_run && !mutation && authored%2==0)) {
            deliver(3,fast<std::uint8_t>(rr),n-5);
            for (unsigned q=n-5; q<n; ++q) deliver(3,fast<std::uint8_t>(rr+q*16),1);
        } else if (!(strips_run && authored==14 && mutation==9)) deliver(3,fast<std::uint8_t>(rr),n);
    } else assert(entry==132 || entry==253);
    c.pc=c.r[31].w[0];
}
void unit_008B(Cpu &c,unsigned entry,unsigned) { assert(entry==123); c.pc=c.r[31].w[0]; }
void unit_0090(Cpu &c,unsigned entry,unsigned) { assert(entry==314); c.pc=c.r[31].w[0]; }
#include "title_aot.inc"
}
namespace {
void retail_dma(Cpu &c,unsigned entry,unsigned depth) { ps2::gen::sdk_dma(c,entry,depth); }
}
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { std::abort(); }
void watch_span(unsigned,unsigned,const char *) {}
void drain_vu_thread() {std::abort();}
std::uint64_t frames_run(){return 0;}
std::uint8_t slow_ld8(unsigned) {std::abort();}
std::uint16_t slow_ld16(unsigned) {std::abort();}
std::uint32_t slow_ld32(unsigned a) {
    assert(prove_compact_upload && (a==0x1000a000u || a==0x1000a030u));
    ++sdk_reads;
    return dmac::read(a);
}
std::uint64_t slow_ld64(unsigned) {std::abort();}
void slow_ld128(unsigned,Reg128&) {std::abort();}
void slow_st16(unsigned,std::uint16_t) {std::abort();}
void slow_st32(unsigned a,unsigned v) {
    if (prove_compact_upload && (a==0x1000a000u || a==0x1000a020u || a==0x1000a030u)) {
        if (a==0x1000a000u) assert(v==0x70000105u);
        dmac::write(a,v);
        return;
    }
    assert((a>>28)==2); st32(a&0xfffffff,v);
}
void slow_st64(unsigned a,std::uint64_t v) {assert((a>>28)==2); st64(a&0xfffffff,v);}
void slow_st128(unsigned,const Reg128&) {std::abort();}
bool preempt(Cpu&) {assert(strips_run && mutation==8); return true;}
std::uint64_t now(){return 0;}
std::uint64_t scheduled_at(int){std::abort();}
void schedule(int,std::uint64_t,std::function<void()>){std::abort();}
std::uint64_t frame_count(){return 0;}
}
namespace ps2::os { FILE *open(const char *path,const char *mode){return std::fopen(path,mode);} }
namespace ps2::kernel { bool in_handler(){return false;} int current_thread(){return 0;} }
namespace ps2::hw {
void intc_raise(unsigned){std::abort();}
void dmac_raise(unsigned ch){assert(ch==2); ++compact_irqs;}
unsigned read32(unsigned){std::abort();}
}
namespace ps2::ipu { void dma_started(int){std::abort();} }
namespace ps2::vif {
void transfer(int,const std::uint8_t *,unsigned){std::abort();}
void transfer_words(int,const unsigned *,unsigned){std::abort();}
void transfer_capture_setup(const std::uint8_t *,const ps2::gs::at1_new_game_transition::ReadbackSlice &){std::abort();}
void flush(int){}
bool stalled(int){return false;}
}
namespace ps2 { alignas(64) std::uint8_t g_vu0_code[4096],g_vu1_code[16384],g_vu0_mem[4096],g_vu1_mem[16384]; }
namespace ps2::vu {
void code_changed(int){std::abort();}
void code_changed(int,std::uint32_t){std::abort();}
unsigned g_trace_vu1_pc; void trace_dump(const char*){std::abort();}
}
namespace ps2::gs::queue {
void Ring::post_with_trailer(Type,std::uint32_t,std::uint32_t,const void*,std::uint32_t,const void*,std::uint32_t,const void*,std::uint32_t) {
    std::abort(); // HSE observation is not armed in this fixture
}
bool active(){return true;}
bool vu_active(){return compact_vu;}
Role &role(){static Role r=Role::Emulation; return r;}
Ring &outbox(){static Ring r; return r;}
Ring &vu(){return outbox();}
void wait(std::atomic<std::uint32_t>&,std::uint32_t){std::abort();}
void post(Type type,std::uint32_t arg0,std::uint32_t arg1,const void *payload,std::uint32_t n) {
    if (type==kGif) {
        assert(n==arg1*16);
        const auto *bytes=static_cast<const std::uint8_t *>(payload);
        if (compact_vu && role()==Role::Emulation) {
            role()=Role::Vu;
            gif::transfer_queued(arg0,bytes,arg1,n);
            role()=Role::Emulation;
        } else deliver(arg0,bytes,arg1);
        return;
    }
    if (type==kScratchUpload) {
        assert(n==sizeof(title::CompactBandDma));
        ++compact_bands;
        const auto prior=g_title_capture.typed_bands;
        const auto *bytes=static_cast<const std::uint8_t *>(payload);
        if ((wrong_strip || wrong_owner) && compact_bands==changed_strip+1) {
            title::CompactBandDma band;
            std::memcpy(&band,payload,n);
            if (wrong_strip) --band.source.strip;
            if (wrong_owner) ++band.source.owner;
            render_scratch_upload({type,n,arg0,arg1},reinterpret_cast<const std::uint8_t *>(&band));
        } else render_scratch_upload({type,n,arg0,arg1},bytes);
        if (g_title_capture.typed_bands==prior+1) {
            ++typed_stages;
            assert(!g_title_capture.used && !g_title_capture.messages);
        }
        return;
    }
    assert(type==kNativeUi && !arg0 && !arg1 && n==sizeof(std::uintptr_t));
    std::uintptr_t ptr;
    std::memcpy(&ptr,payload,n);
    auto *req=reinterpret_cast<NativeUiRequest *>(ptr);
    assert(!stage_title_gif({type,n,0,0},static_cast<const std::uint8_t *>(payload)));
    const bool blocked=mutation==4 && req->title_op==TitleOp::finish;
    req->accepted=render_title(*req,blocked);
    if (req->title_op==TitleOp::finish && req->accepted) ++commits;
    req->done.store(1);
}
void Ring::post(Type type,std::uint32_t a,std::uint32_t b,const void *p,std::uint32_t n) {
    ps2::gs::queue::post(type,a,b,p,n);
}
bool Ring::try_post(Type type,std::uint32_t a,std::uint32_t b,const void *p,std::uint32_t n) noexcept {
    assert(type==kScratchUpload);
    if (compact_full) return false;
    ++compact_posts;
    if (compact_vu) {
        role()=Role::Vu;
        if (compact_masked) gif::set_path3_masked(true);
        const auto before=uploads;
        const auto scratch_before=scratch_calls;
        gif::transfer_title_upload_queued(static_cast<const std::uint8_t *>(p),n);
        if (compact_masked) assert(uploads==before && scratch_calls==scratch_before);
        role()=Role::Emulation;
    } else ps2::gs::queue::post(type,a,b,p,n);
    return true;
}
void Ring::publish(){std::abort();}
}
namespace ps2::gs::gpu {
Mode g_current_mode=Mode::primary;
void draw(const State &s,const Vertex *v,int count) {
    assert(count==2 && s.prim==0x156 && v[1].y-v[0].y==32*16);
    if (strips_run && ordinary==13 && mutation==7) assert(s.ctx[0].alpha==0x48);
    ++ordinary;
}
bool prepare_title(const State &,const title::Plan &p) {
    assert(!accepted_id && !ordinary && !uploads);
    if (strips_run) {
        assert(p.draw_only && p.count==1 && p.layers[0].rgb.front()==expected_rgb);
        typed_commit=g_title_capture.typed_bands==title::strips;
        assert(!typed_commit || (!g_title_capture.used && !g_title_capture.messages));
        assert(p.layers[0].rgb.data()!=PS2_RAM+front && p.layers[0].rgb.data()!=PS2_RAM+back);
    }
    if (p.direct) {
        assert(!authored && p.count==1 && (p.frame_page==0 || p.frame_page==140));
        ++whole;
    } else accepted_id=p.count;
    return true;
}
void consume_title_sprite(const State &s,const Vertex *v) {
    assert(accepted_id && whole<2 && s.prim==0x156 && s.ctx[0].tex0==(strips_run ? title::strip_tex0|bp : tex) && v[1].y-v[0].y==32*16);
    if (strips_run) assert((uploads==80 || scratch_commits==1) && palette==1);
    assert(s.count==2 && v[0].z==source_depth(0,false) && v[1].z==source_depth(0,true));
    assert(v[0].s==1.5f && v[1].t==2.0f && v[1].f==91);
    whole_rgba[whole++]=v[0].r|(unsigned(v[0].g)<<8)|(unsigned(v[0].b)<<16)|(unsigned(v[0].a)<<24);
    --accepted_id;
}
void image_begin(const State &s) { assert(s.trxdir==0 && s.trxreg==(16ull|(16ull<<32))); }
void image_data(const std::uint8_t *data,std::size_t bytes) {
    assert(bytes==title::CompactBandDma::tile_bytes);
    if (changed_image || scratch_refusal==7) {
        const unsigned start=(changed_image ? 0 : changed_strip*title::CompactBandDma::byte_count)+uploads*bytes;
        const auto *expected=PS2_RAM+scratch_source+start;
        const bool changed_tile=changed_image &&
            start+bytes==(changed_strip+1)*title::CompactBandDma::byte_count;
        assert(!std::memcmp(data,expected,bytes-unsigned(changed_tile)));
        if (changed_tile) assert(data[bytes-1]==(expected[bytes-1]^0x80));
    }
    ++uploads;
}
void texflush(){if (strips_run) ++texflushes;}
bool replace_shared_scratch(unsigned block,std::span<const std::uint8_t> rgb) {
    assert(block==bp && rgb.size()==32*640*3 && scratch_calls==palette);
    static_assert(title::strip_height==32);
    for (unsigned y=0;y<32;++y) for (unsigned x=0;x<640;++x)
        assert(!std::memcmp(rgb.data()+(y*640+x)*3,
            PS2_RAM+scratch_source+title::rgb_offset(x,y+32*scratch_calls),3));
    ++scratch_calls;
    if (scratch_refusal==scratch_calls) return false;
    ++scratch_commits;
    return true;
}
void flush(){}
void wait_idle(){}
void local_copy(const State &){std::abort();}
void load_clut(std::uint64_t tex0,std::uint64_t){
    assert(strips_run && tex0==(title::strip_tex0|bp) && texflushes==palette+1);
    ++palette;
}
void download(std::uint8_t*,unsigned,unsigned){std::abort();}
bool download_async(std::uint8_t*,unsigned,unsigned,unsigned){std::abort();}
std::span<const std::uint8_t> native_capture_page(unsigned,unsigned){std::abort();}
void reset_title(){std::abort();}
void reset_downloads(bool){std::abort();}
void draw_fmv(const State &,const Vertex (&)[2],std::shared_ptr<const at1::hd::Image>){std::abort();}
// The separate new-game RGB24-band route is outside this title witness.
bool draw_authored_rgb24_band(const State &,const Vertex *,std::span<const std::uint8_t>,bool){std::abort();}
}

int main(int argc,char **argv) {
    assert(argc==2);
    std::ifstream elf(argv[1],std::ios::binary);
    for (auto addr:{0x94b2e0,0x94b300,0x94b530}) elf.read(reinterpret_cast<char*>(PS2_RAM+addr),16);
    assert(elf && elf.peek()==EOF);
    st32(0x58e058,base); st32(0x58e05c,bp); st32(0xadec20,0x13000000); st64(0xadec40,tex);
    st32(gp-32408,bank0); st32(gp-32404,bank1);
    // Translated 0x10694C uses the DMAC aliases for the actual packet bytes.
    st32(gp-32400,bank0); st32(gp-32396,bank1);
#include "title_desc.inc"
    for (unsigned i=0;i<title::strips;++i) {
        st32(0xc3ee40+i*96+40,source_depth(i,false));
        st32(0xc3ee40+i*96+72,source_depth(i,true));
    }
    const auto inherited=[] {
        g_state.st = 0x400000003fc00000ull;
        g_state.fog = std::uint64_t{91} << 56;
    };
    const auto final_latch=[](unsigned strip) {
        assert(!gif::busy(3) && !g_state.count && g_state.prim==0x156 && g_state.q==1.0f);
        assert(g_state.uv==(10248u|(520ull<<16)));
        assert(g_state.queue[0].z==source_depth(strip,false));
        assert(g_state.queue[1].z==source_depth(strip,true));
        for (unsigned i=0;i<2;++i)
            assert(g_state.queue[i].q==1.0f && g_state.queue[i].s==1.5f && g_state.queue[i].t==2.0f && g_state.queue[i].f==91);
    };
    for (unsigned i=0;i<title::rgb_bytes;++i) { PS2_RAM[back+i]=i/768; PS2_RAM[front+i]=i/768+91; }
    const auto build=[](unsigned dst,unsigned src,unsigned height,unsigned y,unsigned dest) {
        Cpu c{}; c.budget=1000000; set32(c.r[29],sp); set32(c.r[31],returned);
        set32(c.r[4],dst); set32(c.r[5],src); set32(c.r[6],768); set32(c.r[8],y);
        set32(c.r[9],640); set32(c.r[10],height); set32(c.r[11],dest);
        gen::unit_000D(c,106,0); assert(c.pc==returned && c.r[29].w[0]==sp);
    };
    for (unsigned i=0;i<14;++i) {
        build(old_chain+i*step,back+i*640*32*3,32,0,bp);
        build(new_chain+i*step,front+i*640*32*3,32,0,bp);
    }
    build(base,front,448,0,0); build(base+0x1a500,front,448,448,0);
    for (unsigned trial=0;trial<18;++trial) {
        const bool two=trial==0 || trial==3 || trial==4 || trial==5 || trial==10 || trial==11 || trial==13;
        const bool direct=trial==2 || trial==6 || trial==8;
        const bool foreign=trial==5;
        mutation=trial==3 ? 1 : trial==4 ? 2 : trial==7 ? 3 : trial==9 ? 4 :
                 (trial==10 || trial==11) ? trial-5 : trial==16 ? 10 : trial==17 ? 11 : 0;
        const bool refuse=(mutation && mutation!=5 && mutation!=11) || foreign || trial==8 || trial==13;
        game_dma=authored=ordinary=uploads=commits=whole=accepted_id=0;
        gif::render_reset(); g_state=State{}; g_state.prmodecont=1; inherited();
        st32(packet,bank0); st32(packet+4,bank0); st32(packet+48,0); st32(packet+64,0);
        st32(packet+32,trial!=2); st32(globals+8,two ? 64 : 128); st32(globals+16,direct ? 0x808080 : 0x604020);
        st64(sp+16,foreign ? 0x2d34f4 : 0x2d34f0); st64(sp+48,0x2d3520);
        // Mutate an original direct TRXPOS word while preserving source identity.
        if (trial==8) st64(base+0x1a500+6*16,447ull<<48);
        if (trial==12) {
            // The native plan must follow the original REF chain, not a
            // coincidentally correct pair of image buffer offsets.
            for (unsigned i=0;i<14;++i) build(new_chain+i*step,back+i*640*32*3,32,0,bp);
        }
        if (trial==13) {
            // Keep first-strip GIF valid; changing a REF in a later strip
            // must prevent replacing the full image with a contiguous span.
            for (unsigned i=0;i<14;++i) build(new_chain+i*step,front+i*640*32*3,32,0,bp);
            const unsigned addr=new_chain+13*step+9*16;
            const auto tag=ld64(addr);
            assert((tag&0xffffffffu)==0x30000030u);
            st64(addr,tag+(768ull<<32));
        }
        if (trial>=14) {
            // Advance the original accumulator to 0x80 rather than seed
            // the fully opaque branch directly. No new motion/state logic
            // belongs to the native renderer.
            for (unsigned i=0;i<14;++i) build(new_chain+i*step,front+i*640*32*3,32,0,bp);
            st32(globals+8,trial==14 ? 124 : 128);
            st32(globals+12,4); // original title fade step
        }
        Cpu c{}; c.budget=1000000; set32(c.r[29],sp); set32(c.r[31],returned);
        set32(c.r[28],gp); set32(c.r[4],packet);
        gen::unit_000D(c,47,0);
        assert(c.pc==returned && c.r[29].w[0]==sp && !g_title_capture.id && !accepted_id);
        std::fprintf(stderr,"trial=%u dma=%u authored=%u retail_upload=%u retail_draw=%u native=%u ack=%u\n",
                     trial,game_dma,authored,uploads,ordinary,whole,commits);
        const unsigned layers=two ? 2 : 1;
        assert(commits==unsigned(!refuse) && whole==(refuse ? 0 : layers));
        assert(authored==(direct ? 0 : refuse ? 14*layers : layers));
        assert(game_dma==(direct ? 1 : refuse ? 14*layers : layers));
        assert(uploads==(refuse ? direct ? 1120 : 14*80*layers : 0));
        assert(ordinary==(refuse && !direct ? 14*layers : 0));
        if (!direct) final_latch(refuse ? title::strips-1 : 0);
        if (!refuse && !direct) {
            assert(whole_rgba[0]==(two ? 0x80808080u : 0x80604020u));
            if (two) assert(whole_rgba[1]==0x40604020u);
        }
        if (trial>=14) {
            assert(ld32(globals+8)==128);
            assert(ld32(globals+12)==(trial==14 ? 4u : 0u));
        }
    }
    std::puts("PASS authenticated AOT -> exact authored PATH3 -> GS ACK; one/two/direct, mutated packet and foreign caller fallback");

    strips_run=true;
    for (unsigned trial=0; trial<20; ++trial) {
        const bool page140=trial==1 || trial==9;
        const bool native_scratch=trial>=8;
        const unsigned src=page140 ? back : front;
        gpu::upload_authored_rgb24_scratch=native_scratch ? gpu::replace_shared_scratch : nullptr;
        scratch_calls=scratch_commits=0;
        scratch_source=src;
        scratch_refusal=trial==9 ? 7 : 0;
        prove_compact_upload=trial==5 || trial>=8;
        compact_vu=trial>=11;
        changed_image=trial==16;
        wrong_strip=trial==17;
        wrong_owner=trial==18;
        compact_masked=trial==12;
        compact_full=trial==13;
        compact_alias=trial==14;
        compact_posts=compact_bands=typed_stages=compact_irqs=sdk_waits=sdk_reads=texflushes=0;
        typed_commit=false;
        dmac::reset();
        dmac::write(0x1000e000,1);
        dmac::write(0x1000a000,0x70000001u);
        st32(0xae0000 - 6544 + 816,0x1000a000);
        gif::reset_scan();
        for (unsigned i=0;i<14;++i) build(new_chain+i*step,src+i*640*32*3,32,0,bp);
        mutation=trial==4 || trial==10 ? 7 : trial==5 ? 8 : trial==7 ? 9 :
                 trial==15 ? 12 : trial==19 ? 13 : 0;
        game_dma=authored=ordinary=uploads=commits=whole=accepted_id=palette=0;
        gif::render_reset(); g_state=State{}; g_state.prmodecont=g_state.colclamp=1; g_state.texa=128; inherited();
        auto &env=g_state.ctx[0];
        env.frame=(page140 ? 140 : 0)|(10ull<<16)|(1ull<<24);
        env.alpha=0x44; env.xyoffset=(1728ull<<4)|(std::uint64_t(1824+(trial==2 ? 31 : trial==3 ? 415 : 7))<<36);
        env.scissor=(639ull<<16)|(447ull<<48); env.zbuf=1ull<<32;
        st64(0xadec40,title::strip_tex0|bp);
        st32(packet,bank0); st32(packet+4,bank0); st32(packet+48,0); st32(packet+64,0);
        st32(globals+8,128); st32(globals+12,0); st32(globals+16,0x604020);
        st64(sp+16,page140 ? 0x19ab04 : 0x18b950); st64(sp+48,0);
        expected_rgb=ld8(src);
        if (trial==6) { // late REF mismatch: entire source chain must qualify before arming
            const unsigned addr=new_chain+13*step+9*16;
            st64(addr,ld64(addr)+(768ull<<32));
        }
        Cpu c{}; c.budget=1000000; set32(c.r[29],sp); set32(c.r[31],returned);
        set32(c.r[28],gp); set32(c.r[4],packet);
        gen::unit_000D(c,47,0);
        assert(!g_title_capture.id && !accepted_id && !g_title_skip_uploads);
        const unsigned posted=trial==5 ? 7 : 14;
        const unsigned kicked=posted-unsigned(trial==7);
        assert((trial==5 ? (c.pc==(0x134838|kUnwind)) : (c.pc==returned && c.r[29].w[0]==sp)));
        const bool admitted=trial<2 || trial==8 || trial==9 || (trial>=11 && trial<15) || trial==17 || trial==18;
        const unsigned replaced=admitted && native_scratch ? (trial==9 ? 13u : 14u) : 0u;
        assert(scratch_commits==replaced && scratch_calls==(replaced ? 14u : 0u));
        assert(compact_posts==(prove_compact_upload && !compact_full && !compact_alias ? posted : 0u));
        assert(compact_bands==(prove_compact_upload && !compact_masked && !compact_full && !compact_alias ? posted : 0u));
        assert(!prove_compact_upload || (sdk_waits==posted*2 && sdk_reads==posted*5));
        const unsigned expected_stages=trial==19 ? 7 :
            changed_image || wrong_strip || wrong_owner ? changed_strip : compact_bands;
        assert(typed_stages==expected_stages);
        assert(typed_commit==(trial==8 || trial==9 || trial==11));
        assert(texflushes==palette && texflushes==kicked);
        if (prove_compact_upload) {
            const auto bytes=std::span<const std::uint8_t>(PS2_RAM+src,title::CompactBandDma::byte_count);
            auto change=PS2_RAM[src+12];
            auto snapshot=std::vector<std::uint8_t>(bytes.begin(),bytes.end());
            PS2_RAM[src+12]^=1u;
            assert(!title::CompactBandDma::inspect({PS2_RAM,kRamSize},new_chain,src,bp,snapshot));
            PS2_RAM[src+12]=change;
            assert(!title::CompactBandDma::inspect({PS2_RAM,kRamSize},new_chain+16,src,bp,snapshot));
            assert(!title::CompactBandDma::inspect({PS2_RAM,kRamSize},new_chain,src,bp+32,snapshot));
        }
        assert(game_dma==posted && uploads==80*(posted-replaced) && authored==posted && palette==kicked);
        assert(commits==unsigned(admitted) && whole==commits && ordinary==(admitted ? 0 : kicked));
        if (replaced) {
            assert(g_state.bitbltbuf==((1ull<<56)|(10ull<<48)|(std::uint64_t(bp)<<32)));
            assert(g_state.trxreg==(16ull|(16ull<<32)) && g_state.trxdir==0);
            assert(g_state.trxpos==((16ull<<48)|(624ull<<32)) && g_transfer.active && !g_carried);
        }
        if (prove_compact_upload)
            std::printf("carrier trial=%u EE=%u render=%u irq=%u mask=%u ring_full=%u alias=%u sdk_waits=%u sdk_reads=%u\n",
                trial,compact_posts,compact_bands,compact_irqs,compact_masked,compact_full,compact_alias,sdk_waits,sdk_reads);
        if (prove_compact_upload)
            std::printf("renderer trial=%u typed-stages=%u direct=%u texflush=%u\n",trial,typed_stages,typed_commit,texflushes);
        final_latch(kicked-1);
        std::printf("CT24 trial=%u source-first=%u authored=%u images=%u scratch=%u cld=%u raster=%u/%u\n",
                    trial,expected_rgb,authored,uploads,scratch_commits,palette,ordinary,whole);
    }
    std::puts("PASS shared retail CT24 AOT producer: two payloads, both banks, CLUT alias, PATH1, unwind, late REF, incomplete GIF");
}
