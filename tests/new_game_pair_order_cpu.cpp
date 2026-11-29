// Pinned retail authoring and real DMA/GIF/GS queue. The SDK MMIO adapter
// below drives real DMAC; no synthetic concatenation grants authorization.
#include "gs/gs.cpp"
#include "dmac.hpp"
#include "ps2/generated.hpp"
#include <fstream>
#include <stdexcept>
#include <thread>

using namespace ps2;
namespace ng = ps2::gs::at1_new_game_transition;
namespace q = ps2::gs::queue;
namespace {
constexpr unsigned base=0x200000, sp=0x710000, gp=0xa77a6c+28676, scratch=0x3000;
constexpr unsigned bank0=0x70000000, bank1=0x70002000, kMaxDepth=32;
using Capture = gs::OrderedGifCapture<ng::pair_stream_qwc, ng::pair_messages>;
Capture capture;
ng::Snapshot snapshot;
std::optional<ng::BackdropPair> pair;
enum Mode { clean, last_image, last_cld, foreign, unwind, held, early_resume,
            scratch_accept, scratch_refuse, scratch_last_image, scratch_interrupt, scratch_blocked, scratch_original,
            scratch_clustered, scratch_undrained,
            scratch_to_band, scratch_cbp_frontier, scratch_unadmitted_band, scratch_renderer_refused,
            scratch_changed_packet, scratch_wrong_thread, scratch_foreign_path } mode;
bool band_case() { return mode >= scratch_accept; }
bool linked_band() { return mode >= scratch_to_band; }
bool clustered() { return mode == scratch_clustered || mode == scratch_undrained; }
bool yields() { return mode == early_resume || (band_case() && mode != scratch_undrained); }
unsigned legacy_draws, band_attempts, band_draws, band_cld, band_uploads, band_flushes, image_wraps;
unsigned scratch_replaced, scratch_attempts, interrupted_at, scratch_markers;
gs::State pending_upload;
std::array<unsigned, ng::width * ng::band_height> scratch_words;
std::vector<std::uint8_t> first_transfer_gif_state;
constexpr std::uint32_t state_version = 15;

std::vector<std::uint8_t> save_gif_state() {
    ps2::state::Writer state;
    state.set_version(state_version);
    gif::state(state);
    return std::move(state.out);
}

std::atomic<std::uint32_t> checkpoint{};
std::atomic<bool> old_image_dma_entered{};
std::atomic<bool> clustered_images_queued{};

unsigned incarnation = 1;
std::vector<std::uint8_t> expected_band;
unsigned transfers, sprites, completes, cancels, replayed, replayed_qwc, accepted, dma_finished;
unsigned dma_waits, dma_reads, packet_proofs;
std::optional<ng::PairPacket> pending_packet;
std::uint64_t replay_hash;
Cpu *owner;

void require(bool b, const char *s) { if (!b) throw std::runtime_error(s); }
ng::Source memory() { return ng::Source({PS2_RAM,kRamSize}); }
void replay(int p, const std::uint8_t *bytes, unsigned n) {
    if (mode==early_resume) {
        require(p==3 && pair.has_value(),"unowned contribution");
        const auto kick=replayed/(ng::pair_image_messages+1), ordinal=replayed%(ng::pair_image_messages+1);
        const std::span<const Reg128> payload(reinterpret_cast<const Reg128 *>(bytes),n);
        if (ordinal<ng::pair_image_messages) {
            require(ng::match_pair_image(ordinal,payload,*pair,kick),"original IMAGE drift at ordered frontier");
        } else {
            require(gif::native_ui_render_ready() && pending_packet && pending_packet->kick==kick,
                    "scratch send lacks idle frontier or source return");
            auto proof=ng::qualify_pair_packet(payload,*pending_packet,*pair,gs::g_state);
            require(proof && proof->page==(gs::g_state.ctx[0].frame&511u) && proof->alpha==0x80000044,
                    "original draw not authenticated after IMAGE/yield");
            auto changed=*pending_packet;
            changed.words[n-5].d[0]^=1ull<<37; // TEX0 CBP, with identical source and delivery
            require(!ng::qualify_pair_packet(std::span(changed.words).first(n),changed,*pair,gs::g_state) &&
                    !ng::qualify_pair_packet(payload,changed,*pair,gs::g_state),"changed CBP or delivered bytes admitted");
            ++packet_proofs;
            pending_packet.reset();
        }
    }
    ++replayed;
    replayed_qwc+=n;
    for (unsigned i=0;i<n*16;++i) replay_hash=(replay_hash^bytes[i])*1099511628211ull;
    gif::render(p, bytes, n);
}
void packet_boundary(const Cpu &c, ng::PairLayer layer) noexcept {
    if (mode!=early_resume) return;
    require(&c==owner && !pending_packet && replayed%(ng::pair_image_messages+1)==ng::pair_image_messages,
            "source return overtook ordered IMAGE prefix");
    pending_packet=snapshot.pair_packet(c,memory(),ng::Source({g_spr,kScratchpadSize}),layer);
    require(pending_packet.has_value(),"source owner or scratch bank at ordinary return");
    const auto dma_table=gp-32400+4*ld32(ng::packet_owner+64), saved=ld32(dma_table);
    require(pending_packet->dma_source()==saved,"source does not name the SDK DMA bank");
    st32(dma_table,saved^0x2000u);
    require(!snapshot.pair_packet(c,memory(),ng::Source({g_spr,kScratchpadSize}),layer),"other scratch bank admitted");
    st32(dma_table,saved);
    require(!snapshot.pair_packet(c,memory(),ng::Source({g_spr,kScratchpadSize}),
             layer==ng::PairLayer::old ? ng::PairLayer::current : ng::PairLayer::old),"wrong return admitted");
}
// Real ordered ring, production join/render dispatch and original GS kick;
// GPU endpoints below record only.
void drain_band(std::stop_token stop) {
    q::role() = q::Role::Render;
    const auto release_cluster = [] {
        clustered_images_queued.store(true,std::memory_order_release);
        clustered_images_queued.notify_one();
    };
    std::stop_callback stop_cluster(stop,release_cluster);
    if (mode==scratch_undrained) clustered_images_queued.wait(false,std::memory_order_acquire);
    // Throttle only until the original source starts its first IMAGE DMA.
    // An EE admission round trip still waiting for the begin marker would
    // deadlock here. The large DMA itself can back-pressure the normal ring.
    if (mode==scratch_accept || mode==scratch_to_band)
        old_image_dma_entered.wait(false,std::memory_order_acquire);
    std::uintptr_t last_image{};
    for (;;) {
        q::Header h;
        const std::uint8_t *bytes;
        while (q::render().peek(h, bytes)) {
            if (mode == scratch_interrupt && replayed == 41) {
                const q::Header boundary{q::kVblank, 0, 0, 0};
                require(!gs::stage_new_game_scratch(boundary, nullptr), "intervening event was swallowed");
                interrupted_at = band_uploads;
                gs::gpu::flush();
            }
            const bool staged = gs::stage_new_game_scratch(h, bytes);
            auto band = staged ? std::optional<ng::OldBand>{} : gs::observe_new_game_band_message(h, bytes);
            if (h.type == q::kGif) {
                if (const auto *wire=std::getenv("AT1_NEW_GAME_FIRST_BAND_WIRE"); wire && mode==scratch_to_band &&
                    !(gs::g_state.ctx[0].frame&511u) && replayed<2*(ng::pair_image_messages+1)) {
                    std::ofstream capture_wire(wire,std::ios::binary|(replayed?std::ios::app:std::ios::trunc));
                    capture_wire.write(reinterpret_cast<const char *>(&h.arg1),sizeof h.arg1);
                    capture_wire.write(reinterpret_cast<const char *>(bytes),h.arg1*16);
                    require(bool(capture_wire),"capture exact producer wire");
                }
                if (replayed < ng::pair_image_messages) {
                    const auto pos = reinterpret_cast<std::uintptr_t>(bytes);
                    if (pos < last_image) ++image_wraps;
                    last_image = pos;
                }
                ++replayed;
                replayed_qwc += h.arg1;
                for (unsigned i=0;i<h.arg1*16;++i) replay_hash=(replay_hash^bytes[i])*1099511628211ull;
                if (!staged) gs::render_ordered_gif(h, bytes, band ? &*band : nullptr);
            } else if (h.type == q::kAuthoredBand) {
                ++scratch_markers;
                if (mode==scratch_blocked) h.arg0=1;
                gs::consume_authored_band(h,bytes);
            } else if (h.type == q::kVblank) {
                gs::gpu::flush();
                if (h.arg0==1 && (mode==scratch_accept || mode==scratch_refuse))
                    first_transfer_gif_state = save_gif_state();
                checkpoint.store(h.arg0,std::memory_order_release);
                q::notify(checkpoint);
            } else require(false,"unexpected band queue item");
            q::render().pop(h);
            // The first IMAGE was serviced before the real texture-use
            // yield. Keep the render owner behind that boundary until the
            // guest resumes and submits the remaining old/current burst.
            if (mode==scratch_clustered && h.type==q::kVblank && h.arg0==1)
                clustered_images_queued.wait(false,std::memory_order_acquire);
        }
        if (stop.stop_requested()) return;
        q::render().wait_for_work(5);
    }
}
void band_checkpoint(unsigned value) {
    q::post(q::kVblank,value,0,nullptr,0);
    q::outbox().flush();
    for (auto got=checkpoint.load(std::memory_order_acquire); got!=value; got=checkpoint.load(std::memory_order_acquire))
        q::wait(checkpoint,got);
}

void drain() {
    if (band_case()) return;
    q::Header h;
    const std::uint8_t *bytes;
    while (q::render().peek(h, bytes)) {
        if (!capture.stage(h, bytes, false, replay)) {
            if (h.type == q::kGif) replay(h.arg0, bytes, h.arg1);
            else require(h.type==q::kVblank && replayed==17*162+161 && !capture.id,
                         "original prefix did not reach GS before the foreign queue item");
        }
        q::render().pop(h);
    }
}
void observe(const Cpu &c, ng::PairSeam seam) noexcept {
    require(&c==owner,"wrong Cpu");
    if (seam==ng::PairSeam::begin) {
        require(!capture.id && !pair, "duplicate arm");
        pair=snapshot.pair(c,memory());
        require(pair.has_value(),"author source proof");
        if (mode!=early_resume) capture.id=1; // per-packet observer does not stage IMAGE
    } else if (seam==ng::PairSeam::cancel || seam==ng::PairSeam::first_author_unwind) {
        ++cancels;
        drain(); capture.replay(replay);
    } else {
        ++completes;
        drain();
        require(snapshot.pair_return(c,memory()),"owned ordinary return");
        if (capture.id) {
            auto proof=gif::native_ui_render_ready() && gif::native_ui_transfer_ready()
                ? ng::qualify_pair(capture.stream(), std::span(capture.lengths).first(capture.messages), *pair, gs::g_state) : std::nullopt;
            if (proof) {
                require(capture.messages==ng::pair_messages && proof->page==(gs::g_state.ctx[0].frame&511u) &&
                        proof->alpha==0x80000044 && proof->test==0x30000, "actual delivery or effective register proof");
                require(!replayed && !gs::g_state.ctx[0].alpha, "original prefix escaped before commit");
                auto lengths=capture.lengths;
                ++lengths[0]; --lengths[1]; // same complete byte stream, different transport boundaries
                require(!ng::qualify_pair(capture.stream(),lengths,*pair,gs::g_state),"bad boundary admitted");
                ++accepted;
            }
        }
        // Never suppress in this test: every original message must reach the
        // real GS, exactly once, after either admission or refusal.
        capture.replay(replay);
    }
}
}

