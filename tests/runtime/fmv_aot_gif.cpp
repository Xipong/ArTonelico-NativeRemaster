// Original pinned AOT authors both IMAGE and sprite streams. Control, DMA
// delivery timing and selected inherited GS state are supplied by this fixture.
// The admitted native draw and compatibility transfers execute through production owners.
#include "gs/gs.cpp"
#include "dmac.hpp"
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
constexpr unsigned loop_base=0x1e10000, stack_object=loop_base+208, decoded=0x1400000;
unsigned object=stack_object, source_record;
constexpr unsigned bank0=0x70000000, bank1=0x70002000, tbp=0x3000, upload_chain=0x1600000;
static_assert(decoded+image_bytes <= upload_chain);
constexpr unsigned ox=1728*16, oy=1824*16;
constexpr unsigned material6=0x00ae0000-5408+6*320;
constexpr unsigned builder=0x00ae0000-5696, tex_handle=0x13000000;
constexpr unsigned returned=0x14cec0, draw_flush=0x1069cc;
enum Trial { good, repeat, foreign, depth, path1, path2, external_present, alpha, texture, payload,
             late_ad, missing, overflow, backend, new_content, opening, opening_wrong_name,
             roll, roll_linear, roll_payload, roll_masked, roll_full, roll_ref_alias, roll_tail, roll_vblank, other_record,
             opening_scratch_clut, loop_first, loop_restart, loop_wrong_object, loop_wrong_options,
             vm_inactive, vm_wrong_record, vm_wrong_object, vm_wrong_poll, vm_blocking_decoy, vm_owner_revoked,
             loop_owner_changed };
Trial trial;
bool real_roll_sdk, original_playback;
bool tim2_sdk_test{},tim2_masked{},tim2_mid_mask{};
unsigned tim2_source{},tim2_render{},tim2_raw{};
std::array<unsigned,4> tim2_str_qwc{};
std::array<unsigned,4> tim2_str_madr{};
std::vector<std::uint8_t> tim2_upload;
State tim2_state{};
unsigned roll_ee, roll_render, roll_irq, roll_waits, roll_reads;
constexpr unsigned gif_dma=0x1000a000u;
Geometry shape{1};
std::filesystem::path subtitle_witnesses, subtitle_sfd;
unsigned source_picture_number = subtitles::no_picture;
bool subtitle_source_wrong{}, subtitle_selected{};
std::size_t subtitle_bytes{};
std::uint32_t subtitle_size{};
bool subtitle_boot{};
unsigned subtitle_record=97;
bool subtitle_batch{};
constexpr std::array<unsigned,4> subtitle_edges{28,29,106,107};
std::vector<std::uint8_t> original_rgb;
bool terminal_only() {
    return (source_record==35 || source_record==avan_record) &&
        (trial==roll || trial==roll_masked) && !original_playback;
}
bool opening_clut() {
    return trial==opening || trial==opening_wrong_name || trial==roll || trial==roll_masked || trial==opening_scratch_clut;
}
std::uint64_t scratch_tex0() {
    return tbp|(1ull<<14)|(6ull<<26)|(std::uint64_t(shape.scale==2?8:9)<<30)|(1ull<<34)
        |(std::uint64_t(opening_clut())<<61)|(std::uint64_t(trial==opening_scratch_clut ? tbp : 0)<<37);
}
std::shared_ptr<const at1::hd::Image> first_image;
unsigned sent, submitted, uploads, strips, kicks, texflushes, cluts, cleanup, whole_draws, overlays, presents, syncs, commits;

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
void stub_vm_draw_setup(Cpu &c,unsigned expected) {
    assert(c.r[31].w[0]==expected && c.r[4].w[0]==builder);
    c.pc=expected; // inherited GS state is controlled by the fixture
}

void ad(const std::initializer_list<std::pair<std::uint64_t,std::uint64_t>> &regs, unsigned path=3) {
    std::array<Reg128,16> q{};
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
void unit_0013(Cpu &,unsigned,unsigned);
void unit_0099(Cpu &c,unsigned entry,unsigned) {
    assert(entry==288 && c.r[31].w[0]==0x14ce30 && c.r[4].w[0]==ld32(object+48));
    set32(c.r[2],2); // ready; the decoded payload was already supplied by the fixture
    c.pc=c.r[31].w[0];
}
void unit_0098(Cpu &,unsigned,unsigned){std::abort();}
void unit_009A(Cpu &,unsigned,unsigned){std::abort();}
void unit_00A8(Cpu &c,unsigned entry,unsigned) {
    assert(entry==34 && c.r[31].w[0]==0x14ce90);
    c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &,unsigned,unsigned);
void unit_0090(Cpu &,unsigned,unsigned);
void unit_0091(Cpu &,unsigned,unsigned) {std::abort();}
void real_roll_call(Cpu &c,unsigned entry,unsigned depth) {
#include "fmv_sdk_call.inc"
}
void real_roll_dma(Cpu &c,unsigned entry,unsigned depth) {
#include "fmv_sdk_dma.inc"
}
#include "tim2_sdk_boundary.inc"
void unit_000D(Cpu &c,unsigned entry,unsigned depth) {
    assert(entry==131 && c.r[31].w[0]==0x14d51c);
    if (real_roll_sdk) {
        ++submitted;
        real_roll_call(c,entry,depth);
        return;
    }
    upload(c.r[4].w[0]);
    c.pc=c.r[31].w[0];
}
void unit_0020(Cpu &c,unsigned entry,unsigned) {
    assert(c.r[4].w[0]==loop_base);
    if(entry==211) st16(c.r[4].w[0]+20,tbp);
    else if(entry==216) ++cleanup;
    else assert(entry==210);
    c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned entry,unsigned depth) {
    if (tim2_sdk_test && entry==158) {
        tim2_sdk(c,entry,depth);
        return;
    }
    if (real_roll_sdk && entry==236) {
        const auto tadr=c.r[5].w[0];
        auto &tag=fast<Reg128>(source::physical(tadr)+144)->d[0];
        const auto original_tag=tag;
        if (trial==roll_ref_alias && sent==2) tag^=std::uint64_t(kRamSize)<<32;
        const bool pixel=(trial==roll_payload || trial==payload) && sent+1==shape.strips();
        auto &last=PS2_RAM[decoded+(sent+1)*shape.strip_size()-1];
        if (pixel) last^=4;
        const auto ref=std::uint32_t(tag>>32);
        const auto irq=roll_irq;
        real_roll_dma(c,entry,depth);
        assert(roll_irq==irq+1 && dmac::read(gif_dma)==5 && !dmac::read(gif_dma+0x20) &&
            dmac::read(gif_dma+0x10)==ref+shape.strip_size() &&
            dmac::read(gif_dma+0x30)==tadr+MovieColumnDma::extent);
        assert(g_shadow.buf==MovieColumnDma::buf(tbp) && g_shadow.reg==MovieColumnDma::reg(source_record) &&
               !g_shadow.pos && !g_shadow.offset);
        tag=original_tag;
        if (pixel) last^=4;
        if (trial==roll_masked && !original_playback && sent) {
            queue::role()=queue::Role::Vu;
            gif::set_path3_masked(false);
            gif::vif1_idle();
            queue::role()=queue::Role::Emulation;
        }
        return;
    }
    if (real_roll_sdk && (entry==219 || entry==227 || entry==253)) {
        if (entry==253) {
            ++roll_waits;
            if (c.r[31].w[0]==0x14d58c) ++syncs;
        }
        real_roll_dma(c,entry,depth);
        return;
    }
    if(entry==239) {
        assert(c.r[31].w[0]==draw_flush && c.r[6].w[0]==9 && submitted==sent+1);
        const auto addr=c.r[5].w[0];
        assert(addr==(sent&1?bank1:bank0));
        auto *bytes=fast<std::uint8_t>(addr);
        assert(bytes);
        if (trial==roll_tail && sent+1==shape.strips()) bytes[16]=1;
        if (trial==roll_vblank && sent==6) {
            assert(!stage_fmv_gif({queue::kVblank,0,0,0},nullptr));
            assert(uploads==7 && kicks==6);
        }
        if(sent==39) {
            if (trial==path1 || trial==path2) overlay(trial==path1?1:2);
            if (trial==external_present) dispatch({queue::kPresent,0,0,0},nullptr);
            if (trial==alpha) bytes[3*16+12]=64;
            if (trial==texture) bytes[4*16+4]^=4;
            if (trial==late_ad) { bytes[16]=0x48; bytes[24]=0x42; }
        }
        if (trial==roll_masked && !original_playback && !sent) {
            queue::role()=queue::Role::Vu;
            gif::transfer(3,bytes,9); // The original TEXFLUSH and sprite follow the held IMAGE.
            assert(!roll_render && !g_fmv_capture.used);
            gif::set_path3_masked(false);
            assert(roll_render==1 && !g_fmv_capture.used); // Only the IMAGE EOP passed.
            gif::set_path3_masked(true);
            gif::set_path3_masked(false);
            assert(g_fmv_capture.used==2); // The genuine TEXFLUSH EOP is next.
            gif::vif1_idle();
            assert(g_fmv_capture.used==draw_qwc);
            queue::role()=queue::Role::Emulation;
        } else if (sent!=39 || trial!=missing) for(unsigned q=0;q<9;++q) send(3,bytes+q*16,1);
        if (trial==vm_owner_revoked && !sent) st8(source::vm_movie,0);
        if (trial==loop_owner_changed && !sent) st32(source::current_record,98);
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
void watch_span(unsigned,unsigned,const char *) {}
void drain_vu_thread(){std::abort();}
std::uint64_t frames_run(){return 0;}
alignas(64) std::uint8_t g_vu0_code[4096],g_vu1_code[16384],g_vu0_mem[4096],g_vu1_mem[16384];
void breakpoint(Cpu &,std::uint32_t) {std::abort();}
std::uint8_t slow_ld8(unsigned) {std::abort();}
std::uint16_t slow_ld16(unsigned) {std::abort();}
std::uint8_t *aliased_ram(unsigned a) {
    auto *p=fast<std::uint8_t>(source::physical(a));
    assert((a>>28)==2 && p); return p;
}
std::uint32_t slow_ld32(unsigned a) {
    if ((real_roll_sdk || tim2_sdk_test) && (a==gif_dma || a==gif_dma+0x30)) {
        ++roll_reads;
        return dmac::read(a);
    }
    return load<std::uint32_t>(aliased_ram(a));
}
std::uint64_t slow_ld64(unsigned a) {return load<std::uint64_t>(aliased_ram(a));}
void slow_ld128(unsigned,Reg128&) {std::abort();}
void slow_st16(unsigned,std::uint16_t) {std::abort();}
void slow_st32(unsigned a,unsigned v) {
    if ((real_roll_sdk || tim2_sdk_test) && (a==gif_dma || a==gif_dma+0x10 || a==gif_dma+0x20 || a==gif_dma+0x30)) {
        if (tim2_sdk_test && a==gif_dma && v==0x101u) {
            assert(roll_irq<tim2_str_qwc.size());
            tim2_str_qwc[roll_irq]=dmac::read(gif_dma+0x20);
            tim2_str_madr[roll_irq]=dmac::read(gif_dma+0x10);
        }
        dmac::write(a,v);
    }
    else store(aliased_ram(a),v);
}
void slow_st64(unsigned a,std::uint64_t v) {store(aliased_ram(a),v);}
void slow_st128(unsigned a,const Reg128 &v) {store(aliased_ram(a),v);}
bool preempt(Cpu&) {std::abort();}
std::uint64_t now(){return 0;}
std::uint64_t scheduled_at(int){std::abort();}
void schedule(int,std::uint64_t,std::function<void()>){std::abort();}
std::uint64_t frame_count(){return 0;}
}
namespace ps2::os { FILE *open(const char *path,const char *mode){return std::fopen(path,mode);} }
namespace ps2::kernel { bool in_handler(){return false;} int current_thread(){return 0;} }
namespace ps2::hw {
void intc_raise(unsigned){std::abort();}
void dmac_raise(unsigned channel){
    assert(channel==2);
    ++roll_irq;
    if (tim2_mid_mask) {
        queue::role()=queue::Role::Vu;
        gif::set_path3_masked(bool(roll_irq&1u));
        queue::role()=queue::Role::Emulation;
    }
}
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
namespace ps2::vu {
void code_changed(int){std::abort();}
unsigned g_trace_vu1_pc; void trace_dump(const char*){std::abort();}
}
namespace ps2::gs::queue {
void Ring::post_with_trailer(Type,std::uint32_t,std::uint32_t,const void*,std::uint32_t,const void*,std::uint32_t,const void*,std::uint32_t) {
    std::abort(); // HSE observation is not armed in this fixture
}
bool active(){return true;}
bool vu_active(){return tim2_sdk_test || (real_roll_sdk && trial==roll_masked);}
Role &role(){static Role value=Role::Emulation; return value;}
Ring &outbox(){static Ring ring; return ring;}
Ring &vu(){return outbox();}
void wait(std::atomic<std::uint32_t>&,std::uint32_t){std::abort();}
void notify(std::atomic<std::uint32_t>&){} // the fixture dispatches synchronously
void Ring::publish(){std::abort();}
void Ring::post(Type type,std::uint32_t a,std::uint32_t b,const void *p,std::uint32_t n) {
    ps2::gs::queue::post(type,a,b,p,n);
}
bool Ring::post_split(Type type,std::uint32_t a,std::uint32_t b,const void *first,
                      std::uint32_t first_size,const void *second,std::uint32_t second_size) {
    std::vector<std::uint8_t> payload(std::size_t(first_size)+second_size);
    std::memcpy(payload.data(),first,first_size);
    std::memcpy(payload.data()+first_size,second,second_size);
    ps2::gs::queue::post(type,a,b,payload.data(),static_cast<std::uint32_t>(payload.size()));
    return true;
}
bool Ring::try_post(Type,std::uint32_t,std::uint32_t,const void *,std::uint32_t) noexcept {
    std::abort(); // no CT24 title upload is expected in this fixture
}
bool Ring::try_post_split(Type type,std::uint32_t a,std::uint32_t b,const void *header,
                          std::uint32_t head,const void *pixels,std::uint32_t count) noexcept {
    assert(head==sizeof(MovieColumnDma::Source) && count==shape.strip_size());
    alignas(16) std::array<std::uint8_t,16+strip_bytes> owned;
    std::memcpy(owned.data(),header,head);
    std::memcpy(owned.data()+head,pixels,count);
    const auto *p=owned.data();
    const auto n=head+count;
    assert(type==kScratchUpload && a==3 && b==movie_upload && real_roll_sdk && !original_playback);
    if (trial==roll_full) return false;
    ++roll_ee;
    if (vu_active()) {
        role()=Role::Vu;
        gif::set_path3_masked(true);
        const auto before=roll_render;
        gif::transfer_title_upload_queued(static_cast<const std::uint8_t *>(p),n,b);
        assert(roll_render==before);
        role()=Role::Emulation;
    } else ps2::gs::queue::post(type,a,b,p,n);
    return true;
}
void post(Type type,std::uint32_t arg0,std::uint32_t arg1,const void *data,std::uint32_t bytes) {
    if (tim2_sdk_test && type==kGif && role()==Role::Vu) ++tim2_raw;
    if (tim2_sdk_test && type==kScratchUpload) {
        assert(arg0==3 && (arg1==tim2_setup || arg1==tim2_pixels));
        const auto *p=static_cast<const std::uint8_t *>(data);
        if (role()==Role::Emulation) {
            ++tim2_source;
            role()=Role::Vu;
            gif::transfer_title_upload_queued(p,bytes,arg1);
            role()=Role::Emulation;
        } else {
            ++tim2_render;
            render_scratch_upload({type,bytes,arg0,arg1},p);
        }
        return;
    }
    if (type==kScratchUpload) {
        assert(arg1==movie_upload && bytes==sizeof(MovieColumnDma::Source)+shape.strip_size());
        ++roll_render;
        render_scratch_upload({type,bytes,arg0,arg1},static_cast<const std::uint8_t *>(data));
        return;
    }
    if (type==kGif) {
        assert(bytes==arg1*16);
        const auto *p=static_cast<const std::uint8_t *>(data);
        if (vu_active() && role()==Role::Emulation) {
            role()=Role::Vu;
            gif::transfer_queued(arg0,p,arg1,bytes);
            role()=Role::Emulation;
        } else ::dispatch({type,bytes,arg0,arg1},p);
        return;
    }
    assert(type==kNativeUi && !arg0 && !arg1 && bytes==sizeof(std::uintptr_t));
    std::uintptr_t ptr{};
    std::memcpy(&ptr,data,bytes);
    auto &req=*reinterpret_cast<NativeUiRequest *>(ptr);
    assert(!stage_fmv_gif({type,bytes,arg0,arg1},static_cast<const std::uint8_t *>(data)));
    if (req.movie_op==FmvOp::begin) assert(!sent && !uploads && !kicks);
    else {
        assert(req.movie_op==FmvOp::finish && syncs==1 && sent==shape.strips() && submitted==sent);
        const auto expected_picture=trial==loop_restart ? 0u : 31u;
        assert(req.movie_frame && req.movie_frame->object==object && req.movie_frame->picture==expected_picture && req.movie_frame->tbp==tbp);
        if (g_fmv_capture.id) {
            if (real_roll_sdk && (trial==roll || trial==roll_payload || trial==roll_tail || trial==opening_scratch_clut))
                assert(g_movie_columns.used==shape.strips() && g_fmv_capture.used==shape.strips()*draw_qwc);
            assert(!kicks && !uploads && !texflushes);
            if (trial==repeat) {
                // Different transport chunks, identical authenticated source:
                // the normal fixture splits each strip draw after every qword.
                g_fmv_capture.messages = 1;
                g_fmv_capture.lengths[0] = g_fmv_capture.used;
            }
        }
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
bool draw_authored_rgb24_band(const State &,const Vertex *,std::span<const std::uint8_t>,bool){ std::abort(); }
std::span<const std::uint8_t> native_capture_page(unsigned,unsigned){ std::abort(); }
void draw(const State &s,const Vertex *v,int count) {
    if(s.prim==6) {assert((trial==path1 || trial==path2) && kicks==39); ++overlays; return;}
    const auto i=kicks++;
    assert(cluts==(opening_clut() ? i+1 : 0));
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
bool can_draw_fmv(){return !original_playback && (trial!=backend || sent<40);}
void draw_fmv(const State &whole,const Vertex (&v)[2],std::shared_ptr<const at1::hd::Image> image,
              bool native_presentation) {
    if (source_record==avan_record && !subtitle_batch) assert(!native_presentation);
    ++whole_draws;
    assert(texflushes==1 && uploads==unsigned(!terminal_only()) && cluts==unsigned(opening_clut()) && !strips && !kicks);
    const auto w=shape.decoded_width(), h=shape.decoded_height();
    assert(whole.ctx[0].alpha==0x44 && (whole.ctx[0].tex0>>26&15u)==(shape.scale==2?9:10));
    if (trial==roll) assert(whole.ctx[0].zbuf==0x0a000118u && whole.ctx[0].test==0x30000);
    assert(v[1].x==ox+width*16 && v[1].u==w*16+shape.phase());
    assert(image && image->width==w && image->height==h && image->blocks.size()==w*h);
    if (!original_rgb.empty()) {
        unsigned changes=0;
        auto actual=original_rgb;
        for (unsigned i=0; i<w*h; ++i) {
            const auto pixel=image->blocks[i];
            assert((pixel>>24)==128);
            for (unsigned c=0; c<3; ++c) {
                const auto v=std::uint8_t(pixel>>(c*8));
                changes += v!=original_rgb[3*i+c];
                actual[3*i+c]=v;
            }
        }
        if (!subtitle_batch) {
            const bool active=subtitle_selected && (source_picture_number==29 || source_picture_number==106);
            assert(active ? changes>100 && changes<20000 : changes==0);
        } else {
            const auto *movie=subtitle_source().bound(subtitle_record);
            assert(movie);
            std::vector<std::uint8_t> allowed(w*h);
            bool active=false;
            unsigned opacity=0;
            for (const auto &p:movie->patches) if (p.first<=source_picture_number && source_picture_number<p.end && p.opacity[source_picture_number-p.first]) {
                active=true;
                opacity=std::max(opacity,unsigned(p.opacity[source_picture_number-p.first]));
                for (unsigned y=0;y<p.h;++y) for (unsigned x=0;x<p.w;++x) {
                    const auto i=(y*p.w+x)*2;
                    if (p.la[i] || p.la[i+1]) allowed[(p.y+y)*w+p.x+x]=1;
                    if (20<=subtitle_record && subtitle_record<=24 && p.la[i+1]) {
                        for (unsigned yy=y-(y>0); yy<=std::min(y+1,p.h-1); ++yy)
                            for (unsigned xx=x-(x>0); xx<=std::min(x+1,p.w-1); ++xx)
                                allowed[(p.y+yy)*w+p.x+xx]=1;
                    }
                }
            }
            for (unsigned i=0;i<allowed.size();++i) if (!allowed[i])
                assert(!std::memcmp(actual.data()+i*3,original_rgb.data()+i*3,3));
            std::fprintf(stderr,"composed record=%u picture=%u opacity=%u RGB bytes changed=%u\n",subtitle_record,source_picture_number,opacity,changes);
            assert(active ? changes<=w*h/3 && (opacity<=2 || changes>0) : changes==0);
        }
        if (subtitle_selected) {
            std::ofstream out(subtitle_witnesses/("native-"+std::to_string(source_picture_number)+".rgb"),std::ios::binary);
            assert(out.write(reinterpret_cast<const char *>(actual.data()),actual.size()));
        }
        std::printf("subtitle picture=%u bytes changed=%u\n",source_picture_number,changes);
    }
    if(trial==good || trial==loop_first) first_image=image;
    if(trial==repeat || trial==loop_restart) assert(image==first_image);
    if(trial==new_content) assert(image!=first_image && image->blocks.back()==0x81000027u);
}
void image_begin(const State &s) {
    if (tim2_sdk_test) { tim2_state=s; return; }
    assert((s.trxdir&3)==0 && s.trxreg==(strip_width|(std::uint64_t(shape.decoded_height())<<32)));
}
void image_data(const std::uint8_t *data,std::size_t bytes) {
    if (tim2_sdk_test) { tim2_upload.insert(tim2_upload.end(),data,data+bytes); return; }
    assert(bytes==shape.strip_size());
    const auto column=terminal_only() ? texflushes : uploads;
    if (terminal_only()) assert(column+1==shape.strips());
    if (real_roll_sdk) {
        const auto *expected=PS2_RAM+decoded+column*shape.strip_size();
        const bool changed=(trial==roll_payload || trial==payload) && !original_playback && column+1==shape.strips();
        assert(!std::memcmp(data,expected,bytes-unsigned(changed)));
        if (changed) assert(data[bytes-1]==(expected[bytes-1]^4));
    }
    if (original_rgb.empty()) assert(load<std::uint32_t>(data)==(column|0x80000000u));
    else {
        const auto i = column*strip_width*3;
        assert(load<std::uint32_t>(data)==(0x80000000u|original_rgb[i]|(original_rgb[i+1]<<8)|(original_rgb[i+2]<<16)));
    }
    ++uploads;
}
void texflush() {
    if (real_roll_sdk) {
        assert(g_state.bitbltbuf==MovieColumnDma::buf(tbp) && g_state.trxreg==MovieColumnDma::reg(source_record) &&
            !g_state.trxpos && !g_state.trxdir && g_transfer.active && !g_transfer.x && !g_transfer.y &&
            !g_transfer.pending && !g_transfer.pending_bits && !g_carried);
    }
    const auto next=texflushes+1;
    assert(uploads==(terminal_only() ? unsigned(next==shape.strips()) : next));
    texflushes=next;
}
void flush(){}
void wait_idle(){}
void local_copy(const State &){std::abort();}
void load_clut(std::uint64_t tex0,std::uint64_t) {
    assert(opening_clut() && tex0==scratch_tex0() && g_state.count==0);
    assert(texflushes==cluts+1 && uploads==(terminal_only() ? unsigned(texflushes==shape.strips()) : texflushes));
    ++cluts;
}
void download(std::uint8_t*,unsigned,unsigned){std::abort();}
bool download_async(std::uint8_t*,unsigned,unsigned,unsigned){std::abort();}
void reset_title(){std::abort();}
void reset_downloads(bool){std::abort();}
}

namespace ps2::disc {
std::optional<Entry> find(const std::string &path) {
    if (subtitle_sfd.empty() || path!=retail_movie(subtitle_record)->path) return std::nullopt;
    return Entry{1,subtitle_size,false,1,1};
}
void read_native_file(const Entry &file,std::uint64_t offset,void *out,std::size_t size) {
    assert(subtitle_boot && offset==subtitle_bytes && size<=1u<<20 && size<=file.size-offset);
    std::ifstream f(subtitle_sfd,std::ios::binary);
    f.seekg(offset);
    assert(f.read(static_cast<char *>(out),size));
    if (subtitle_source_wrong && offset+size==file.size) static_cast<std::uint8_t *>(out)[size-1] ^= 1;
    subtitle_bytes += size;
}
}

namespace ps2 {
void dispatch(Cpu &,std::uint32_t,std::uint32_t) { std::abort(); }
}

static void check_tim2(const bool refused,const bool original) {
    tim2_sdk_test=true;
    roll_irq=roll_reads=tim2_source=tim2_render=tim2_raw=0;
    tim2_upload.clear();
    constexpr unsigned descriptor=0xadeae0+785*320;
    constexpr unsigned image=0x1400000,palette=image+32768;
    for (unsigned i=0;i<32768+1024;++i) PS2_RAM[image+i]=std::uint8_t((i*53u)^(i>>7));
    st16(descriptor+8,19);
    st16(descriptor+10,0);
    st16(descriptor+22,256);
    st16(descriptor+24,128);
    st16(descriptor+82,1);
    st32(descriptor+96,image);
    st32(descriptor+100,palette);
    const auto build=[&](unsigned packet,unsigned base,unsigned bw,unsigned psm,unsigned w,unsigned h) {
        Cpu c{};
        c.r[29].w[0]=0x1e20000;
        c.r[31].w[0]=0xf00d;
        c.r[4].w[0]=descriptor+packet;c.r[5].w[0]=base;c.r[6].w[0]=bw;c.r[7].w[0]=psm;
        c.r[10].w[0]=w;c.r[11].w[0]=h;c.budget=20000;
        gen::tim2_sdk(c,149u,0);
        assert(c.pc==0xf00d && c.r[2].w[0]==6 && c.r[29].w[0]==0x1e20000);
    };
    build(208,0x3100,1,PSMCT32,16,16);
    build(112,0x3000,4,PSMT8,256,128);
    if (refused) st64(descriptor+112+80,ld64(descriptor+112+80)|(1ull<<58));
    if (tim2_masked) {
        queue::role()=queue::Role::Vu;
        gif::set_path3_masked(true);
        queue::role()=queue::Role::Emulation;
    }
    const auto submit=[&](bool clut) {
        Cpu c{};
        c.r[29].w[0]=0x1e20000;c.r[16].w[0]=descriptor;c.budget=20000;
        (original ? gen::tim2_publish_stock : gen::tim2_publish)(c,clut,0);
        assert(c.pc==(clut?0x10a638u:0x10a700u) && c.r[29].w[0]==0x1e20000 && !c.r[2].w[0]);
        assert(!dmac::read(gif_dma+0x20) && dmac::read(gif_dma)==1u);
        const unsigned payload=clut?palette:image;
        assert(dmac::read(gif_dma+0x10)==payload+(clut?1024:32768));
        assert(g_shadow.buf==((std::uint64_t(clut?0x3100u:0x3000u)<<32)|
            (std::uint64_t(clut?1u:4u)<<48)|(std::uint64_t(clut?PSMCT32:PSMT8)<<56)));
        if (!tim2_masked) assert(tim2_state.bitbltbuf==g_shadow.buf && tim2_state.trxreg==g_shadow.reg &&
               tim2_state.trxpos==g_shadow.pos && !tim2_state.trxdir);
    };
    submit(true);
    if (!tim2_masked) assert(tim2_upload.size()==1024);
    submit(false);
    if (tim2_masked) {
        assert(tim2_upload.empty() && tim2_render==0);
        queue::role()=queue::Role::Vu;
        gif::set_path3_masked(false);
        gif::vif1_idle();
        queue::role()=queue::Role::Emulation;
    }
    assert(tim2_upload.size()==32768+1024 && !std::memcmp(tim2_upload.data(),PS2_RAM+palette,1024) &&
           !std::memcmp(tim2_upload.data()+1024,PS2_RAM+image,32768));
    assert((tim2_str_qwc==std::array<unsigned,4>{6,64,6,2048}));
    assert((tim2_str_madr==std::array<unsigned,4>{descriptor+208,palette,descriptor+112,image}));
    const unsigned expected=original ? 0u : refused ? 2u : 4u;
    assert(roll_irq==4 && roll_reads==4 && tim2_source==expected && tim2_render==expected);
    if (tim2_masked) assert(!tim2_raw);
    std::fprintf(stderr,"TIM2 deferred submit EE=%u render=%u raw=%u setup/data=6/64,6/2048 bytes=33792 IRQ=%u reads=%u\n",
                 tim2_source,tim2_render,tim2_raw,roll_irq,roll_reads);
}

static void check_tim2_manager(std::string_view mode) {
    using namespace at1_tim2_transfer;
    constexpr unsigned moyou_texture=63,battle_texture=785;
    constexpr unsigned moyou_descriptor=0xadeae0+320*moyou_texture,battle_descriptor=0xadeae0+320*battle_texture;
    constexpr unsigned moyou_image_qwc=1024,moyou_palette_qwc=2;
    constexpr unsigned moyou_path=0x94bc60,battle_path=0x951470;
    constexpr char moyou_name[]="res/TIM/status/MOYOU.tim",battle_name[]="res/TIM/battle/AT_BATTLE.tm2";
    tim2_sdk_test=true;
    roll_irq=roll_reads=tim2_source=tim2_render=tim2_raw=0;
    tim2_upload.clear();
    const bool moyou=mode.find("-moyou-")!=mode.npos, high=mode.find("-battle8h-")!=mode.npos;
    const auto d=moyou ? moyou_descriptor : battle_descriptor, asset=moyou ? 0x1800000u : 0x1810000u;
    constexpr unsigned image=0x1400000, palette=0x1410000, stack=0x1e20000;
    const auto clut_qwc=moyou ? moyou_palette_qwc : 64u, image_qwc=moyou ? moyou_image_qwc : 2048u;
    const auto clut_bytes=clut_qwc*16, image_size=image_qwc*16, clut_offset=moyou ? 20u : 64u+image_size;
    const auto clut_width=moyou ? 8u : 16u, clut_height=moyou ? 2u : 16u;
    const auto clut_block=moyou ? 0x2bc1u : high ? 0x2c2cu : 0x2bf8u;
    const auto image_block=moyou ? 0u : high ? 0x2100u : 0x33c0u;
    const auto clut_psm=moyou ? PSMCT16 : PSMCT32, image_psm=moyou ? PSMT4HL : high ? PSMT8H : PSMT8;
    const bool wrong_owner=mode.ends_with("-owner"), selected=mode.ends_with("-selector");
    const bool original=mode.ends_with("-control"), mixed=mode.find("-mixed-")!=mode.npos;
    if (moyou) assert(ld32(asset)==0x10 && ld32(asset+8)==44 && ld32(asset+52)==16396);
    else assert(ld32(asset)==0x324d4954u && ld32(asset+20)==1024 && ld32(asset+24)==32768);
    std::memcpy(PS2_RAM+d+40,PS2_RAM+(moyou ? moyou_path : battle_path),moyou ? sizeof moyou_name : sizeof battle_name);
    std::memcpy(PS2_RAM+image,PS2_RAM+asset+64,image_size);
    std::memcpy(PS2_RAM+palette,PS2_RAM+asset+clut_offset,clut_bytes);
    std::memcpy(PS2_RAM+palette+clut_bytes,PS2_RAM+palette,clut_bytes);
    st32(d,image_block);st32(d+4,clut_block);
    st16(d+8,image_psm);st16(d+10,clut_psm);st16(d+14,4);st16(d+16,1);
    st16(d+22,256);st16(d+24,128);st16(d+82,1);st16(d+304,selected);
    st32(d+96,image);st32(d+100,palette);
    const auto build=[&](bool clut,unsigned w,unsigned h) {
        Cpu c{};
        c.r[29].w[0]=stack;c.r[31].w[0]=0xf00d;c.budget=20000;
        c.r[4].w[0]=d+(clut ? 208 : 112);
        c.r[5].w[0]=clut ? clut_block : image_block;
        c.r[6].w[0]=clut ? 1 : 4;c.r[7].w[0]=clut ? clut_psm : image_psm;
        c.r[10].w[0]=w;c.r[11].w[0]=h;
        gen::tim2_sdk(c,149u,0);
        assert(c.pc==0xf00d && c.r[2].w[0]==6 && c.r[29].w[0]==stack);
    };
    build(false,256,128);
    build(true,clut_width,clut_height);
    const auto mask=[](bool value) {
        queue::role()=queue::Role::Vu;
        gif::set_path3_masked(value);
        if (!value) gif::vif1_idle();
        queue::role()=queue::Role::Emulation;
    };
    if (tim2_masked) mask(true);
    const auto submit=[&](bool clut) {
        Cpu c{};
        c.r[29].w[0]=stack;c.r[16].w[0]=d;c.budget=20000;
        c.r[clut ? 18 : 17].w[0]=moyou ? moyou_texture : battle_texture;
        c.r[14].w[0]=clut_bytes; // Original manager computes a complete bank stride before its submit slice.
        const auto caller=moyou ? (clut ? 0x1148e8u : 0x1148a0u) : (clut ? 0x115b38u : 0x115af0u);
        st32(stack+(clut ? 24u : 32u),wrong_owner ? 0u : caller);
        (mode.ends_with("-control") ? gen::tim2_publish_manager_stock : gen::tim2_publish_manager)(c,clut,0);
        assert(c.pc==(clut ? 0x10cf14u : 0x10cd58u) && c.r[29].w[0]==stack && !c.r[2].w[0]);
        assert(!dmac::read(gif_dma+0x20) && dmac::read(gif_dma)==1u);
        const unsigned payload=clut ? palette+clut_bytes*selected : image;
        assert(dmac::read(gif_dma+0x10)==payload+(clut ? clut_bytes : image_size));
        assert(g_shadow.buf==((std::uint64_t(clut ? clut_block : image_block)<<32) |
            (std::uint64_t(clut ? 1u : 4u)<<48) | (std::uint64_t(clut ? clut_psm : image_psm)<<56)));
        if (!tim2_masked) assert(tim2_state.bitbltbuf==g_shadow.buf && tim2_state.trxreg==g_shadow.reg &&
            tim2_state.trxpos==g_shadow.pos && !tim2_state.trxdir);
    };
    const auto raw=[](unsigned value) {
        std::array<Reg128,2> no_draw{};
        no_draw[0].d[0]=0x1000000000008001ull;no_draw[0].d[1]=0xe;
        no_draw[1].d[0]=value;no_draw[1].d[1]=0x42;
        queue::role()=queue::Role::Vu;
        gif::transfer(3,reinterpret_cast<const std::uint8_t *>(no_draw.data()),no_draw.size());
        queue::role()=queue::Role::Emulation;
    };
    if (mixed) raw(0x11);
    submit(false);
    assert(tim2_masked ? tim2_upload.empty() : tim2_upload.size()==image_size);
    if (mixed) raw(0x22);
    submit(true);
    if (mixed) raw(0x33);
    if (tim2_masked) {
        assert(tim2_upload.empty() && !tim2_render);
        // Held transfers own value copies while the original DMA is finished.
        PS2_RAM[image]^=0xff;
        PS2_RAM[palette]^=0xff;
        queue::role()=queue::Role::Vu;
        if (mixed) {
            gif::set_path3_masked(false);
            assert(g_state.ctx[0].alpha==0x11 && tim2_upload.empty());
            gif::set_path3_masked(true);
        }
        gif::set_path3_masked(false);
        assert(tim2_upload.size()==image_size && tim2_render==(original ? 0u : 2u));
        gif::set_path3_masked(true);
        gif::vif1_idle();
        assert(tim2_upload.size()==image_size);
        if (mixed) {
            gif::set_path3_masked(false);
            assert(g_state.ctx[0].alpha==0x22 && tim2_upload.size()==image_size);
            gif::set_path3_masked(true);
            gif::set_path3_masked(false);
            assert(g_state.ctx[0].alpha==0x22 && tim2_upload.size()==image_size+clut_bytes);
            gif::set_path3_masked(true);
        }
        queue::role()=queue::Role::Emulation;
        mask(false);
        if (mixed) assert(g_state.ctx[0].alpha==0x33);
    }
    assert(tim2_upload.size()==image_size+clut_bytes);
    assert(!std::memcmp(tim2_upload.data(),PS2_RAM+asset+64,image_size));
    assert(!std::memcmp(tim2_upload.data()+image_size,PS2_RAM+asset+clut_offset,clut_bytes));
    assert((tim2_str_qwc==std::array<unsigned,4>{6,image_qwc,6,clut_qwc}));
    assert((tim2_str_madr==std::array<unsigned,4>{d+112,image,d+208,palette+clut_bytes*selected}));
    const unsigned expected=original ? 0u : 4u;
    assert(roll_irq==4 && roll_reads==4 && tim2_source==expected && tim2_render==expected);
    if (tim2_masked) assert(tim2_raw==(mixed ? (original ? 5u : 3u) : 0u));
    std::fprintf(stderr,"%.*s EE=%u render=%u raw=%u setup/data=6/%u,6/%u bytes=%u IRQ=%u reads=%u\n",
                 int(mode.size()),mode.data(),tim2_source,tim2_render,tim2_raw,image_qwc,clut_qwc,
                 image_size+clut_bytes,roll_irq,roll_reads);
}

int main(int argc,char **argv) {
    assert(argc==3 || argc==5 || argc>7);
    const std::string_view mode=argv[2];
    assert(mode=="original" || mode=="player" || mode=="subtitles" || mode=="subtitle-wrong-sfd" || mode=="subtitle-no-manifest" || mode=="subtitle-composed" || mode.starts_with("tim2-sdk-"));
    if (argc>=5) {
        subtitle_witnesses=argv[3]; subtitle_sfd=argv[4];
        subtitle_size=std::filesystem::file_size(subtitle_sfd);
        subtitle_batch=mode=="subtitle-composed";
        subtitle_selected=mode=="subtitles" || subtitle_batch;
        subtitle_source_wrong=mode=="subtitle-wrong-sfd";
        if (subtitle_batch) subtitle_record=std::stoul(argv[5]);
        assert(!setenv("PS2_PLAYER_MANIFEST_OWNS_PACKS",mode=="subtitle-no-manifest" ? "0" : "1",1));
    } else {
        assert(!unsetenv("PS2_AT1_MOVIE_SUBTITLES") && !unsetenv("PS2_PLAYER_MANIFEST_OWNS_PACKS"));
    }
    original_playback=mode=="original";
    subtitle_boot=true;
    prepare_subtitle_source();
    subtitle_boot=false;
    const auto expected_source_bytes = argc>=5 && mode!="subtitle-no-manifest" ? subtitle_size : 0;
    assert(subtitle_bytes==expected_source_bytes);
    std::ifstream elf(argv[1],std::ios::binary);
    assert(elf);
    while (elf.peek()!=EOF) {
        std::array<std::uint32_t,2> header{};
        elf.read(reinterpret_cast<char*>(header.data()),sizeof header);
        assert(elf && header[0]<kRamSize && header[1] && header[1]<=64 && header[1]<=kRamSize-header[0]);
        elf.read(reinterpret_cast<char*>(PS2_RAM+header[0]),header[1]);
        assert(elf);
    }
    if (mode.starts_with("tim2-sdk-")) {
        tim2_mid_mask=mode.ends_with("-mid-mask");
        tim2_masked=!tim2_mid_mask && (mode.ends_with("-masked") || mode.find("-mixed-")!=mode.npos);
        if (mode.starts_with("tim2-sdk-manager-")) check_tim2_manager(mode);
        else check_tim2(mode=="tim2-sdk-refused",mode=="tim2-sdk-control");
        state::Writer saved;
        gif::state(saved);
        auto hash=0xcbf29ce484222325ull;
        for (const auto byte:saved.out) hash=(hash^byte)*0x100000001b3ull;
        std::printf("GIF state %016llx\n",static_cast<unsigned long long>(hash));
        return 0;
    }
    st32(gp-32408,bank0); st32(gp-32404,bank1);
    st32(gp-32400,bank0); st32(gp-32396,bank1);
    st32(material6,tex_handle);
    const auto check = [&](Trial run,unsigned record,bool valid) {
        trial=run;
        source_record=record;
        const bool vm=record==source::vm_record;
        const bool blocking_loop=record==97 || record==98;
        const auto compact_before=blocking_loop ? g_fmv_counts.loop_ct32[record-97] : 0;
        const bool fixed_object=vm && trial!=vm_wrong_object && trial!=vm_blocking_decoy;
        const bool vm_poll=vm && trial!=vm_wrong_poll && trial!=vm_blocking_decoy;
        const bool authentic_poll=fixed_object && vm_poll;
        object=fixed_object ? source::vm_object : stack_object;
        const auto ready_addr=object+56;
        st32(ready_addr,decoded);
        for(unsigned i=388;i<=400;i+=4) st32(object+i,128);
        for(unsigned i=0;i<40;++i) st32(object+228+i*4,upload_chain);
        shape={(20<=record && record<=24) || (85<=record && record<=92) ? 2u : 1u};
        real_roll_sdk=vm || blocking_loop || ((record==35 || record==avan_record ||
            (record>=85 && record<=91)) &&
            (trial==roll || trial==roll_masked || trial==roll_full ||
                            trial==roll_ref_alias || trial==roll_payload || trial==roll_tail || trial==roll_vblank ||
                            trial==opening_scratch_clut));
        roll_ee=roll_render=roll_irq=roll_waits=roll_reads=0;
        if (real_roll_sdk) {
            dmac::reset();
            dmac::write(0x1000e000u,1);
            dmac::write(gif_dma,0x70000001u);
            st32(0xae0000-5728,gif_dma);
            gif::reset_scan();
        }
        const auto w=shape.decoded_width(), h=shape.decoded_height();
        if (source_picture_number != subtitles::no_picture) {
            original_rgb.resize(w*h*3);
            std::ifstream rgb(subtitle_witnesses/ ("original-"+std::to_string(source_picture_number)+".rgb"),std::ios::binary);
            assert(rgb.read(reinterpret_cast<char *>(original_rgb.data()),original_rgb.size()));
        }
        for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x)
            st32(decoded+4*(x/strip_width*h*strip_width+y*strip_width+x%strip_width),
                 0x80000000u|(original_rgb.empty() ? x/strip_width :
                    unsigned(original_rgb[(y*w+x)*3])|(unsigned(original_rgb[(y*w+x)*3+1])<<8)|
                    (unsigned(original_rgb[(y*w+x)*3+2])<<16)));
        st32(ready_addr+12,w); st32(ready_addr+16,h); st16(0x00ae0000-5642,h);
        st32(gp-28688,w); // original descriptor reservation uses validated decoder width
        st32(object+412,shape.scale_bits()); st32(object+416,shape.scale_bits());
        sent=submitted=uploads=strips=kicks=texflushes=cluts=cleanup=whole_draws=overlays=presents=syncs=commits=0;
        if (trial==new_content) st32(decoded+image_bytes-4,0x81000027u);
        st32(builder,bank0); st32(builder+4,bank0); st32(builder+48,0); st32(builder+64,0);
        st32(source::current_record,vm && trial!=vm_blocking_decoy ? 35u : record);
        st8(source::vm_movie,vm && trial!=vm_inactive ? 1u : 0u);
        st16(source::vm_movie+4,trial==vm_wrong_record ? 85u : record);
        if (trial==opening_wrong_name) st32(source::movie_table+record*20,0x990f58u);
        const auto options_slot=source::movie_table+record*20+4;
        const auto options=ld32(options_slot);
        st32(object+200,trial==loop_restart ? 0u : 31u);
        st32(object+88,(record==35 || record==41 || record==102) ? 24000 : 30000);
        st32(object+112,source_picture_number==subtitles::no_picture ? 0xffffffffu : source_picture_number*1000u);
        st32(object+204,trial==loop_wrong_object ? 0u : (options>>16)&255u);
        st32(object+212,subtitle_batch && (options&0x100u) ? 1u : 0u);
        if (trial==loop_wrong_options) st32(options_slot,options|0x100u);
        st32(loop_base+192,vm_poll ? source::vm_poll_return : blocking_loop ? 0u : source::poll_return);
        const auto predecessor_q = (std::uint64_t{0x40000000} << 32) | 0x11223344;
        const auto predecessor_st = (std::uint64_t{0x40000000} << 32) | 0x3fc00000;
        const auto predecessor_fog = std::uint64_t{91} << 56;
        gif::render_reset();
        g_state=State{};
        ad({{1,0x1a},{(std::uint64_t(oy)<<32)|ox,0x18},{(447ull<<48)|(639ull<<16),0x40},
            {(10ull<<16)|(std::uint64_t(opening_clut())<<24),0x4c},
            {trial==depth ? 0ull : trial==roll ? 0x0a000118ull : (1ull<<32),0x4e},
            {0x44,0x42},{0x30000,0x47},{5,8},{1,0x46},{trial==roll_linear?0x60u:0u,0x14},
            {predecessor_q,0x01},{predecessor_st,0x02},{predecessor_fog,0x0a}});
        Cpu c{}; c.budget=300000; set32(c.r[28],gp);
        // Exercise the actual VM caller and poll for the real owner, with
        // the direct-leaf entry retained for mutated stack/object controls.
        const auto original_sp=authentic_poll ? stack_object+16u : blocking_loop ? stack_object : stack_object-32u;
        constexpr auto vm_return=0x1918a0u; // controlled stopping boundary
        set32(c.r[29],original_sp); set32(c.r[31],authentic_poll ? vm_return : returned);
        if (authentic_poll) {
            st32(object+216,2); st32(object+224,0); // decoder retains the ready data
            gen::vm_poll(c,0);
            assert(ld32(object+200)==32);
        } else if (blocking_loop) {
            st32(object+216,2); st32(object+224,0);
            set32(c.r[17],object);
            gen::blocking_poll(c,0);
            assert(ld32(object+200)==(trial==loop_restart ? 1u : 32u) &&
                   ld32(loop_base+192)==source::poll_return);
        } else {
            set32(c.r[5],object+56); set32(c.r[6],object);
            gen::unit_0013(c,166,0);
        }
        st32(options_slot,options);
        const auto resume=authentic_poll ? vm_return : blocking_loop ? source::poll_return : returned;
        assert(c.pc==resume && c.r[29].w[0]==original_sp && cleanup==1 && syncs==1 && !g_fmv_capture.id);
        const bool accepted=!original_playback && valid;
        const unsigned expected=shape.strips()-unsigned(trial==missing);
        assert(uploads==(terminal_only() ? 1u : shape.strips()) &&
            texflushes==expected-unsigned(trial==late_ad) && kicks==(accepted ? 0 : expected));
        assert(commits==unsigned(accepted) && whole_draws==unsigned(accepted) && strips==(accepted?0:expected));
        assert(cluts==(opening_clut() ? expected : 0));
        if (valid) {
            // Shared end-state contract for default and original playback,
            // including values inherited by a following primitive or save.
            assert(g_state.count==0 && !gif::busy(3));
            assert(g_state.prim==0x156 && g_state.rgbaq==0x3f80000080808080ull);
            assert(g_state.q==1.0f && g_state.st==predecessor_st && g_state.fog==predecessor_fog);
            assert(g_state.ctx[0].tex0==scratch_tex0());
            const auto phase=shape.phase();
            const auto &first=g_state.queue[0], &last=g_state.queue[1];
            assert(first.x==ox+(shape.strips()-1)*shape.strip_dx() && first.y==oy);
            assert(last.x==ox+width*16 && last.y==oy+height*16);
            assert(first.u==phase && first.v==phase);
            assert(last.u==strip_width*16+phase && last.v==shape.decoded_height()*16+phase);
            assert(g_state.uv==(last.u|(std::uint64_t(last.v)<<16)));
            for (unsigned i=0;i<2;++i) {
                const auto &vertex=g_state.queue[i];
                assert(vertex.z==0 && vertex.f==91 && vertex.q==1.0f && vertex.s==1.5f && vertex.t==2.f);
                assert(vertex.r==128 && vertex.g==128 && vertex.b==128 && vertex.a==128);
            }
        }
        assert(overlays==unsigned(trial==path1 || trial==path2) && presents==unsigned(trial==external_present));
        if (real_roll_sdk) {
            unsigned typed=shape.strips()-unsigned(trial==roll_ref_alias);
            if (vm && (!authentic_poll || trial==vm_inactive || trial==vm_wrong_record)) typed=0;
            if (blocking_loop && (trial==loop_wrong_object || trial==loop_wrong_options)) typed=0;
            if (trial==vm_owner_revoked || trial==loop_owner_changed) typed=1;
            if (original_playback || trial==roll_full) typed=0;
            assert(roll_ee==typed && roll_render==typed);
            if (blocking_loop)
                assert(g_fmv_counts.loop_ct32[record-97]==compact_before+unsigned(accepted && typed==shape.strips()));
            std::fprintf(stderr,"record=%u transfer EE=%u render=%u IRQ=%u SDK waits=%u reads=%u\n",
                record,roll_ee,roll_render,roll_irq,roll_waits,roll_reads);
            assert(roll_irq==shape.strips() && roll_waits==3*shape.strips()+2 &&
                roll_reads==6*shape.strips()+2);
        }
        std::fprintf(stderr,"record=%u trial=%u images=%u texflush=%u strips=%u whole=%u\n",record,unsigned(trial),uploads,texflushes,strips,whole_draws);
    };
    if (subtitle_batch) {
        for (int i=6;i<argc;++i) { source_picture_number=std::stoul(argv[i]); check(other_record,subtitle_record,true); }
        assert(subtitle_bytes==expected_source_bytes);
        std::puts("PASS composed cue boundaries and unchanged pixels outside source/target glyph masks");
        return 0;
    }
    if (argc==5) {
        for (unsigned n : subtitle_edges) { source_picture_number=n; check(other_record,97,true); }
        assert(subtitle_bytes==expected_source_bytes);
        std::puts("PASS Shurelia source-frame boundaries at 28/29/106/107; original GIF inputs retained");
        return 0;
    }
    for (auto run:{good,repeat,depth,path1,path2,external_present,alpha,texture,payload,late_ad,missing,overflow,backend,new_content})
        check(run,94,run==good || run==repeat || run==new_content);
    check(roll,35,true);
    check(roll_masked,35,true);
    check(roll_full,35,true);
    check(roll_ref_alias,35,true);
    check(roll_payload,35,false);
    check(roll_tail,35,false);
    check(roll_vblank,35,false);
    check(opening_scratch_clut,35,false);
    check(opening_wrong_name,35,false);
    check(roll,85,true);
    check(roll_masked,85,true);
    check(roll_full,85,true);
    check(roll_ref_alias,85,true);
    check(roll_tail,85,false);
    check(roll_vblank,85,false);
    check(roll_linear,85,false);
    check(roll_payload,85,false);
    for (unsigned record=86;record<=91;++record) check(roll,record,true);
    check(roll_ref_alias,86,true);
    for (unsigned record:{41u,95u,96u,101u}) check(other_record,record,true);
    check(roll,source::vm_record,true);
    check(roll_ref_alias,source::vm_record,true);
    check(roll_payload,source::vm_record,false);
    check(vm_blocking_decoy,source::vm_record,true);
    check(vm_owner_revoked,source::vm_record,true);
    for (unsigned record:{42u,72u}) {
        check(other_record,record,true);
        for (auto bad : {depth,payload,path2,loop_wrong_options}) check(bad,record,false);
    }
    check(roll_linear,92,false);
    for (auto bad : {vm_inactive,vm_wrong_record,vm_wrong_object,vm_wrong_poll}) check(bad,92,false);
    check(roll_payload,91,false);
    for (unsigned record:{97u,98u}) {
        check(loop_first,record,true);
        check(loop_restart,record,true);
        check(loop_wrong_object,record,false);
        check(loop_wrong_options,record,false);
        check(payload,record,false);
        check(path2,record,false);
    }
    check(loop_owner_changed,97,true);
    check(roll,97,true);
    for (unsigned record=20;record<=24;++record) check(foreign,record,false);
    check(roll,avan_record,true);
    check(roll_payload,avan_record,false);
    check(foreign,100,false);
    assert(g_fmv_counts.avan==unsigned(!original_playback));
    assert(g_fmv_counts.avan_ct32==unsigned(!original_playback));
    assert(g_fmv_counts.opening==(!original_playback ? 15u : 0u));
    assert(g_fmv_counts.ending==(!original_playback ? 5u : 0u));
    assert(g_fmv_counts.roll==(!original_playback ? 15u : 0u));
    assert(g_fmv_counts.roll_refused==(!original_playback ? 7u : 0u));
    assert(g_fmv_counts.roll_ct32.back()==unsigned(!original_playback));
    assert(g_fmv_counts.accepted==g_fmv_counts.opening+g_fmv_counts.ending+g_fmv_counts.roll);
    std::puts("PASS retail AOT IMAGE + draw -> ordered PATH3 -> production GIF/GS; whole frame, content reuse and late original fallback");
}