namespace ps2::gs::gpu {
Mode g_current_mode = Mode::off;
void draw(const State &, const Vertex *, int) {
    if (band_case()) {
        const auto logical=legacy_draws+band_draws;
        const auto layer = logical % 2, band = logical / 2;
        require(band_cld == logical + 1 + unsigned(::mode==scratch_cbp_frontier), "scratch upload changed CLD order");
        for (unsigned i = 0; i < ng::band_tiles; ++i) for (unsigned y = 0; y < ng::tile; ++y)
            for (unsigned x = 0; x < ng::tile; ++x) {
                const auto addr = ng::linear_offset(i, y) / 3 + x;
                const auto n = band * ng::band_bytes + i * ng::tile_bytes + y * ng::row_bytes + x * 3;
                auto expected = [&](unsigned component) {
                    auto value = std::uint8_t((n+component)*7 + (n+component)/31 + layer*41 + 19);
                    if (::mode==scratch_last_image && legacy_draws==1 && n+component==ng::band_bytes-1) value ^= 0x80;
                    return unsigned(value);
                };
                require(scratch_words[addr] == (0xa5000000u | expected(0) | expected(1)<<8 | expected(2)<<16),
                        "original draw saw wrong scratch RGB or CT24 high byte");
            }
    }
    ++legacy_draws;
}
bool draw_authored_rgb24_band(const State &s,const Vertex *v,std::span<const std::uint8_t> rgb,bool owning_cell) {
    require(owning_cell,"sampling phase escaped its accepted linear scratch receipt");
    require(band_attempts++ == 0 && legacy_draws == 0 && band_cld == 1 &&
            band_uploads == 1 && band_flushes >= 1,
            "replacement out of order or not a single original kick");
    require(s.ctx[0].tex0 == (ng::pair_tex0|scratch) && s.ctx[0].alpha==0x8000000044ull &&
            s.prim==0x156 && v[0].x==ng::pair_x && v[1].y==ng::pair_y+32*16,
            "replacement did not receive original GS state and vertices");
    require(std::ranges::equal(rgb,expected_band),"replacement borrowed overwritten tiled source");
    if (::mode==scratch_renderer_refused) return false;
    ++band_draws;
    return true;
}
void flush() { ++band_flushes; }
void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    if (band_case()) {
        const auto edited_cbp=::mode==scratch_changed_packet && !band_cld ? 1ull<<37 : 0;
        require(tex0==((ng::pair_tex0|scratch)^edited_cbp) && texclut==0x8000005001ull,
                "scratch cut changed the following CLD request");
    }
    ++band_cld;
}
void image_begin(const State &s) { ++band_uploads; pending_upload = s; }
void scratch_write(unsigned x, unsigned y, unsigned w, unsigned h, std::span<const std::uint8_t> rgb) {
    require(x+w <= ng::width && y+h <= ng::band_height && rgb.size()==w*h*3, "scratch write range");
    for (unsigned i = 0; i < w*h; ++i) {
        auto &pixel = scratch_words[(y + i/w) * ng::width + x + i%w];
        pixel = (pixel & 0xff000000u) | unsigned(rgb[3*i]) | unsigned(rgb[3*i+1])<<8 | unsigned(rgb[3*i+2])<<16;
    }
}
void image_data(const std::uint8_t *data, std::size_t n) {
    if (!band_case()) return;
    require(pending_upload.bitbltbuf == (ng::ct24 | (std::uint64_t(scratch)<<32)), "original scratch upload target");
    scratch_write(unsigned(pending_upload.trxpos>>32)&2047u, unsigned(pending_upload.trxpos>>48)&2047u,
        unsigned(pending_upload.trxreg)&4095u, unsigned(pending_upload.trxreg>>32)&4095u, {data, n});
}
bool replace_scratch(unsigned block, std::span<const std::uint8_t> rgb) {
    ++scratch_attempts;
    require(block == scratch && band_cld == legacy_draws + band_draws + unsigned(::mode==scratch_cbp_frontier && scratch_attempts>1), "scratch replacement moved after its CLD reader");
    if (::mode==scratch_refuse || (::mode==scratch_unadmitted_band && scratch_attempts==1)) return false;
    ++scratch_replaced;
    ++band_uploads;
    scratch_write(0, 0, ng::width, ng::band_height, rgb);
    return true;
}
void image_data_resident(const std::uint8_t *, std::size_t) { require(false,"unexpected direct upload"); }
void texflush() {}
void consume_title_sprite(const State &, const Vertex *) { require(false,"unexpected title sprite"); }
std::span<const std::uint8_t> native_capture_page(std::uint32_t, std::uint32_t) { require(false,"unexpected readback"); return {}; }
bool download_async(std::uint8_t *, std::uint32_t, std::uint32_t, std::uint32_t) { require(false,"unexpected readback"); return false; }
void download(std::uint8_t *, std::uint32_t, std::uint32_t) { require(false,"unexpected readback"); }
void local_copy(const State &) { require(false,"unexpected local copy"); }
}

namespace ps2::gen {
void unit_0001(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &,unsigned,unsigned);
void unit_0004(Cpu &,unsigned,unsigned);
void unit_000D(Cpu &,unsigned,unsigned);
void unit_008F(Cpu &,unsigned,unsigned);
void unit_0091(Cpu &,unsigned,unsigned) { require(false,"DMA wait timeout"); }
void sdk_dma_wait(Cpu &c,unsigned entry,unsigned depth) {
#include "retail_pair_dma_wait.inc"
}
void unit_008F(Cpu &c,unsigned entry,unsigned depth) {
    using dmac::write;
    constexpr unsigned gif_dma=0x1000a000;
    const auto ret=c.r[31].w[0];
    if (entry==236) {
        if ((mode==scratch_accept || mode==scratch_to_band) && !transfers) {
            old_image_dma_entered.store(true,std::memory_order_release);
            old_image_dma_entered.notify_one();
        }
        if (mode==last_image && transfers==27) g_ram[base+ng::current_offset+ng::rgb_bytes-1]^=0x80;
        auto &current_byte = PS2_RAM[base+ng::current_offset+ng::band_bytes-1];
        const bool change_current = mode==scratch_last_image && transfers==1;
        if (change_current) current_byte ^= 0x80;
        const auto chain_addr=c.r[5].w[0];
        const auto irq=dma_finished;
        const bool idle_path3=gif::authored_path3_boundary();
        const auto asr0=dmac::read(gif_dma+0x40),asr1=dmac::read(gif_dma+0x50);
        write(gif_dma+0x30,chain_addr); write(gif_dma+0x20,0); write(gif_dma,0x105);
        const auto end=chain_addr+(4+ng::band_tiles*6)*16;
        require(dmac::read(gif_dma)==0x70000005u && dmac::read(gif_dma+0x10)==end+16 &&
                dmac::read(gif_dma+0x20)==0 && dmac::read(gif_dma+0x30)==end &&
                dmac::read(gif_dma+0x40)==asr0 && dmac::read(gif_dma+0x50)==asr1 &&
                dma_finished==irq+1,"real STR/END final CHCR, MADR, QWC, TADR/ASR and IRQ");
        require(!idle_path3 || (gs::g_shadow.buf==(ng::ct24|(std::uint64_t(scratch)<<32)) &&
                gs::g_shadow.reg==(16ull|(16ull<<32)) &&
                gs::g_shadow.pos==ng::tile_position(ng::band_tiles-1,0) && gs::g_shadow.offset==0),
                "real PATH3 end publishes exact EE readback shadow");
        if (change_current) current_byte ^= 0x80;
        ++transfers;
        if (yields() && transfers==1) c.budget=0; // next real preemption point
    } else if (entry==239) {
        const unsigned addr=c.r[5].w[0];
        require(addr==0x80000000u || addr==0x80002000u,"SDK normal GIF MADR scratch alias");
        const auto payload=fast<Reg128>(0x70000000u | (addr&0x3fffu));
        if (mode==last_cld && sprites==27) payload[4].d[0]^=1ull<<61;
        if (mode==held && sprites==27) gif::set_path3_masked(true);
        if (mode==foreign && sprites==17) q::post(q::kVblank,0,0,nullptr,0);
        if (band_case()) {
            ++sprites;
            sdk_dma_wait(c,entry,depth); // original 33F840 through STR and return
            return;
        }
        write(gif_dma+0x10,addr); write(gif_dma+0x20,c.r[6].w[0]); write(gif_dma,0x101);
        ++sprites;
        if (mode==unwind && sprites==26) c.budget=-1;
    } else if (entry==253 || entry==219 || entry==227) {
        if (entry==253) ++dma_waits;
        sdk_dma_wait(c,entry,depth);
        return;
    } else require(entry==132,"unexpected DMA SDK entry");
    drain();
    c.pc=ret;
}
void unit_008B(Cpu &c,unsigned entry,unsigned) { require(entry==123,"cache flush"); c.pc=c.r[31].w[0]; }
void unit_0090(Cpu &c,unsigned entry,unsigned) { require(entry==314,"cache syscall"); c.pc=c.r[31].w[0]; }
#include "retail_pair.inc"
}

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
alignas(64) std::uint8_t g_vu0_code[4096],g_vu1_code[16384],g_vu0_mem[4096],g_vu1_mem[16384];
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
[[noreturn]] void unexpected(const char *op, unsigned addr) { std::fprintf(stderr,"%s %08x\n",op,addr); std::abort(); }
void watch_hit(unsigned a,unsigned,const char *op) { unexpected(op,a); }
void watch_span(unsigned,unsigned,const char *) {}
std::uint8_t slow_ld8(unsigned a) { unexpected("ld8",a); }
std::uint16_t slow_ld16(unsigned a) { unexpected("ld16",a); }
std::uint32_t slow_ld32(unsigned a) {
    if (a!=0x1000a000 && !(band_case() && a==0x1000a010)) unexpected("ld32",a);
    ++dma_reads;
    return dmac::read(a);
}
std::uint64_t slow_ld64(unsigned a) { unexpected("ld64",a); }
void slow_ld128(unsigned a,Reg128 &) { unexpected("ld128",a); }
void slow_st16(unsigned a,std::uint16_t) { unexpected("st16",a); }
void slow_st32(unsigned a,unsigned v) {
    if (band_case() && (a==0x1000a000 || a==0x1000a010 || a==0x1000a020)) {
        if (a==0x1000a000 && sprites==1 && mode==scratch_changed_packet)
            fast<Reg128>(ld32(ng::packet_owner+4))[11].d[0]^=1ull<<37;
        dmac::write(a,v);
        return;
    }
    require((a>>28)==2,"RAM alias"); st32(a&0xfffffff,v);
}
void slow_st64(unsigned a,std::uint64_t v) { require((a>>28)==2,"RAM alias"); st64(a&0xfffffff,v); }
void slow_st128(unsigned a,const Reg128 &) { unexpected("st128",a); }
bool preempt(Cpu &) { require(mode==unwind || yields(),"unexpected EE budget"); return true; }
void drain_vu_thread() { require(false,"unexpected VU fence"); }
std::uint64_t frame_count() { return 0; }
std::uint64_t frames_run() { return 0; }
std::uint64_t now() { return 0; }
std::uint64_t scheduled_at(int) { require(false,"unexpected event query"); return UINT64_MAX; }
void schedule(int,std::uint64_t,std::function<void()>) { require(false,"unexpected event"); }
namespace kernel { bool in_handler() { return false; } int current_thread() { return 0; }
Incarnation current_incarnation() noexcept { return {1,incarnation}; } }
namespace hw { void dmac_raise(unsigned ch) { require(ch==2,"foreign DMA"); ++dma_finished; } unsigned read32(unsigned a) { unexpected("hw read32",a); }
void intc_raise(unsigned) { require(false,"unexpected interrupt"); } }
namespace vu { void code_changed(int) { require(false,"VU code upload"); } void code_changed(int unit,std::uint32_t) { code_changed(unit); } std::uint32_t g_trace_vu1_pc; void trace_dump(const char *) {} }
namespace ipu { void dma_started(int) { require(false,"IPU"); } }
namespace vif { void transfer_words(int,const unsigned *,unsigned) { require(false,"VIF words"); }
void transfer(int,const std::uint8_t *,unsigned) { require(false,"VIF transfer"); } bool stalled(int) { return false; } void flush(int) {}
void transfer_capture_setup(const std::uint8_t *,const ng::ReadbackSlice &) { require(false,"foreign VIF capture"); } }
}

namespace {
void run(const char *file, std::string_view route) {
    const bool band_only = !route.empty();
    std::ifstream templates(file,std::ios::binary);
    for (auto a:{0x94b2e0,0x94b300,0x94b530,0x94b360,0x94b370,0x94b1e0}) templates.read(reinterpret_cast<char *>(PS2_RAM+a),16);
    templates.read(reinterpret_cast<char *>(PS2_RAM+gp-32408),16);
    require(bool(templates),"pinned ELF templates");
    require(ld32(gp-32408)==bank0 && ld32(gp-32404)==bank1 &&
            ld32(gp-32400)==0x80000000 && ld32(gp-32396)==0x80002000,"retail scratch aliases");
    st32(0x58e058,base); st32(0x58e05c,scratch);
    st32(0xadec20,0x13000000); st64(0xadec40,ng::pair_tex0|scratch);
    st64(0xade9b0,0x100000000ull); // fixture depth-mask owner
    st32(0xae0000 - 6544 + 816,0x1000a000); // SDK GIF channel descriptor

#include "retail_pair_desc.inc"
    for (unsigned layer=0;layer<2;++layer) for (unsigned n=0;n<ng::rgb_bytes;++n)
        PS2_RAM[base+(layer?ng::current_offset:ng::old_offset)+n]=std::uint8_t(n*7+n/31+layer*41+19);
    for (unsigned layer=0;layer<2;++layer) for (unsigned row=0;row<ng::bands;++row) {
        Cpu c{}; c.budget=1'000'000;
        set32(c.r[29],sp); set32(c.r[31],0x1234);
        set32(c.r[4],base+(layer?0x4fc00:0x34a00)+7936*row);
        set32(c.r[5],base+(layer?ng::current_offset:ng::old_offset)+640*32*3*row);
        set32(c.r[8],640); set32(c.r[9],32); set32(c.r[10],scratch);
        gen::unit_000D(c,102,0);
        require(c.pc==0x1234,"retail chain constructor");
    }
    // The small ring forces wrap in the other band cases. Use the production
    // 8 MiB ring for the undrained burst (the entire wire stream fits).
    q::render().start(1u << (route=="clustered" ? 23u : band_only ? 16u : 20u));
    std::uint64_t original_hash{};
    const auto initial_gif_state = save_gif_state();
    std::vector<std::uint8_t> accepted_gif_state;
    const std::array carry_seed{std::uint8_t{0x51},std::uint8_t{0x52},std::uint8_t{0x53},std::uint8_t{0x54}};
    constexpr std::array cases{clean,last_image,last_cld,foreign,unwind,held,early_resume,
         scratch_accept,scratch_refuse,scratch_last_image,scratch_interrupt,scratch_blocked,scratch_original,
         scratch_clustered,scratch_undrained,
         scratch_to_band,scratch_cbp_frontier,scratch_unadmitted_band,scratch_renderer_refused,
         scratch_changed_packet,scratch_wrong_thread,scratch_foreign_path};
    expected_band.resize(ng::band_bytes);
    for (unsigned i=0; i<ng::band_tiles; ++i) for (unsigned y=0; y<ng::tile; ++y)
        std::memcpy(expected_band.data()+ng::linear_offset(i,y),PS2_RAM+base+ng::old_offset+i*ng::tile_bytes+y*ng::row_bytes,
                    ng::row_bytes);
    for (unsigned page : {0u,140u}) for (auto scenario : cases) {
        mode=scenario;
        const bool selected = route.empty() ? !band_case() :
            route == "clustered" ? clustered() :
            route == "original" ? mode == scratch_original :
            route == "linked-band" ? linked_band() : band_case() && !clustered() && !linked_band() && mode != scratch_original;
        if (!selected) continue;
        pair.reset(); transfers=sprites=completes=cancels=replayed=replayed_qwc=accepted=dma_finished=0;
        dma_waits=dma_reads=packet_proofs=0; pending_packet.reset();
        replay_hash=14695981039346656037ull;
        dmac::reset(); dmac::write(0x1000e000,1); gif::render_reset(); gif::set_path3_masked(false);
        gs::g_state={}; gs::g_state.prmodecont=gs::g_state.colclamp=1;
        if (mode==scratch_accept || mode==scratch_refuse) {
            // Start the accepted and ordinary routes with the same saved GIF
            // fields and counters. Seed the GS transfer latches they replace.
            ps2::state::Reader state(initial_gif_state.data(),initial_gif_state.size());
            state.set_version(state_version);
            gif::state(state);
            gs::g_state.q = 0.5f;
            gs::g_transfer = gs::Transfer{true,15,27,4,0xbeef};
            std::ranges::copy(carry_seed,gs::g_carry);
            gs::g_carried = 3;
        }
        gs::g_state.texclut=0x8000005001ull; // inherited at the real 5404/5405 draw frontier
        auto &s=gs::g_state.ctx[0];
        s.xyoffset=ng::pair_x | std::uint64_t(ng::pair_y)<<32;
        s.frame=page | (10ull<<16) | (1ull<<24);
        s.scissor=639ull<<16 | 447ull<<48;
        st32(ng::backdrop,4096); st32(ng::backdrop+4,4096);
        st32(ng::backdrop+8,100); st32(ng::backdrop+12,std::uint32_t(-17)); st32(ng::backdrop+16,0x518f74);
        st32(sp+64,0x2d3c7c);
        st32(ng::packet_owner,bank0); st32(ng::packet_owner+4,bank0);
        st32(ng::packet_owner+48,0); st32(ng::packet_owner+64,0);
        st16(0xadeae0+320+26,240); // retail CT24 640x32, eight texture-use slots
        st32(gp-17172,0);
        Cpu c{}; c.budget=1'000'000; owner=&c;
        set32(c.r[29],sp); set32(c.r[17],ng::packet_owner); set32(c.r[28],gp);
        gs::gpu::g_current_mode = band_case() ? gs::gpu::Mode::primary : gs::gpu::Mode::off;
        incarnation=1;
        std::jthread renderer;
        if (band_case()) {
            band_attempts=band_draws=legacy_draws=band_cld=band_uploads=band_flushes=image_wraps=0;
            scratch_replaced=scratch_attempts=interrupted_at=scratch_markers=0;
            scratch_words.fill(0xa5000000u);
            gs::gpu::upload_authored_rgb24_scratch=gs::gpu::replace_scratch;
            checkpoint=0;
            old_image_dma_entered=false;
            clustered_images_queued=false;
            renderer=std::jthread(drain_band);
            ng::freeze(c);
        } else {
            ng::pair_source_observer=observe;
            ng::pair_packet_observer=packet_boundary;
            require(snapshot.freeze(c,memory()),"freeze captured current");
        }
        set32(c.r[31],0x2cdd34); set32(c.r[4],ng::packet_owner);
        const auto old_kicks=gs::primitives_drawn();
        const auto old_setup=gs::g_setup_generation;
        const std::array old_transfer_writes{gs::g_writes[0x50],gs::g_writes[0x51],gs::g_writes[0x52],gs::g_writes[0x53]};
        gen::unit_000D(c,91,0);
        require(gs::g_state.texclut==0x8000005001ull,"backdrop modified inherited TEXCLUT");
        if (yields()) {
            if (band_case()) band_checkpoint(1);
            require(c.pc==(0x10d928u|kUnwind) && c.r[31].w[0]==0x10d974 && dma_waits==1 && dma_reads==1 &&
                    transfers==1 && !sprites && !packet_proofs && ld32(ng::packet_owner+48)==9,
                    "expected texture-use yield, not TEXFLUSH rollover/SyncDma");
            require(replayed==161 && replayed_qwc==4163 && gs::primitives_drawn()==old_kicks &&
                    (!band_case() || mode==scratch_clustered || image_wraps>=1),
                    "first IMAGE reached GS before the scheduler, before any draw");
            if (band_case()) {
                const bool first = mode==scratch_accept || mode==scratch_last_image || mode==scratch_clustered ||
                    (linked_band() && mode!=scratch_unadmitted_band);
                require(band_uploads == (first ? 1u : ng::band_tiles) && scratch_replaced == unsigned(first) &&
                        !gs::g_new_game_scratch.image && gif::native_ui_render_ready(),
                        "full first IMAGE was not settled before the producer yield");
                if (mode==scratch_accept || mode==scratch_refuse) {
                    if (mode==scratch_accept) accepted_gif_state = first_transfer_gif_state;
                    else require(!accepted_gif_state.empty() && first_transfer_gif_state==accepted_gif_state,
                        "native IMAGE retirement changed serialized GIF state");
                    require(gs::g_setup_generation-old_setup==162 &&
                            gs::g_writes[0x50]-old_transfer_writes[0]==1 && gs::g_writes[0x51]-old_transfer_writes[1]==80 &&
                            gs::g_writes[0x52]-old_transfer_writes[2]==1 && gs::g_writes[0x53]-old_transfer_writes[3]==80,
                        "native IMAGE retirement changed GS write accounting");
                    require(gs::g_state.q==1.0f && gs::g_transfer.active && !gs::g_transfer.x && !gs::g_transfer.y &&
                            !gs::g_transfer.pending_bits && !gs::g_transfer.pending && !gs::g_carried &&
                            std::ranges::equal(carry_seed,gs::g_carry),
                        "native IMAGE retirement changed serialized GS transfer latches");
                    require(gs::g_state.bitbltbuf==(ng::ct24 | std::uint64_t(scratch)<<32) &&
                            gs::g_state.trxpos==ng::tile_position(79,0) &&
                            gs::g_state.trxreg==(16ull | 16ull<<32) && !gs::g_state.trxdir,
                        "native IMAGE retirement changed the GS terminal register state before the next sprite");
                }
            }
            // The first IMAGE is already consumed. Its copy must still outlive
            // writes to the original tiled RAM while the producer is suspended.
            auto &retired_tile=PS2_RAM[base+ng::old_offset];
            retired_tile^=0x80;
            if (!band_case()) require(pair->rgb[0][0]!=retired_tile,"snapshot borrowed writable guest RAM");
            if (mode==scratch_wrong_thread) ++incarnation;
            if (mode==scratch_cbp_frontier) {
                const Reg128 cbp_reader[2]{
                    {.d={0x1000000000008001ull,0xe}},
                    {.d={ng::pair_tex0|scratch,0x06}}
                };
                // CBP=0 samples the packed page before the authentic first
                // sprite. A late authorization must not preempt this read.
                q::post(q::kGif,3,2,cbp_reader,sizeof cbp_reader);
            }
            if (mode==scratch_foreign_path) {
                Reg128 nop[2]{};
                nop[0].d[0]=0x1000000000008001ull; nop[0].d[1]=0xe; nop[1].d[1]=0x7f;
                q::post(q::kGif,2,2,nop,sizeof nop);
            }
            c.budget=1'000'000;
            // All frames unwind on the host; guest frames return in order.
            gen::unit_0003(c,174,0); require(c.pc==0x10d974,"texture-use return");
            gen::unit_0003(c,176,0); require(c.pc==0x1118a0,"texture marker return");
            gen::unit_0004(c,121,0); require(c.pc==0x134724,"sprite author return");
            gen::unit_000D(c,56,0);
            require(c.pc==0x134ca0,"paired producer return");
            gen::unit_000D(c,94,0);
            retired_tile^=0x80;
            if (!band_case()) require(packet_proofs==ng::pair_kicks && !pending_packet,"complete per-kick proof after resume");
        }
        if (band_case()) {
            set32(c.r[29],sp);
            ng::end(c);
            if (clustered()) {
                clustered_images_queued.store(true,std::memory_order_release);
                clustered_images_queued.notify_one();
            }
            band_checkpoint(2);
            renderer.request_stop();
            renderer.join();
            if (linked_band()) {
                const bool admitted=mode==scratch_to_band;
                const bool alias=mode==scratch_cbp_frontier;
                const bool upload_refused=mode==scratch_unadmitted_band;
                const bool renderer_refused=mode==scratch_renderer_refused;
                const unsigned extra=unsigned(alias || mode==scratch_foreign_path);
                require(band_attempts==unsigned(admitted || renderer_refused) && band_draws==unsigned(admitted) &&
                        legacy_draws==ng::pair_kicks-unsigned(admitted) &&
                        band_cld==ng::pair_kicks+unsigned(alias) && band_uploads==ng::pair_kicks+unsigned(upload_refused)*(ng::band_tiles-1) &&
                        scratch_replaced==ng::pair_kicks-unsigned(upload_refused) && !gs::g_new_game_scratch.image && !gs::g_new_game_band.id,
                        "accepted scratch and exact kick not joined, or a page-0 reader was moved");
                require(replayed==ng::pair_messages+extra &&
                        replayed_qwc==ng::pair_stream_qwc+2*extra &&
                        transfers==ng::pair_kicks && sprites==ng::pair_kicks && dma_finished==2*ng::pair_kicks &&
                        gs::primitives_drawn()-old_kicks==ng::pair_kicks,
                        "changed original ordered wire, IRQ or primitive receipt");
                if (admitted) original_hash=replay_hash;
                require(extra || mode==scratch_changed_packet || replay_hash==original_hash,
                        "linked draw admission changed the original PATH3 bytes");
                std::fprintf(stderr,"linked FRAME=%u first=1 CBP-frontier=%u upload-refused=%u attempts=%u native=%u original=%u CLD=%u IRQ=%u\n",
                    page,unsigned(alias),unsigned(upload_refused),band_attempts,band_draws,legacy_draws,band_cld,dma_finished);
                continue;
            }
            const unsigned replaced = mode==scratch_accept || clustered() ? ng::pair_kicks :
                mode==scratch_last_image || mode==scratch_interrupt ? ng::pair_kicks-1 : 0;
            if (clustered()) {
                std::fprintf(stderr,"clustered FRAME=%u yield=%u: markers=%u attempts=%u replaced=%u uploads=%u draws=%u CLD=%u\n",
                    page,unsigned(yields()),scratch_markers,scratch_attempts,scratch_replaced,band_uploads,legacy_draws,band_cld);
                require(scratch_markers==ng::pair_kicks, "ordered scratch markers lost in undrained retail burst");
            }
            require(scratch_attempts == (mode==scratch_refuse ? ng::pair_kicks : replaced) &&
                    scratch_replaced == replaced && band_uploads == replaced + (ng::pair_kicks-replaced)*ng::band_tiles &&
                    (mode!=scratch_interrupt || interrupted_at==20), "unexpected coalescence or damaged original prefix");
            require(!band_attempts && !band_draws && legacy_draws==ng::pair_kicks && band_cld==ng::pair_kicks &&
                    gs::primitives_drawn()-old_kicks==ng::pair_kicks && !gs::g_new_game_scratch.image &&
                    transfers==ng::pair_kicks && sprites==ng::pair_kicks && dma_finished==2*ng::pair_kicks,
                    "scratch cut changed draw/CLD/DMA lifecycle");
            require(replayed==ng::pair_messages && replayed_qwc==ng::pair_stream_qwc,
                    "scratch cut changed original wire shape");
            if (mode==scratch_accept) original_hash=replay_hash;
            if (!clustered() && mode!=scratch_last_image && mode!=scratch_original)
                require(replay_hash==original_hash,"scratch cut cloned or altered GIF bytes");
            require(gs::g_state.bitbltbuf==(ng::ct24 | std::uint64_t(scratch)<<32) &&
                    gs::g_state.trxpos==ng::tile_position(ng::band_tiles-1,0) &&
                    gs::g_state.trxreg==(ng::tile | std::uint64_t(ng::tile)<<32) && !gs::g_state.trxdir,
                    "original transfer register state did not survive");
            continue;
        }
        if (mode==held) { gif::set_path3_masked(false); gif::vif1_idle(); drain(); }
        if (mode==last_image) PS2_RAM[base+ng::current_offset+ng::rgb_bytes-1]^=0x80;
        const unsigned n=mode==unwind?26:ng::pair_kicks;
        require(transfers==n && sprites==n && dma_finished==2*n, "preserved both DMA lanes/completions");
        if (mode!=held) require(replayed==n*(ng::pair_messages/ng::pair_kicks),"replay every original message exactly once");
        require(replayed_qwc==n*(ng::pair_upload_qwc+9)+ng::pair_first_setup_qwc,"replay all original bytes exactly once");
        if (mode==clean) original_hash=replay_hash;
        if (mode==foreign || mode==held || mode==early_resume) require(replay_hash==original_hash,"fallback reordered or changed original bytes");
        require(gs::primitives_drawn()-old_kicks==n && !gif::busy(3), "all original kicks through real GS");
        require(accepted==unsigned(mode==clean) && cancels==unsigned(mode==unwind || mode==early_resume) && completes==unsigned(mode!=unwind), "partial or late-mismatched proof admitted");
        if (mode!=unwind) {
            require(c.pc==0x2cdd34 && ld32(ng::packet_owner+48)==2 && ld32(ng::packet_owner+64)==0,
                    "original epilogue, texture restore and scratch bank accounting");
            require(s.alpha==0x8000000044ull && s.test==0x30000 && gs::g_state.texa==0x8000000080ull,
                    "effective GS register writes");
        }
    }
    std::puts(route=="linked-band" ? "PASS both FRAME pages; exact first kick after accepted scratch, ordinary refusal paths"
              : band_only ? "PASS both FRAME pages; complete CT24 scratch writes before 10D928 yield; original CLD and kicks"
                          : "PASS both FRAME pages; 161/4163 EE yield at 10D928, 28 next-packet proofs, no diagnostic retirement");
}
}
int main(int argc,char **argv) {
    if (argc!=2 && argc!=3) return 2;
    try { run(argv[1], argc==3 ? argv[2] : ""); } catch(const std::exception &e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
