#include "at1_model_transport.hpp"
#include "at1_backdrop.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_geometry.hpp"
#include "at1_scene_capture.hpp"
#include "at1_title_backdrop.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_ordered_gif_capture.hpp"
#include "gs.hpp"
#include "clut_comparators.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#if defined(PS2_GPU) && defined(AT1_HSE_SHADOW)
#include "gpu/hwdraw.hpp"
#endif
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
#include "gpu/model_picture_evidence.hpp"
#endif
#include "at1_q38_source.hpp"
#include "readback_profile.hpp"
#include "ps2/native_pointer.hpp"
#include "at1_widescreen.hpp"
#include "at1_system_menu.hpp"
#include "at1_caption_transport.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_window_ui.hpp"

#include "gif.hpp"
#include "queue.hpp"
#include "authored_scene.hpp"
#include "battle_particle_ordered.hpp"
#include "../hw.hpp"
#include "../kernel.hpp"
#ifdef PS2_GPU
#include "gpu/gpu.hpp"
#include "at1_fmv_transaction.hpp"
#include "at1_fmv_subtitle_source.hpp"
#include "../../../host/presentation.hpp"
#endif

#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/native_video.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <sstream>
#include <functional>
#include <mutex>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ps2::vu { extern std::uint32_t g_trace_vu1_pc; void trace_dump(const char *path); }

namespace ps2::gs {
namespace rb = readback_profile;

namespace trace {  // defined further down (PS2_TRACE_DRAWS)
extern std::uint64_t g_frame, g_number;
bool traced(std::uint64_t frame);
extern const bool g_any;  // PS2_TRACE_DRAWS is set: kick() looks at this flag instead of calling into the trace code for every shape
}

State g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

namespace {

alignas(64) std::uint8_t g_memory[kMemorySize];

std::uint64_t g_pmode, g_smode1, g_smode2, g_srfsh, g_synch1, g_synch2, g_syncv;
std::uint64_t g_dispfb[2], g_display[2], g_extbuf, g_extdata, g_extwrite, g_bgcolor;
std::uint64_t g_csr = 0x551B4000ull, g_imr = 0x7F00ull, g_busdir, g_siglblid;
ClutComparators g_clut_comparators;
std::uint32_t g_finish_pending = 0;  // FINISH events that arrived while CSR.FINISH was still set; raised as the game clears the bit
std::uint32_t g_finish_queued = 0;   // FINISH writes that came while an earlier one was still on its way; each gets its own event (not in a state)
std::uint64_t g_primitives = 0;
constexpr std::uint64_t kFinishDelay = 1000; // EE cycles from the FINISH write to CSR.FINISH

#ifdef PS2_GPU
bool gpu_on() { return gpu::mode() != gpu::Mode::off; }
#else
constexpr bool gpu_on() { return false; }
#endif

// A synchronous admission only, not a present/ACK. The native canvas is owned
// by this EE call until render has copied it into its submit arena. Queue order
// includes the VU outbox, and no pointer/pending native work enters a savestate.
enum class TitleOp { none, begin, finish, cancel };
enum class FmvOp { none, begin, finish };
enum class NewGameOp { none, begin, finish, pair_begin, pair_finish, pair_cancel };
struct NativeUiRequest : std::enable_shared_from_this<NativeUiRequest> {
    const at1::native_ui::Canvas *canvas = nullptr;
    const at1::window_ui::Canvas *window = nullptr;
    const at1::battle_numbers::Draw *numbers = nullptr;
    const at1_title_backdrop::Plan *title = nullptr;
    std::uint64_t title_id{};
    TitleOp title_op{};
    at1_fmv::Frame *movie_frame{};
    std::uint64_t movie_id{};
    FmvOp movie_op{};
    at1_new_game_transition::Frame new_game_frame{};
    const at1_new_game_transition::BackdropPair *new_game_pair{};
    std::uint64_t new_game_id{};
    NewGameOp new_game_op{};
    std::atomic<std::uint32_t> done{0};
    bool accepted = false;
};
std::uint64_t g_native_ui_accepted = 0, g_native_ui_refused = 0;
std::uint64_t g_native_packets_rendered = 0, g_native_prompts_rendered = 0;
bool native_sprite_ready();
#ifdef PS2_GPU
// Only the synchronous, prevalidated replay sets this. No queued work can
// run while it is set; retail transfers and draws outside replay are untouched.
void (*title_replay)(const State &, const Vertex *) = nullptr;
// FMV and complete CT24 strips retain IMAGE and share this draw-only slot.
void (*fmv_kick)(const State &, const Vertex *) = nullptr;
#endif
struct TitleCapture : OrderedGifCapture<std::max(at1_title_backdrop::max_capture_qwc, at1_title_backdrop::strip_stream_qwc)> {
    at1_title_backdrop::Plan plan{};
    std::vector<std::uint8_t> snapshot;
    void replay() {
        OrderedGifCapture::replay(gif::render);
        plan = {};
        snapshot.clear();
    }
};
TitleCapture g_title_capture;
// Nothing outside this PATH3 run may be reordered: drain the saved prefix
// before any other operation (including reset, vblank, overflow or PATH1/2).
bool stage_title_gif(const queue::Header &h, const std::uint8_t *payload) {
    if (!g_title_capture.id) return false;
    if (h.type == queue::kNativeUi && h.bytes == sizeof(std::uintptr_t)) {
        std::uintptr_t pointer;
        std::memcpy(&pointer, payload, sizeof pointer);
        const auto *req = reinterpret_cast<NativeUiRequest *>(pointer);
        if ((req->title_op == TitleOp::finish || req->title_op == TitleOp::cancel) &&
            req->title_id == g_title_capture.id) return false;
    }
    if (h.type == queue::kGif && h.arg0 == 3 && g_title_capture.append(payload, h.arg1, h.bytes)) return true;
    static bool reported = false;
    if (!reported) {
        reported = true;
        std::fprintf(stderr,"[native-title-packet] interrupted type=%u arg0=%u arg1=%u bytes=%u captured_qwc=%u messages=%u\n",
                     unsigned(h.type), unsigned(h.arg0), unsigned(h.arg1), unsigned(h.bytes),
                     g_title_capture.used, g_title_capture.messages);
    }
    g_title_capture.replay();
    return false;
}
#ifdef PS2_GPU
bool strip_draw_state(const at1_title_backdrop::Plan &p, const State &s) {
    using namespace at1_title_backdrop;
    const auto &c = s.ctx[0];
    const unsigned fb = c.frame & 511u, bp = p.tex0 & 0x3fffu;
    constexpr auto frame = (10ull << 16) | (1ull << 24);
    constexpr auto scissor = ((width - 1ull) << 16) | ((height - 1ull) << 48);
    if ((c.frame & ~511ull) != frame || c.scissor != scissor || c.test || !(c.zbuf & (1ull << 32)) ||
        c.clamp || c.tex1 || c.fba || c.alpha != 0x44 || s.prmodecont != 1 || s.texa != 128 ||
        s.texclut || s.scanmsk || s.dthe || s.colclamp != 1 || s.pabe || s.count ||
        (c.xyoffset & ~0xffff0000ffffull) || (c.xyoffset & 0x000f0000000full) || (p.x & 15u) || (p.y & 15u)) return false;

    // In this profile both CT24 regions have a 10-page stride, and each
    // 640x32 upload covers one complete physical row of 10 GS pages.
    // Forbid wrap and any write/read overlap with that rolling scratch.
    const unsigned scratch = bp / 32, end = fb + 10 * strips;
    if ((bp & 31u) || !scratch || scratch + 10 > 512 || end > 512 ||
        (fb < scratch + 10 && scratch < end)) return false;

    const int x = (int(p.x) - int(c.xyoffset & 65535u)) / 16;
    const int y = (int(p.y) - int(c.xyoffset >> 32 & 65535u)) / 16;
    if (x >= int(width) || x <= -int(width) || y >= int(height) || y <= -int(height)) return false;
    // The exact TEX0 admits only CLD=1/CBP0/CSM1/CPSM32/CSA0. Its 16 reads
    // are the CT32 swizzle words at x=0..7,y=0..1 on page 0 (gs.wgsl).
    // CT24 shares this address mapping; no other framebuffer page can alias
    // those words. Advance a write only if the clipped first retail strip
    // would already have made that same write before later CLD requests.
    if (!fb && x <= 7 && x + int(width) > 0)
        for (int py = 0; py < 2; ++py)
            if (py >= y + int(strip_height) && py < y + int(height)) return false;
    return true;
}
#endif

bool render_title(const NativeUiRequest &request, bool transfer_blocked) {
#ifdef PS2_GPU
    auto &capture = g_title_capture;
    if (request.title_op == TitleOp::begin) {
        if (capture.id) capture.replay();
        if (transfer_blocked || !gpu_on() || !native_sprite_ready() || !gif::native_ui_render_ready() ||
            at1::model_transport::receiver.active()) return false;
        auto plan = *request.title;
        if (plan.draw_only) {
            if (!strip_draw_state(plan, g_state)) return false;
            const auto rgb = plan.layers[0].rgb;
            // The EE waiter owns the source bytes until this admission
            // returns. The render transaction owns its immutable snapshot.
            try { capture.snapshot.assign(rgb.begin(), rgb.end()); }
            catch (const std::bad_alloc &) { return false; }
            plan.layers[0].rgb = capture.snapshot;
        }
        capture.plan = plan;
        capture.id = request.title_id;
        return true;
    }
    if (capture.id != request.title_id) return false;
    const auto sampling = at1_title_backdrop::Sampling{g_state.prmodecont, g_state.ctx[0].clamp, g_state.ctx[0].tex1};
    at1_title_backdrop::Sampling first{};
    if (transfer_blocked || request.title_op != TitleOp::finish) {
        static bool reported = false;
        if (transfer_blocked && !reported) {
            reported = true;
            std::fprintf(stderr,"[native-title-packet] transfer blocked at commit captured_qwc=%u messages=%u\n",
                         capture.used,capture.messages);
        }
        capture.replay();
        return false;
    }
    if (capture.plan.draw_only) {
        if (!native_sprite_ready() || !gif::native_ui_render_ready() || !strip_draw_state(capture.plan, g_state) ||
            !at1_title_backdrop::qualify_strips(capture.stream(), capture.plan, sampling) ||
            !gpu::prepare_title(g_state, capture.plan)) {
            capture.replay();
            return false;
        }
        // Unlike the title skip, this scope intercepts ONLY raster kicks.
        // The real GIF/GS path executes every IMAGE, CLD and TEXFLUSH.
        static unsigned kicks;
        struct Scope {
            Scope() {
                kicks = 0;
                fmv_kick = [](const State &s, const Vertex *v) {
                    if (kicks++ == 0) gpu::consume_title_sprite(s, v);
                };
            }
            ~Scope() { fmv_kick = nullptr; }
        } scope;
        capture.replay();
        assert(kicks == at1_title_backdrop::strips);
        return true;
    }
    at1_title_backdrop::PacketMismatch mismatch;
    if (!at1_title_backdrop::qualify(std::span(capture.bytes).first(capture.used), capture.plan, sampling, first, &mismatch)) {
        static bool reported[3]{};
        const unsigned branch = capture.plan.direct ? 2 : capture.plan.count == 2 ? 1 : 0;
        if (!reported[branch]) {
            reported[branch]=true;
            std::fprintf(stderr,"[native-title-packet] validator branch=%u captured_qwc=%u messages=%u stage=%s qwc=%u expected=%016llx/%016llx actual=%016llx/%016llx\n",
                         branch, capture.used, capture.messages, mismatch.stage, mismatch.qwc,
                         static_cast<unsigned long long>(mismatch.expected_low), static_cast<unsigned long long>(mismatch.expected_high),
                         static_cast<unsigned long long>(mismatch.actual_low), static_cast<unsigned long long>(mismatch.actual_high));
        }
        capture.replay();
        return false;
    }
    State state = g_state;
    state.ctx[0].clamp = first.clamp;
    state.ctx[0].tex1 = first.tex1;
    if (!gpu::prepare_title(state, capture.plan)) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::fputs("[native-title-packet] exact packet accepted; renderer admission refused\n",stderr);
        }
        capture.replay();
        return false;
    }
    // The complete immutable stream was checked before the first suppression.
    // Preserve its register writes, texture flushes and packet accounting.
    struct ReplayScope {
        ReplayScope() { title_replay = gpu::consume_title_sprite; }
        ~ReplayScope() { title_replay = nullptr; }
    } replay;
    capture.replay();
    return true;
#else
    (void)request;
    (void)transfer_blocked;
    return false;
#endif
}
// One bounded launcher control for both title producers, so an A/B can
// reach New Game without silently using the new transfer in both runs.
bool use_original_title() {
    static const bool enabled = [] {
        const auto *v = std::getenv("PS2_AT1_TITLE_ORIGINAL");
        if (!v || (std::strcmp(v, "1") && std::strcmp(v, "unclamped"))) return false;
        std::fputs("[native-title] QA uses the original strip producer\n", stderr);
        return true;
    }();
    return enabled;
}

thread_local at1_new_game_transition::Snapshot g_new_game_snapshot;
#ifdef PS2_GPU
OrderedGifCapture<at1_fmv::transaction_qwc, 1024> g_fmv_capture;
OrderedGifCapture<at1_new_game_transition::stream_qwc> g_new_game_capture;
using NewGamePairCapture = OrderedGifCapture<at1_new_game_transition::pair_stream_qwc,at1_new_game_transition::pair_messages>;
std::unique_ptr<NewGamePairCapture> g_new_game_pair_capture;
bool g_new_game_replay{};

struct NewGameBand {
    std::uint64_t id{}, layout{};
    at1_new_game_transition::OldBand source;
    unsigned images{};
    std::optional<at1_new_game_transition::PairPacket> packet;
};
NewGameBand g_new_game_band;
const at1_new_game_transition::OldBand *g_new_game_band_kick{};
struct AuthoredBandWork {
    std::uint64_t id{};
    std::unique_ptr<at1_new_game_transition::OldBand> begin;
    std::optional<at1_new_game_transition::PairPacket> packet;
    std::unique_ptr<at1_new_game_transition::ScratchImage> image;
    // No payload means cancel for the experimental draw lease only.
};
// One outstanding marker per authored scratch IMAGE, in the original GIF
// order. EE can enqueue the entire pair before render reaches any of it;
// the byte rings fit it already. Bound optional ownership by one full pair,
// without a drain or a retry when even that budget is occupied.
authored_scene::transport::WorkPool<at1_new_game_transition::pair_kicks, AuthoredBandWork> g_authored_bands;

struct NewGameScratchCapture {
    OrderedGifCapture<at1_new_game_transition::pair_upload_qwc, at1_new_game_transition::pair_image_messages> gif;
    std::optional<at1_new_game_transition::ScratchImage> image;
    std::uint64_t layout{};
};
NewGameScratchCapture g_new_game_scratch;

bool stage_new_game_scratch(const queue::Header &h, const std::uint8_t *payload) {
    namespace ng = at1_new_game_transition;
    auto &capture = g_new_game_scratch;
    if (!capture.image) return false;
    auto &gif = capture.gif;
    const auto &image = *capture.image;
    // Require the actual ordinary PATH3 envelope (no provenance stripping).
    // A late mismatch must deliver the collected prefix *before* this item.
    if (capture.layout != authored_scene::source_stamp(1).layout || !native_sprite_ready() ||
        h.type != queue::kGif || h.arg0 != 3 || h.arg1 > ng::image_qwc || h.bytes != h.arg1 * 16 ||
        !ng::match_band_image(gif.messages, {reinterpret_cast<const Reg128 *>(payload), h.arg1}, image.rgb, image.block) ||
        !gif.append(payload, h.arg1, h.bytes)) {
        capture.image.reset();
        gif.replay(ps2::gif::render);
        return false;
    }
    if (gif.messages != ng::pair_image_messages) return true;

    // The complete chain is now present, before the sprite author can yield
    // and before the next FIFO item. This is the only retirement boundary.
    // The renderer may refuse without writes; either way replay GS bookkeeping.
    const bool replaced = gpu::upload_authored_rgb24_scratch && gpu::upload_authored_rgb24_scratch(image.block, image.rgb);
    capture.image.reset();
    const bool previous = std::exchange(g_new_game_replay, replaced);
    gif.replay(ps2::gif::render);
    g_new_game_replay = previous;
    if (replaced) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::fputs("[native-new-game] result=scratch-ct24 source=old/current tiles=80\n", stderr);
        }
    }
    return true;
}

bool offer_authored_band(AuthoredBandWork &&work) noexcept {
    if (!queue::active() || queue::role() != queue::Role::Emulation) return false;
    return g_authored_bands.try_publish(authored_scene::source_stamp(1),std::move(work),[](const auto &ticket) noexcept {
        return queue::outbox().try_post(queue::kAuthoredBand,0,0,&ticket,sizeof ticket);
    }) == authored_scene::transport::Publish::queued;
}

bool enable_new_game_band() {
    static const bool enabled = [] {
        const auto *value = std::getenv("AT1_NEW_GAME_BAND_QA");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}

void report_new_game_band(const char *result, unsigned images) {
    static unsigned budget = 40; // render thread only
    if (budget) {
        --budget;
        std::fprintf(stderr,"[native-new-game-band] source=%llu result=%s images=%u\n",
            static_cast<unsigned long long>(tail_trace::source_frame), result, images);
    }
}

// Observe the original ring message *before* its normal GIF call. IMAGEs are
// never staged. Once the full scratch write is visible, vblank/present may
// execute at their old boundaries; they do not write scratch or GS registers.
// Everything else (including a message on any other GIF path) revokes the lease.
std::optional<at1_new_game_transition::OldBand> observe_new_game_band_message(const queue::Header &h,
                                                                             const std::uint8_t *payload) {
    namespace ng = at1_new_game_transition;
    auto &band = g_new_game_band;
    if (!band.id) return {};
    if (band.layout != authored_scene::source_stamp(1).layout) { band={}; return {}; }
    if (h.type == queue::kAuthoredBand) return {}; // consumes and validates the ticket below
    if (band.images == ng::pair_image_messages && !band.packet &&
        (h.type == queue::kVblank || h.type == queue::kPresent)) return {};
    const char *reason = "interleaved";
    if (h.type == queue::kGif && h.arg0 == 3 && h.bytes == std::size_t(h.arg1) * 16 &&
        h.arg1 <= ng::image_qwc) {
        const std::span<const Reg128> gif(reinterpret_cast<const Reg128 *>(payload), h.arg1);
        if (band.packet) {
            if (gpu_on() && native_sprite_ready() && gif::native_ui_render_ready() &&
                !at1::model_transport::receiver.active() && !title_replay && !fmv_kick &&
                ng::qualify_old_band_packet(gif, *band.packet, band.source, g_state)) {
                auto source = std::move(band.source);
                band = {};
                return source;
            }
            reason = "packet-or-registers";
        } else if (ng::match_band_image(band.images, gif, band.source.rgb, band.source.scratch_block)) {
            ++band.images;
            return {};
        } else reason = "image-or-boundary";
    }
    report_new_game_band(reason, band.images);
    band = {};
    return {};
}

void render_ordered_gif(const queue::Header &h, const std::uint8_t *payload,
                        const at1_new_game_transition::OldBand *band) {
    // The one-shot pointer is used only in the synchronous parser for this
    // exact message. Its validated prefix still writes TEXFLUSH/TEX0/CLD.
    struct KickScope {
        explicit KickScope(const at1_new_game_transition::OldBand *s) { g_new_game_band_kick = s; }
        ~KickScope() { g_new_game_band_kick = nullptr; }
    } scope(band);
    gif::render_queued(static_cast<int>(h.arg0), payload, h.arg1, h.bytes);
}

bool qualify_new_game_pair() {
    static const bool qualify = [] {
        const auto *value = std::getenv("AT1_NEW_GAME_PAIR_QUALIFY");
        return value && std::strcmp(value,"1")==0;
    }();
    return qualify;
}

void report_new_game_pair(const char *reason, unsigned messages, unsigned qwc, unsigned page=UINT32_MAX) {
    static unsigned budget=24;
    if (budget) {
        --budget;
        std::fprintf(stderr,"[native-new-game-pair] source=%llu preflight=%s messages=%u qwc=%u page=%u retired=0\n",
            static_cast<unsigned long long>(tail_trace::source_frame),reason,messages,qwc,page);
    }
}

bool stage_new_game_pair_gif(const queue::Header &h, const std::uint8_t *payload) {
    auto &capture = *g_new_game_pair_capture;
    if (h.type==queue::kNativeUi && h.bytes==sizeof(std::uintptr_t)) {
        std::uintptr_t pointer;
        std::memcpy(&pointer,payload,sizeof pointer);
        const auto &req=*reinterpret_cast<const NativeUiRequest *>(pointer);
        if (req.new_game_id==capture.id &&
            (req.new_game_op==NewGameOp::pair_finish || req.new_game_op==NewGameOp::pair_cancel)) return false;
    }
    if (h.type==queue::kGif && h.arg0==3 && capture.append(payload,h.arg1,h.bytes)) return true;
    report_new_game_pair("interrupted",capture.messages,capture.used);
    capture.replay(gif::render);
    g_new_game_pair_capture.reset();
    return false;
}

bool stage_new_game_gif(const queue::Header &h, const std::uint8_t *payload) {
    bool own = false;
    if (h.type == queue::kNativeUi && h.bytes == sizeof(std::uintptr_t)) {
        std::uintptr_t pointer;
        std::memcpy(&pointer, payload, sizeof pointer);
        const auto &req = *reinterpret_cast<const NativeUiRequest *>(pointer);
        own = req.new_game_op == NewGameOp::finish && req.new_game_id == g_new_game_capture.id;
    }
    // Use the original header, including any provenance trailer. A foreign
    // item flushes the saved prefix before normal GIF delivery.
    return g_new_game_capture.stage(h, payload, own, gif::render);
}

void consume_authored_band(const queue::Header &header,const std::uint8_t *payload) {
    namespace transport = authored_scene::transport;
    auto &band=g_new_game_band;
    transport::Ticket ticket;
    if (header.bytes!=sizeof ticket) { band={}; return; }
    std::memcpy(&ticket,payload,sizeof ticket);
    const auto status=g_authored_bands.consume(ticket,header.arg0 ? transport::Stamp{} : authored_scene::source_stamp(1),[&](const auto &work) {
        const auto &value=work.group;
        const bool ready=gpu_on() && native_sprite_ready() && gif::native_ui_render_ready() &&
            !g_title_capture.id && !g_fmv_capture.id && !g_new_game_capture.id && !g_new_game_pair_capture &&
            !at1::model_transport::receiver.active();
        if (value.image) {
            if (ready && !enable_new_game_band() && !qualify_new_game_pair() && !use_original_title() && !band.id &&
                !g_new_game_scratch.image && value.image->rgb.size() == at1_new_game_transition::band_bytes) {
                g_new_game_scratch.image.emplace(std::move(*value.image));
                g_new_game_scratch.layout = work.stamp.layout;
            }
        } else if (value.begin) {
            // This only arms observation of IMAGE. The effective framebuffer
            // and material are checked at the later, original scratch packet.
            band={};
            if (ready && enable_new_game_band() && !qualify_new_game_pair() && !use_original_title() && value.id &&
                value.begin->rgb.size()==at1_new_game_transition::band_bytes) {
                band={value.id,work.stamp.layout,std::move(*value.begin),0,{}};
            } else report_new_game_band(!ready ? "begin-owner-busy" : "begin-source-refused",0);
        } else if (band.id) {
            if (band.id==value.id && value.packet && ready && !band.packet &&
                band.images==at1_new_game_transition::pair_image_messages) band.packet=value.packet;
            else {
                report_new_game_band(!value.packet ? "source-cancel" : "send-frontier",band.images);
                band={};
            }
        }
    });
    if (status!=transport::Delivery::delivered) band={};
}

bool render_new_game(const NativeUiRequest &request, bool transfer_blocked) {
    auto &capture = g_new_game_capture;
    const bool ready = !transfer_blocked && gpu_on() && native_sprite_ready() && gif::native_ui_render_ready() &&
        !g_title_capture.id && !g_fmv_capture.id && !at1::model_transport::receiver.active();
    const auto op=request.new_game_op;
    if (op==NewGameOp::pair_begin) {
        if (!qualify_new_game_pair() || use_original_title() || capture.id || g_new_game_pair_capture ||
            !ready || trace::g_any || !request.new_game_id) {
            report_new_game_pair("frontier",0,0);
            return false;
        }
        // Only the opt-in run allocates the bounded image/packet staging.
        g_new_game_pair_capture.reset(new (std::nothrow) NewGamePairCapture);
        if (!g_new_game_pair_capture) return false;
        g_new_game_pair_capture->id=request.new_game_id;
        return true;
    }
    if (op==NewGameOp::pair_finish || op==NewGameOp::pair_cancel) {
        if (!g_new_game_pair_capture || g_new_game_pair_capture->id!=request.new_game_id) return false;
        auto pair_capture=std::move(g_new_game_pair_capture);
        const auto qualified=op==NewGameOp::pair_finish && ready && !trace::g_any && request.new_game_pair
            ? at1_new_game_transition::qualify_pair(pair_capture->stream(),std::span(pair_capture->lengths).first(pair_capture->messages),
                                                   *request.new_game_pair,g_state) : std::nullopt;
        report_new_game_pair(qualified ? "ready" : op==NewGameOp::pair_cancel ? "unwound" : "stream-or-registers",
                             pair_capture->messages,pair_capture->used,qualified ? qualified->page : UINT32_MAX);
        // Qualifying the packet and the raw target isn't enough to publish
        // this write to any retained native color attachment that aliases it.
        // Keep all original draw and register work during measurement.
        pair_capture->replay(gif::render);
        return bool(qualified);
    }
    if (request.new_game_op == NewGameOp::begin) {
        if (use_original_title() || !ready || capture.id || !request.new_game_id) return false;
        capture.id = request.new_game_id;
        return true;
    }
    if (capture.id != request.new_game_id) return false;
    if (!ready || !at1_new_game_transition::qualify(capture.stream(), request.new_game_frame)) {
        capture.replay(gif::render);
        return false;
    }
    // One real host-to-local CT24 IMAGE, not a sprite or window overlay.
    // The normal upload backend owns VRAM, the high byte and PC-scene mirrors.
    const auto frame = request.new_game_frame;
    State transfer{};
    transfer.bitbltbuf = at1_new_game_transition::ct24;
    transfer.trxpos = at1_new_game_transition::tile_position(0, frame.page);
    transfer.trxreg = at1_new_game_transition::width | (std::uint64_t(at1_new_game_transition::height) << 32);
    gpu::image_begin(transfer);
    gpu::image_data_resident(frame.rgb.data(), frame.rgb.size());
    // Replay GIF and GS bookkeeping, but not the just-replaced image writes.
    struct ReplayScope {
        ReplayScope() { g_new_game_replay = true; }
        ~ReplayScope() { g_new_game_replay = false; }
    } replay;
    capture.replay(gif::render);
    static unsigned reported_pages{};
    if (const unsigned bit = frame.page ? 2u : 1u; !(reported_pages & bit)) {
        reported_pages |= bit;
        std::fprintf(stderr, "[native-new-game] page=%u result=whole-ct24\n", frame.page);
    }
    return true;
}

at1_fmv::FrameMaterial g_fmv_material;
at1_fmv::FrameReplay *g_fmv_replay{};
struct MovieCounters { unsigned accepted{}, refused{}, opening{}, ending{}, roll{}, roll_refused{}; };
MovieCounters g_fmv_counts;

bool stage_fmv_gif(const queue::Header &h, const std::uint8_t *payload) {
    if (!g_fmv_capture.id) return false;
    bool own = false;
    if (h.type == queue::kNativeUi && h.bytes == sizeof(std::uintptr_t)) {
        std::uintptr_t pointer;
        std::memcpy(&pointer, payload, sizeof pointer);
        const auto &req = *reinterpret_cast<const NativeUiRequest *>(pointer);
        own = req.movie_op == FmvOp::finish && req.movie_id == g_fmv_capture.id;
    }
    return g_fmv_capture.stage(h,payload,own,gif::render);
}

bool render_fmv(NativeUiRequest &request, bool transfer_blocked) {
    const bool ready = !transfer_blocked && gpu_on() && gpu::can_draw_fmv() &&
        native_sprite_ready() && gif::native_ui_render_ready() && !at1::model_transport::receiver.active();
    if (request.movie_op == FmvOp::begin) {
        if (!ready || g_title_capture.id || g_fmv_capture.id || !request.movie_id) return false;
        g_fmv_capture.id = request.movie_id;
        return true;
    }
    const auto staged = g_fmv_capture.used;
    const auto picture = request.movie_frame ? request.movie_frame->picture : 0;
    const auto record = request.movie_frame ? request.movie_frame->record : 0;
    auto &counts = g_fmv_counts;
    const auto *movie = at1_fmv::retail_movie(record);
    const bool roll = movie && movie->family == at1_fmv::MovieFamily::roll;
    const bool log_refusal = (roll ? counts.roll_refused : counts.refused) < 4;
    at1_fmv::Refusal why;
    const auto before = g_state.ctx[0];
    const unsigned prmodecont = g_state.prmodecont, scanmsk = g_state.scanmsk;
    const bool committed = at1_fmv::commit(g_fmv_capture, request.movie_id, request.movie_frame,
        g_state, g_fmv_material, ready, gif::render, [](at1_fmv::FrameReplay &prepared, auto &&drain) {
            struct Scope {
                Scope(at1_fmv::FrameReplay &replay) {
                    g_fmv_replay = &replay;
                    fmv_kick = [](const State &s, const Vertex *v) { g_fmv_replay->kick(s,v,gpu::draw_fmv); };
                }
                ~Scope() { fmv_kick = nullptr; g_fmv_replay = nullptr; }
            } scope(prepared);
            drain();
        }, log_refusal ? &why : nullptr);
    if (committed) {
        ++counts.accepted;
        if (movie && movie->family == at1_fmv::MovieFamily::opening) ++counts.opening;
        else if (movie && movie->family == at1_fmv::MovieFamily::ending) ++counts.ending;
        else if (roll) ++counts.roll;
    } else {
        ++counts.refused;
        if (roll) ++counts.roll_refused;
    }
    if (committed ? (roll ? counts.roll : counts.accepted) <= 4 : log_refusal)
        std::fprintf(stderr,"[native-fmv] record=%u picture=%u qwc=%u result=%s\n",record,picture,staged,
                     committed ? "one-whole-draw" : "original-path");
    if (!committed && log_refusal) {
        const auto u64=[](auto n){return static_cast<unsigned long long>(n);};
        std::fprintf(stderr,"[native-fmv-refusal] stage=%s qword=%zu actual=%016llx/%016llx expected=%016llx/%016llx\n",
            why.stage,why.qword,u64(why.actual[0]),u64(why.actual[1]),u64(why.expected[0]),u64(why.expected[1]));
        if (!std::strcmp(why.stage,"draw-state"))
            std::fprintf(stderr,"[native-fmv-state] prmodecont=%u scanmsk=%u frame=%llx scissor=%llx xyoffset=%llx zbuf=%llx test=%llx clamp=%llx tex1=%llx\n",
                prmodecont,scanmsk,u64(before.frame),u64(before.scissor),u64(before.xyoffset),u64(before.zbuf),u64(before.test),u64(before.clamp),u64(before.tex1));
    }
    return committed;
}
#endif

void retire_native_sprite(const at1::native_ui::Canvas &canvas);
void retire_native_texture(const at1::native_ui::Canvas &canvas);
void retire_battle_numbers(const at1::battle_numbers::Draw &draw);
bool render_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if (!native_sprite_ready() || !gif::native_ui_render_ready()) return false;
#ifdef PS2_GPU
    if (!gpu::draw_battle_numbers(g_state,draw)) return false;
    retire_battle_numbers(draw);
    return true;
#else
    (void)draw;return false;
#endif
}
bool submit_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if (!queue::vu_active() && !gif::native_ui_transfer_ready()) return false;
    if (!queue::active()) {return render_battle_numbers(draw);}
    if (queue::role()!=queue::Role::Emulation) return false;
    auto request=std::make_shared<NativeUiRequest>();
    request->numbers=&draw;
    const auto pointer=reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi,0,0,&pointer,sizeof pointer);
    queue::outbox().flush();
    for (auto done=request->done.load(std::memory_order_acquire);!done;done=request->done.load(std::memory_order_acquire))
        queue::wait(request->done,done);
    return request->accepted;
}
bool render_native_ui(const at1::native_ui::Canvas &canvas) {
    if ((canvas.sprite_state || canvas.textured_state) && !native_sprite_ready()) return false;
    bool accepted = false;
#ifdef PS2_GPU
    accepted = gif::native_ui_render_ready() && gpu::draw_native_ui(g_state, canvas);
#endif
    if (accepted) {
        if (canvas.sprite_state) retire_native_sprite(canvas);
        if (canvas.textured_state) retire_native_texture(canvas);
        if (!g_native_ui_accepted++) std::fprintf(stderr, "[at1-native-ui] source-bound draw replaced; native canvas %ux%u at %d,%d\n", canvas.width, canvas.height, canvas.x, canvas.y);
    } else {
        if (!g_native_ui_refused++) std::fprintf(stderr, "[at1-native-ui] target refused; original glyph/widgets retained (frame=%llx xyoffset=%llx scissor=%llx scanmsk=%u prmodecont=%llu gif_ready=%d)\n",
            static_cast<unsigned long long>(g_state.ctx[0].frame), static_cast<unsigned long long>(g_state.ctx[0].xyoffset),
            static_cast<unsigned long long>(g_state.ctx[0].scissor), unsigned(g_state.scanmsk),
            static_cast<unsigned long long>(g_state.prmodecont), int(gif::native_ui_render_ready()));
    }
    return accepted;
}
bool consume_native_packet(std::uint64_t token,std::span<const std::uint8_t> packet) {
    at1::native_ui::Canvas canvas;
    if (!at1::native_packets::take(token,packet,canvas)) return false;
    if(!canvas.sprite_state)at1::native_packets::taken_count.fetch_add(1,std::memory_order_relaxed);
#ifdef PS2_GPU
    if (canvas.sprite_state) {
        if (!native_sprite_ready() || !gif::native_packet_render_ready(true) ||
            !gpu::draw_native_ui(g_state,canvas))return false;
        retire_native_sprite(canvas);
        ++g_native_ui_accepted;
        if (!g_native_prompts_rendered++) std::fprintf(stderr,"[at1-native-ui] scratch DMA prompt consumed on GPU\n");
        return true;
    }
    // Diagnose the actual immutable-DMA consumer, not only the standalone UI
    // lane. One line per fixed reason per process, with no heap or log flood.
    const auto refused = [&](const char *reason) {
        static std::array<const char *,32> seen{};
        for (auto &entry : seen) {
            if (entry && !std::strcmp(entry,reason)) return false;
            if (entry) continue;
            entry=reason;
            std::fprintf(stderr,"[at1-native-ui] scratch caption fallback reason=%s canvas=%ux%u@%d,%d frame=%llx test=%llx alpha=%llx zbuf=%llx; original packet retained\n",
                reason,canvas.width,canvas.height,canvas.x,canvas.y,
                static_cast<unsigned long long>(g_state.ctx[0].frame),
                static_cast<unsigned long long>(g_state.ctx[0].test),
                static_cast<unsigned long long>(g_state.ctx[0].alpha),
                static_cast<unsigned long long>(g_state.ctx[0].zbuf));
            return false;
        }
        return false;
    };
    if (!canvas.textured_state) return refused("missing-source-texture-state");
    if (!native_sprite_ready()) return refused("gs-sequence-or-tracing");
    if (!gif::native_packet_render_ready(false)) return refused("gif-path-not-ready");
    const char *reason=nullptr;
    if (!gpu::draw_native_ui(g_state,canvas,&reason)) return refused(reason ? reason : "gpu-refused");
    retire_native_texture(canvas);
    ++g_native_packets_rendered;
    if (!g_native_ui_accepted++) std::fprintf(stderr,"[at1-native-ui] scratch DMA caption consumed on GPU\n");
    return true;
#else
    return false;
#endif
}
bool submit_native_ui(const at1::native_ui::Canvas &canvas) {
    if (!at1::native_ui::valid(canvas)) return false;
    if (!queue::vu_active() && !gif::native_ui_transfer_ready()) return false;
    if (!queue::active()) {return render_native_ui(canvas);}
    if (queue::role() != queue::Role::Emulation) return false;
    auto request = std::make_shared<NativeUiRequest>();
    request->canvas = &canvas;
    const auto pointer = reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi, 0, 0, &pointer, sizeof pointer);
    queue::outbox().flush();
    for (auto done = request->done.load(std::memory_order_acquire); !done; done = request->done.load(std::memory_order_acquire))
        queue::wait(request->done, done);
    return request->accepted;
}

bool render_window_ui(const at1::window_ui::Canvas &canvas) {
#ifdef PS2_GPU
    if(canvas.authored_hud_base) {
        // Read-only capture must still observe the untouched original stream.
        if(trace::g_any || !os::env("PS2_TRACE_GSSEQ").empty())return false;
        return gpu::prepend_authored_hud(canvas);
    }
    return gpu::draw_window_ui(canvas);
#else
    (void)canvas;return false;
#endif
}
bool submit_window_ui(const at1::window_ui::Canvas &canvas) {
    if(!at1::window_ui::valid(canvas))return false;
    if(!queue::active()){return render_window_ui(canvas);}
    if(queue::role()!=queue::Role::Emulation)return false;
    auto request=std::make_shared<NativeUiRequest>();request->window=&canvas;
    const auto pointer=reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi,0,0,&pointer,sizeof pointer);
    queue::outbox().flush();
    for(auto done=request->done.load(std::memory_order_acquire);!done;done=request->done.load(std::memory_order_acquire))
        queue::wait(request->done,done);
    return request->accepted;
}

bool trace_display() {
    static const bool enabled = std::getenv("PS2_TRACE_DISPLAY") != nullptr;
    return enabled;
}
// The lines of the picture the video mode displays: DH+1 lines at most, no more than the mode has (PAL 288 a field, NTSC 240; twice
// that interlaced), and fewer when the game moves the display rectangle down. DY counts lines from the top of the frame and the mode's
// first line is `top` (36 PAL, 25 NTSC; doubled interlaced): a rectangle that starts `below` lines under it loses that many lines at
// the bottom of the TV picture. Follows upstream a75fcdd and fe11596 (snuri00/ps2-web-recomp).
// Only the TV modes have those limits: NTSC (2) and PAL (3) of SetGsCrt, and 0 when it was never called. Progressive scan (480p 0x50),
// 1080i, 720p and VGA (the mode values of ps2sdk's graph library) show DH+1 lines whatever DY says, so a game moved to 480p by a
// no-interlacing patch is not cut to half of its height (upstream has this fault).
std::uint32_t shown_lines(std::uint32_t dh, std::uint32_t dy, std::uint64_t smode2) {
    const std::uint32_t mode = hw::crt_mode();
    if (mode != 0u && mode != 2u && mode != 3u) return dh;
    const std::uint32_t scale = (smode2 & 1u) ? 2u : 1u;
    const std::uint32_t lines = (ps2::g_options.pal ? 288u : 240u) * scale;
    const std::uint32_t top = (ps2::g_options.pal ? 36u : 25u) * scale, span = (ps2::g_options.pal ? 256u : 224u) * scale;
    const std::uint32_t below = dy > top ? std::min(dy - top, span) : 0u;
    return std::min({dh, lines, below ? span - below : lines});
}
// Height of the displayed picture in lines. The display rectangle's height DH+1 counts lines of the video frame, and a TV picture
// cannot have more than 576 of them (PAL; NTSC has 480). A game in interlaced field mode (SMODE2 INT=1, FFMD=0) that still asks for
// more (Silent Hill 2 sets 896 for a 448 line picture) counts the lines of both fields: the picture is half of it.
// `crop` is false for circuit 1 of the merged display: its rectangle sits where it sits to land in the picture, so its DY says nothing
// about lines lost at the bottom (Devil May Cry's message strip).
std::uint32_t display_height(std::uint64_t disp, std::uint64_t smode2, bool crop = true) {
    const std::uint32_t magv = (static_cast<std::uint32_t>(disp >> 27) & 3u) + 1;
    std::uint32_t dh = (static_cast<std::uint32_t>(disp >> 44) & 0x7FFu) + 1;
    if ((smode2 & 3u) == 1u && dh / magv > 576) dh /= 2;
    return shown_lines(dh, crop ? static_cast<std::uint32_t>(disp >> 12) & 0x7FFu : 0u, smode2) / magv;
}
// The two read circuits of the display (PMODE bits EN1 and EN2). With both on, the picture is circuit 2's, and circuit 1 shows over its own
// rectangle of it, blended by PMODE's fixed alpha ALP (MMOD set, bits 8-15). Devil May Cry shows its typed message windows this way: a
// 512x32 strip with the text sits at the end of video memory, circuit 1 puts it at the bottom of the picture, ALP is 0xFF (all of circuit 1),
// and nothing else of the picture shows the text. Positions come from DISPLAY1/DISPLAY2 (DX, DY: where the rectangle starts, in video
// clocks and lines, so the offset between the two is the offset in the picture).
// Only that case is merged: ALP 0xFF, SLBG clear (circuit 2 is the base, not the background colour), the same magnification. Other
// blends stay as they were, circuit 2 alone. In particular God of War and Resident Evil 4 turn both circuits on with ALP 0x80 and
// the same picture one line apart: the hardware's anti-flicker filter, a blur that emulators usually leave out as well.
// Source: the PMODE and DISPLAYx register descriptions of the GS user's manual, and what Devil May Cry shows.
DisplayOverlay display_overlay(std::uint64_t pmode, std::uint64_t smode2, std::uint64_t fb1, std::uint64_t disp1, std::uint64_t disp2) {
    DisplayOverlay o;
    if ((pmode & 3u) != 3u || !(pmode & 0x20u) || (pmode & 0x80u) || ((pmode >> 8) & 0xFFu) != 0xFFu) return o;
    const std::uint32_t magh1 = (static_cast<std::uint32_t>(disp1 >> 23) & 0xFu) + 1, magh2 = (static_cast<std::uint32_t>(disp2 >> 23) & 0xFu) + 1;
    const std::uint32_t magv1 = (static_cast<std::uint32_t>(disp1 >> 27) & 3u) + 1, magv2 = (static_cast<std::uint32_t>(disp2 >> 27) & 3u) + 1;
    if (magh1 != magh2 || magv1 != magv2) return o;
    o.width = ((static_cast<std::uint32_t>(disp1 >> 32) & 0xFFFu) + 1) / magh1;
    o.height = display_height(disp1, smode2, false);
    if (!o.width || !o.height || o.width > 2048 || o.height > 2048) return o;
    o.x = (static_cast<std::int32_t>(disp1 & 0xFFFu) - static_cast<std::int32_t>(disp2 & 0xFFFu)) / static_cast<std::int32_t>(magh2);
    o.y = (static_cast<std::int32_t>((disp1 >> 12) & 0x7FFu) - static_cast<std::int32_t>((disp2 >> 12) & 0x7FFu)) / static_cast<std::int32_t>(magv2);
    o.fbp = (static_cast<std::uint32_t>(fb1) & 0x1FFu) * 32;
    o.fbw = static_cast<std::uint32_t>(fb1 >> 9) & 0x3Fu;
    o.psm = static_cast<std::uint32_t>(fb1 >> 15) & 0x1Fu;
    o.dbx = static_cast<std::uint32_t>(fb1 >> 32) & 0x7FFu;
    o.dby = static_cast<std::uint32_t>(fb1 >> 43) & 0x7FFu;
    o.active = true;
    return o;
}
std::uint64_t g_writes[128];
bool g_odd_field = false;

struct Transfer {
    bool active = false;
    std::uint32_t x = 0, y = 0;
    std::uint32_t pending_bits = 0, pending = 0;
} g_transfer;

std::uint32_t g_off32[32][64], g_offz32[32][64];
std::uint32_t g_off16[64][64], g_off16s[64][64], g_offz16[64][64], g_offz16s[64][64];
std::uint32_t g_off8[64][128], g_off4[128][128];

const int kBlock32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
const int kBlockZ32[4][8] = {{24, 25, 28, 29, 8, 9, 12, 13}, {26, 27, 30, 31, 10, 11, 14, 15}, {16, 17, 20, 21, 0, 1, 4, 5}, {18, 19, 22, 23, 2, 3, 6, 7}};
const int kColumn32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
const int kBlock16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const int kBlock16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
const int kBlockZ16[8][4] = {{24, 26, 16, 18}, {25, 27, 17, 19}, {28, 30, 20, 22}, {29, 31, 21, 23}, {8, 10, 0, 2}, {9, 11, 1, 3}, {12, 14, 4, 6}, {13, 15, 5, 7}};
const int kBlockZ16S[8][4] = {{24, 26, 8, 10}, {25, 27, 9, 11}, {16, 18, 0, 2}, {17, 19, 1, 3}, {28, 30, 12, 14}, {29, 31, 13, 15}, {20, 22, 4, 6}, {21, 23, 5, 7}};
const int kColumn16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
const int kColumnWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};

void build_tables() {
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 7;
            g_off32[y][x] = static_cast<std::uint32_t>(kBlock32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
            g_offz32[y][x] = static_cast<std::uint32_t>(kBlockZ32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 15;
            const int inner = column * 64 + kColumn16[cy][cx] * 2;
            g_off16[y][x] = static_cast<std::uint32_t>(kBlock16[y / 8][x / 16] * 256 + inner);
            g_off16s[y][x] = static_cast<std::uint32_t>(kBlock16S[y / 8][x / 16] * 256 + inner);
            g_offz16[y][x] = static_cast<std::uint32_t>(kBlockZ16[y / 8][x / 16] * 256 + inner);
            g_offz16s[y][x] = static_cast<std::uint32_t>(kBlockZ16S[y / 8][x / 16] * 256 + inner);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock32[(y / 16) & 3][(x / 16) & 7];
            int wx = x % 16, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            const std::uint32_t byte = static_cast<std::uint32_t>(((wx & 8) >> 2) + ((wy & 2) >> 1));
            table ^= static_cast<std::uint32_t>((y / 4) & 1);
            g_off8[y][x] = static_cast<std::uint32_t>(block * 256 + column * 64 + kColumnWord[table][wy & 1][wx & 7] * 4) + byte;
        }
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock16[(y / 16) & 7][(x / 32) & 3];
            int wx = x % 32, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            const std::uint32_t shift = static_cast<std::uint32_t>((wx & 0x18) + ((wy & 2) << 1));
            const std::uint32_t nibble = shift / 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            table ^= static_cast<std::uint32_t>(column & 1);
            g_off4[y][x] = static_cast<std::uint32_t>((column * 64 + block * 256 + kColumnWord[table][wy & 1][wx & 7] * 4) * 2) + nibble;
        }
}

std::uint32_t wrap(std::uint32_t a) { return a & (kMemorySize - 1); }

template <typename T>
T get(std::uint32_t a) {
    T v;
    std::memcpy(&v, g_memory + wrap(a), sizeof v);
    return v;
}

template <typename T>
void put(std::uint32_t a, T v) { std::memcpy(g_memory + wrap(a), &v, sizeof v); }

std::uint32_t page_address(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t pw, std::uint32_t ph) {
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    return bp * 256 + ((x / pw) + (y / ph) * per_row) * 8192;
}

void raise(std::uint32_t bit) {
    g_csr |= bit;
    if (!(g_imr & (bit << 8))) hw::intc_raise(0);
}

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: return 8;
    case PSMT4: return 4;
    case PSMT8H: return 8;
    case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

struct DownloadKey {
    std::uint64_t buf, pos, reg;
    std::uint32_t offset, qwords;
    bool operator==(const DownloadKey &) const = default;
};

struct CachedDownload {
    DownloadKey key;
    std::vector<std::uint8_t> data;
    std::uint64_t used;
    std::uint64_t frame = 0;  // the frame the game last asked for this rectangle (frames_run)
};

// A cached download stands in for a fresh one only while the game reads the same rectangle every frame or so (the case the cache is
// for: the answer is then one frame old). A read of a rectangle last asked for longer ago than this waits for the real contents:
// Urban Reign reads its pause background once per pause, and the cache gave it the picture of the pause before.
constexpr std::uint64_t kCacheFrames = 2;

std::mutex g_cache_mutex;
std::vector<CachedDownload> g_download_cache;
std::uint64_t g_cache_clock = 0;
DownloadKey g_shadow{};

void remember(const DownloadKey &key, const std::uint8_t *data, std::size_t bytes) {
    std::lock_guard lock(g_cache_mutex);
    auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
    if (it == g_download_cache.end()) {
        if (g_download_cache.size() >= 16)
            g_download_cache.erase(std::min_element(g_download_cache.begin(), g_download_cache.end(),
                                                    [](const CachedDownload &a, const CachedDownload &b) { return a.used < b.used; }));
        it = g_download_cache.insert(g_download_cache.end(), CachedDownload{key, {}, 0});
    }
    it->data.assign(data, data + bytes);
    it->used = ++g_cache_clock;
    it->frame = frames_run();
}

void forget(const DownloadKey &key) {
    std::lock_guard lock(g_cache_mutex);
    std::erase_if(g_download_cache, [&](const CachedDownload &c) { return c.key == key; });
}

#ifdef PS2_GPU
std::vector<std::pair<std::uint32_t, std::uint32_t>> g_seen_ranges;
std::uint32_t g_transfer_serial = 0, g_stale_first = 0, g_stale_bytes = 0;
bool g_transfer_stale = false;
const at1_new_game_transition::ReadbackSlice *g_native_capture_source = nullptr; // render owner, one FIFO item

void download_source(const State &s) {
    const auto profile = rb::render_token();
    rb::Scope downloading(profile, rb::render_source_ns);
    rb::add(profile, rb::source);
    const std::uint32_t sbp = static_cast<std::uint32_t>(s.bitbltbuf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(s.bitbltbuf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(s.bitbltbuf >> 24) & 0x3Fu;
    const std::uint32_t x = static_cast<std::uint32_t>(s.trxpos) & 0x7FFu, y = static_cast<std::uint32_t>(s.trxpos >> 16) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(s.trxreg) & 0xFFFu, h = static_cast<std::uint32_t>(s.trxreg >> 32) & 0xFFFu;
    rb::add(profile, rb::source_useful_bytes, (std::uint64_t(w) * h * bits_per_pixel(spsm) + 7) / 8);
    rb::add(profile, rb::source_psm, spsm);
    rb::add(profile, rb::source_width, w);
    rb::add(profile, rb::source_height, h);
    const bool half = bits_per_pixel(spsm) == 16;
    const std::uint32_t pw = spsm == PSMT8 || spsm == PSMT4 ? 128 : 64, ph = spsm == PSMT4 ? 128 : spsm == PSMT8 || half ? 64 : 32;
    const std::uint32_t first = page_address(sbp, sbw, x, y, pw, ph);
    const std::uint32_t end = page_address(sbp, sbw, x + w - 1, y + h - 1, pw, ph) + 8192;
    ++g_transfer_serial;
    g_transfer_stale = false;
    if (!w || !h || x + w > 2048 || y + h > 2048 || end > kMemorySize) {
        rb::add(profile, rb::source_invalid_full);
        rb::add(profile, rb::range_first, 0);
        rb::add(profile, rb::range_bytes, kMemorySize);
        gpu::download(g_memory);
        return;
    }
    rb::add(profile, rb::range_first, first);
    rb::add(profile, rb::range_bytes, end - first);
    if (g_native_capture_source && end-first==8192 &&
        g_native_capture_source->matches(s.bitbltbuf,s.trxpos,s.trxreg,s.trxdir,0) &&
        gpu::pull_native_capture_page(g_memory+first,sbp*256,first)) return;
    const std::pair<std::uint32_t, std::uint32_t> range{first, end - first};
    if (queue::active() && std::find(g_seen_ranges.begin(), g_seen_ranges.end(), range) != g_seen_ranges.end()) {
        rb::add(profile, rb::source_async);
        gpu::download_async(g_memory, first, end - first, g_transfer_serial);
        g_transfer_stale = true;
        g_stale_first = first;
        g_stale_bytes = end - first;
        return;
    }
    rb::add(profile, rb::source_sync);
    gpu::download(g_memory, first, end - first);
    g_seen_ranges.push_back(range);
    if (g_seen_ranges.size() > 8) g_seen_ranges.erase(g_seen_ranges.begin());
}
#endif

void exact_download() {
#ifdef PS2_GPU
    if (!g_transfer_stale) return;
    g_transfer_stale = false;
    if (!gpu::finish_download(g_transfer_serial)) {
        rb::add(rb::render_token(), rb::exact_fallback);
        gpu::download(g_memory, g_stale_first, g_stale_bytes);
    }
#endif
}

std::uint8_t g_carry[4];
std::size_t g_carried = 0;

void feed_image(const std::uint8_t *data, std::size_t bytes) {
#ifdef PS2_GPU
    if (!title_replay && !g_new_game_replay && gpu_on() && (g_state.trxdir & 3u) == 0) gpu::image_data(data, bytes);
#else
    (void)data, (void)bytes;
#endif
}

void load_clut(std::uint64_t tex0) {
    const std::uint32_t cld = static_cast<std::uint32_t>(tex0 >> 61) & 7u;
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t before0 = g_clut_comparators.cbp[0], before1 = g_clut_comparators.cbp[1];
    const bool skipped = !g_clut_comparators.load(cld, cbp);
    if (trace::traced(trace::g_frame))
        std::fprintf(stderr, "[gs-clut] f%llu after #%llu tex0 %016llX cld %u cbp %X csa %llu csm %llu cpsm %llX psm %llX | cbp0 %X cbp1 %X | %s\n", static_cast<unsigned long long>(trace::g_frame),
                     static_cast<unsigned long long>(trace::g_number), static_cast<unsigned long long>(tex0), cld, cbp, static_cast<unsigned long long>((tex0 >> 56) & 0x1Fu),
                     static_cast<unsigned long long>((tex0 >> 55) & 1u), static_cast<unsigned long long>((tex0 >> 51) & 0xFu), static_cast<unsigned long long>((tex0 >> 20) & 0x3Fu), before0, before1,
                     skipped ? "skipped" : "loaded");
    if (skipped) return;
#ifdef PS2_GPU
    if (gpu_on()) gpu::load_clut(tex0, g_state.texclut);
#endif
}

}

std::uint8_t *memory() { return g_memory; }

void swizzle_tables(std::vector<std::uint32_t> &out) {
    out.clear();
    for (auto &row : g_off32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off8) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off4) out.insert(out.end(), std::begin(row), std::end(row));
}

// The base pointer (in 256-byte blocks) and buffer width of mip levels 0 to 6 (GS User's Manual: TEX0, TEX1 MTBA, MIPTBP1/2; docs/mipmap.md).
// MIPTBP1 holds levels 1 to 3 and MIPTBP2 levels 4 to 6, each as a 14-bit base pointer and a 6-bit width, 20 bits a level.
// With MTBA = 1 the chip works out levels 1 to 3 itself; the rule used here (each level right after the one before, the buffer width halved)
// is the natural packing and a guess in its details: the manual's restrictions on that mode are not checked.
void mip_levels(const Context &c, std::uint32_t bp[7], std::uint32_t bw[7]) {
    bp[0] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    bw[0] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    for (int n = 1; n <= 6; ++n) {
        const std::uint64_t r = n <= 3 ? c.miptbp1 : c.miptbp2;
        const int shift = ((n - 1) % 3) * 20;
        bp[n] = static_cast<std::uint32_t>(r >> shift) & 0x3FFFu;
        bw[n] = static_cast<std::uint32_t>(r >> (shift + 14)) & 0x3Fu;
    }
    if (!((c.tex1 >> 9) & 1u)) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u), th = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u);
    for (std::uint32_t n = 1; n <= 3; ++n) {
        const std::uint32_t w = 1u << (tw > n - 1 ? tw - (n - 1) : 0u), h = 1u << (th > n - 1 ? th - (n - 1) : 0u);
        const std::uint32_t bytes = w * h * bits_per_pixel(psm) / 8u;
        bp[n] = (bp[n - 1] + std::max(1u, (bytes + 255u) / 256u)) & 0x3FFFu;
        bw[n] = std::max(1u, bw[n - 1] / 2u);
    }
}

std::uint32_t address32(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    return wrap(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
}

std::uint32_t read_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    switch (psm) {
    case PSMCT32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    case PSMCT24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMZ32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]);
    case PSMZ24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMCT16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63]);
    case PSMCT16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63]);
    case PSMZ16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63]);
    case PSMZ16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63]);
    case PSMT8: return get<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127]);
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint8_t b = get<std::uint8_t>(page_address(bp, bw, x, y, 128, 128) + n / 2);
        return (n & 1u) ? b >> 4 : b & 15u;
    }
    case PSMT8H: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24;
    case PSMT4HL: return (get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24) & 15u;
    case PSMT4HH: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 28;
    default: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    }
}

void write_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t value) {
    switch (psm) {
    case PSMCT32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    case PSMZ32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63], value); break;
    case PSMCT24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMZ24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMCT16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMCT16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMT8: put<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127], static_cast<std::uint8_t>(value)); break;
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint32_t a = page_address(bp, bw, x, y, 128, 128) + n / 2;
        std::uint8_t b = get<std::uint8_t>(a);
        b = (n & 1u) ? static_cast<std::uint8_t>((b & 0x0Fu) | ((value & 15u) << 4)) : static_cast<std::uint8_t>((b & 0xF0u) | (value & 15u));
        put<std::uint8_t>(a, b);
        break;
    }
    case PSMT8H: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x00FFFFFFu) | (value << 24));
        break;
    }
    case PSMT4HL: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xF0FFFFFFu) | ((value & 15u) << 24));
        break;
    }
    case PSMT4HH: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x0FFFFFFFu) | ((value & 15u) << 28));
        break;
    }
    default: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    }
}

static void init_for_window([[maybe_unused]] const WindowTarget *target) {
    static bool built = false;
    if (built) return;
    build_tables();
#ifdef PS2_GPU
    gpu::SurfaceTarget surface_target{};
    if (target) surface_target = {static_cast<gpu::SurfaceTarget::Kind>(target->kind), target->display, target->window,
                                  target->surface, target->width, target->height};
    if (!gpu::init(gpu::Mode::primary, target ? &surface_target : nullptr))
        throw std::runtime_error("native GPU initialization failed; no alternate renderer is installed");
    at1::native_ui::install(submit_native_ui, at1_system_menu::rasterize_pc_glyph);
    at1::battle_numbers::submitter.store(submit_battle_numbers,std::memory_order_release);
    at1::hud_packets::frame_provider.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::window_ui::install(submit_window_ui);
    at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
    at1::native_ui::packet_consumer::consume.store(consume_native_packet);
#else
    // Source-only harnesses may inspect VRAM addresses without a device. A
    // player build requires PS2_GPU and never acquires a software presenter.
    if (target) throw std::runtime_error("native GPU support is required for a game window");
#endif
    built = true;
}

// Headless and lazy callers retain the original no-window initialization API.
void init() { init_for_window(nullptr); }

void render_reset() {
    at1::model_transport::receiver.reset();
    at1::native_packets::reset();
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
    gpu::hw::reset_model_motion();
#endif

#ifdef PS2_GPU
    if (gpu::title_pending) gpu::reset_title();
    gpu::reset_downloads(true);
    g_seen_ranges.clear();
    g_transfer_stale = false;
#endif
    init();
    std::memset(&g_state, 0, sizeof g_state);
    g_clut_comparators={};
    std::memset(g_memory, 0, sizeof g_memory);
    ++g_setup_generation;
    g_transfer = Transfer{};
    g_primitives = 0;
}

// A reset through CSR clears the drawing environment, not just the vertex queue,
// as PCSX2 does: Downhill Domination's movie player leaves SCANMSK set for it.
void soft_reset() {
    at1::model_transport::receiver.reset();
    at1::native_packets::reset();
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
    gpu::hw::reset_model_motion();
#endif

#ifdef PS2_GPU
    if (gpu::title_pending) gpu::reset_title();
    gpu::reset_downloads(false);
#endif
    std::uint32_t clut[512];
    std::memcpy(clut, g_state.clut, sizeof clut);
    std::memset(&g_state, 0, sizeof g_state);
    g_clut_comparators={};
    std::memcpy(g_state.clut, clut, sizeof clut);
    ++g_setup_generation;
}

void reset() {
    g_new_game_snapshot.clear();
    g_shadow = DownloadKey{};
    {
        std::lock_guard lock(g_cache_mutex);
        g_download_cache.clear();
    }
    g_csr = 0x551B4000ull;
    g_imr = 0x7F00ull;
    g_finish_pending = 0;
    g_finish_queued = 0;
    if (queue::active()) queue::post(queue::kReset, 0, 0, nullptr, 0);
    else render_reset();
}

// Draw trace, to find which draws make a part of the picture:
// PS2_TRACE_DRAWS=<frame>[,<count>] prints the GS draws of <count> frames (default 1) from <frame> on, to stderr. A frame
// is the time from one vertical blank to the next, numbered like the --frames-dir pictures and --press (the numbers go on
// after --load-state); the draws of frame N first show in the picture of frame N+1 or later. Primitives in a row that draw
// with the same registers share one line: their numbers within the frame, how many, the box they cover, the first one's
// vertices, then the registers. Image transfers into GS memory and copies inside it get a [gs-xfer] line.
// PS2_TRACE_VERTS=<first>,<last> filters the detailed vertex records, not the draws.
// Exact frame borders need one thread (--frames-dir or PS2_ONE_THREAD=1); with threads they can be off by a few draws.
namespace trace {

const char *spec() {
    static const char *value = std::getenv("PS2_TRACE_DRAWS");
    return value;
}

extern const bool g_any = std::getenv("PS2_TRACE_DRAWS") != nullptr;

std::uint64_t g_frame = 0;  // frame of the draws the render side is doing now
std::uint64_t g_number = 0; // primitives so far in this frame
std::string g_state;        // registers of the line being collected
std::uint64_t g_first = 0, g_count = 0, g_line_frame = 0;
int g_x0, g_y0, g_x1, g_y1;
std::string g_vertices;

bool traced(std::uint64_t frame) {
    if (!spec()) [[likely]] return false;
    static const std::uint64_t from = std::strtoull(spec(), nullptr, 10);
    static const std::uint64_t count = std::strchr(spec(), ',') ? std::strtoull(std::strchr(spec(), ',') + 1, nullptr, 10) : 1;
    return frame >= from && frame < from + count;
}

void flush() {
    if (!g_count) return;
    std::fprintf(stderr, "[gs-draw] f%llu #%llu-%llu n%llu box %d,%d-%d,%d | %s| %s\n", static_cast<unsigned long long>(g_line_frame),
                 static_cast<unsigned long long>(g_first), static_cast<unsigned long long>(g_first + g_count - 1), static_cast<unsigned long long>(g_count), g_x0, g_y0,
                 g_x1, g_y1, g_vertices.c_str(), g_state.c_str());
    g_count = 0;
}

void frame_start(std::uint64_t frame) {
    if (spec()) flush();
    g_frame = frame;
    g_number = 0;
}

std::string registers(const State &s, std::uint64_t attr) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    char line[1024];
    std::snprintf(line, sizeof line,
                  "prim %llu%s%s%s%s%s%s ctx%llu | FRAME fbp %llX fbw %llu psm %02llX fbmsk %08llX | ZBUF zbp %llX psm %02llX zmsk %llu | TEST ate %llu atst %llu aref %02llX"
                  " afail %llu date %llu datm %llu zte %llu ztst %llu | ALPHA a%llu b%llu c%llu d%llu fix %02llX pabe %llu fba %llu colclamp %llu | TEX0 tbp %llX tbw %llu"
                  " psm %02llX %llux%llu tcc %llu tfx %llu cbp %llX cpsm %02llX csm %llu csa %llu | TEX1 lcm %llu mxl %llu mmag %llu mmin %llu l %llu k %llu | CLAMP wms %llu"
                  " wmt %llu u %llu-%llu v %llu-%llu | TEXA ta0 %02llX aem %llu ta1 %02llX | dthe %llu dimx %016llX | scissor %llu,%llu-%llu,%llu scanmsk %llu ",
                  u(s.prim & 7u), (attr & 0x8u) ? " IIP" : "", (attr & 0x10u) ? " TME" : "", (attr & 0x20u) ? " FGE" : "", (attr & 0x40u) ? " ABE" : "",
                  (attr & 0x80u) ? " AA1" : "", (attr & 0x100u) ? " FST" : "", u((attr >> 9) & 1u), u(c.frame & 0x1FFu) * 32, u((c.frame >> 16) & 0x3Fu),
                  u((c.frame >> 24) & 0x3Fu), u(c.frame >> 32), u(c.zbuf & 0x1FFu) * 32, u(0x30u | ((c.zbuf >> 24) & 0xFu)), u((c.zbuf >> 32) & 1u), u(c.test & 1u),
                  u((c.test >> 1) & 7u), u((c.test >> 4) & 0xFFu), u((c.test >> 12) & 3u), u((c.test >> 14) & 1u), u((c.test >> 15) & 1u), u((c.test >> 16) & 1u),
                  u((c.test >> 17) & 3u), u(c.alpha & 3u), u((c.alpha >> 2) & 3u), u((c.alpha >> 4) & 3u), u((c.alpha >> 6) & 3u), u((c.alpha >> 32) & 0xFFu),
                  u(s.pabe & 1u), u(c.fba & 1u), u(s.colclamp & 1u), u(c.tex0 & 0x3FFFu), u((c.tex0 >> 14) & 0x3Fu), u((c.tex0 >> 20) & 0x3Fu),
                  1ull << ((c.tex0 >> 26) & 0xFu), 1ull << ((c.tex0 >> 30) & 0xFu), u((c.tex0 >> 34) & 1u), u((c.tex0 >> 35) & 3u), u((c.tex0 >> 37) & 0x3FFFu),
                  u((c.tex0 >> 51) & 0xFu), u((c.tex0 >> 55) & 1u), u((c.tex0 >> 56) & 0x1Fu), u(c.tex1 & 1u), u((c.tex1 >> 2) & 7u), u((c.tex1 >> 5) & 1u),
                  u((c.tex1 >> 6) & 7u), u((c.tex1 >> 19) & 3u), u((c.tex1 >> 32) & 0xFFFu), u(c.clamp & 3u), u((c.clamp >> 2) & 3u), u((c.clamp >> 4) & 0x3FFu),
                  u((c.clamp >> 14) & 0x3FFu), u((c.clamp >> 24) & 0x3FFu), u((c.clamp >> 34) & 0x3FFu), u(s.texa & 0xFFu), u((s.texa >> 15) & 1u),
                  u((s.texa >> 32) & 0xFFu), u(s.dthe & 1u), u(s.dimx), u(c.scissor & 0x7FFu), u((c.scissor >> 32) & 0x7FFu), u((c.scissor >> 16) & 0x7FFu),
                  u((c.scissor >> 48) & 0x7FFu), u(s.scanmsk & 3u));
    return line;
}

// PS2_DUMP_TEXAT=<n>,<path prefix>: at primitive <n> of the traced frame, writes the texture it uses (raw indices or colours,
// <prefix>_tex.pgm / .ppm) and the 256 palette entries the software renderer holds (<prefix>_clut.txt).
void dump_texture(const State &s, std::uint64_t attr, const char *spec) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const char *comma = std::strchr(spec, ',');
    if (!comma) return;
    const std::string prefix = comma + 1;
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0 & 0x3FFFu), tbw = static_cast<std::uint32_t>((c.tex0 >> 14) & 0x3Fu), psm = static_cast<std::uint32_t>((c.tex0 >> 20) & 0x3Fu);
    const std::uint32_t w = 1u << ((c.tex0 >> 26) & 0xFu), h = 1u << ((c.tex0 >> 30) & 0xFu);
    const bool indexed = psm == PSMT8 || psm == PSMT4;
    std::FILE *f = os::open((prefix + (indexed ? "_tex.pgm" : "_tex.ppm")).c_str(), "wb");
    if (f) {
        std::fprintf(f, indexed ? "P5\n%u %u\n255\n" : "P6\n%u %u\n255\n", w, h);
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t v = read_pixel(psm, tbp, tbw, x, y);
                const std::uint8_t px[3] = {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v >> 16)};
                std::fwrite(px, 1, indexed ? 1 : 3, f);
            }
        std::fclose(f);
    }
    f = os::open((prefix + "_clut.txt").c_str(), "wb");
    if (f) {
        for (int i = 0; i < 256; ++i) std::fprintf(f, "%02X %08X\n", i, s.clut[i]);
        std::fclose(f);
    }
}

// Ungrouped companion to PS2_TRACE_VERTS. Frame domain is render submission,
// not the current EE clock or an acknowledged image. No drawing state changes.
void raw_draw(const State &s, std::uint64_t attr, int needed, std::uint64_t frame,
              std::uint64_t ordinal) {
    static unsigned records=0;static bool warned=false;
    if(needed<1||needed>3)return;
    if(records==4096){if(!warned){std::fprintf(stderr,"[gs-raw-limit] records=4096 coverage_complete=false\n");warned=true;}return;}
    ++records;
    const auto &c=s.ctx[attr>>9&1];
    const auto bits=[](float f){std::uint32_t v;std::memcpy(&v,&f,sizeof v);return v;};
    std::ostringstream row;
    // Keep the field readable alongside old captures; there is no draw filter now.
    row<<"[gs-raw] {\"render_frame\":"<<frame<<",\"primitive\":"<<ordinal
       <<",\"attr\":"<<attr<<",\"admitted_by_draw_filter\":true"
       <<",\"xyoffset\":"<<c.xyoffset<<",\"scissor\":"<<c.scissor<<",\"tex0\":"<<c.tex0
       <<",\"tex1\":"<<c.tex1<<",\"clamp\":"<<c.clamp<<",\"alpha\":"<<c.alpha
       <<",\"test\":"<<c.test<<",\"frame\":"<<c.frame<<",\"zbuf\":"<<c.zbuf
       <<",\"texa\":"<<s.texa<<",\"pabe\":"<<s.pabe<<",\"fba\":"<<c.fba
       <<",\"colclamp\":"<<s.colclamp<<",\"scanmsk\":"<<s.scanmsk<<",\"vertices\":[";
    for(int i=0;i<needed;++i){const auto &v=s.queue[i];if(i)row<<',';
        row<<"{\"xyz\":["<<v.x<<','<<v.y<<','<<v.z<<"],\"uv\":["<<v.u<<','<<v.v
           <<"],\"rgba\":["<<unsigned(v.r)<<','<<unsigned(v.g)<<','<<unsigned(v.b)<<','<<unsigned(v.a)
           <<"],\"stq_bits\":["<<bits(v.s)<<','<<bits(v.t)<<','<<bits(v.q)<<"],\"fog\":"<<unsigned(v.f)<<'}';}
    row<<"]}\n";
    const auto text=row.str();std::fwrite(text.data(),1,text.size(),stderr);
}

void observe_draw(const State &s, int needed) {
    if (!traced(g_frame)) [[likely]] return;
    const std::uint64_t n = g_number++;
    if (static const char *vd = std::getenv("PS2_DUMP_VU1AT"); vd && std::strchr(vd, ',') && n == std::strtoull(vd, nullptr, 10)) ps2::vu::trace_dump(std::strchr(vd, ',') + 1);
    static const char *dump_at = std::getenv("PS2_DUMP_TEXAT");
    if (dump_at && n == std::strtoull(dump_at, nullptr, 10)) dump_texture(s, s.prmodecont & 1u ? s.prim : (s.prim & 7u) | (s.prmode & ~7ull), dump_at);
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < needed; ++i) {
        const int x = (static_cast<int>(s.queue[i].x) - ofx) >> 4, y = (static_cast<int>(s.queue[i].y) - ofy) >> 4;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    if (static const char *tv = std::getenv("PS2_TRACE_VERTS"); tv && n >= std::strtoull(tv, nullptr, 10) && n <= (std::strchr(tv, ',') ? std::strtoull(std::strchr(tv, ',') + 1, nullptr, 10) : ~0ull)) {
        std::fprintf(stderr, "[gs-vert] f%llu #%llu", static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(n));
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            std::fprintf(stderr, " | %.3f %.3f %u %.5f %.5f %.5f", (static_cast<int>(v.x) - ofx) / 16.0, (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.s, v.t, v.q);
        }
        std::fprintf(stderr, "\n");
        raw_draw(s,attr,needed,g_frame,n);
    }
    std::string state = registers(s, attr);
    { char tail[32]; std::snprintf(tail, sizeof tail, "| vu1pc %X ", ps2::vu::g_trace_vu1_pc); state += tail; }
    if (g_count && state == g_state && n == g_first + g_count) {
        ++g_count;
        g_x0 = std::min(g_x0, x0), g_y0 = std::min(g_y0, y0), g_x1 = std::max(g_x1, x1), g_y1 = std::max(g_y1, y1);
    } else {
        flush();
        g_state.swap(state);
        g_first = n, g_count = 1, g_line_frame = g_frame;
        g_x0 = x0, g_y0 = y0, g_x1 = x1, g_y1 = y1;
        g_vertices.clear();
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            char text[192];
            std::snprintf(text, sizeof text, "v%d %.4g,%.4g z %X rgba %02X%02X%02X%02X stq %.4g,%.4g,%.4g uv %.4g,%.4g ", i, (static_cast<int>(v.x) - ofx) / 16.0,
                          (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.u / 16.0, v.v / 16.0);
            g_vertices += text;
        }
    }
}

void transfer(const State &s, std::uint64_t dir) {
    if (!traced(g_frame)) [[likely]] return;
    flush();
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const std::uint64_t b = s.bitbltbuf;
    std::fprintf(stderr, "[gs-xfer] f%llu after #%llu dir %llu | src bp %llX bw %llu psm %02llX at %llu,%llu | dst bp %llX bw %llu psm %02llX at %llu,%llu | %llux%llu\n",
                 u(g_frame), u(g_number), u(dir & 3u), u(b & 0x3FFFu), u((b >> 16) & 0x3Fu), u((b >> 24) & 0x3Fu), u(s.trxpos & 0x7FFu), u((s.trxpos >> 16) & 0x7FFu),
                 u((b >> 32) & 0x3FFFu), u((b >> 48) & 0x3Fu), u((b >> 56) & 0x3Fu), u((s.trxpos >> 32) & 0x7FFu), u((s.trxpos >> 48) & 0x7FFu), u(s.trxreg & 0xFFFu),
                 u((s.trxreg >> 32) & 0xFFFu));
}

}

namespace at1_title_backdrop {
namespace {
thread_local const Cpu *lease_cpu;
thread_local std::uint32_t lease_sp;
thread_local std::uint64_t lease_id, next_id;
thread_local unsigned lease_branch;
thread_local bool lease_draw_only;
bool active(const Cpu &c) { return lease_cpu == &c && lease_sp == c.r[29].w[0]; }
}

static bool submit(TitleOp op, std::uint64_t id, const Plan *plan = nullptr) {
    auto request = std::make_shared<NativeUiRequest>();
    request->title = plan;
    request->title_id = id;
    request->title_op = op;
    const auto pointer = reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi, 0, 0, &pointer, sizeof pointer);
    queue::outbox().flush();
    for (auto done = request->done.load(std::memory_order_acquire); !done; done = request->done.load(std::memory_order_acquire))
        queue::wait(request->done, done);
    return request->accepted;
}
static bool refuse(unsigned mode, SourceCheck check, const char *render_reason) {
    // Report each refusal once per exact title branch on the EE owner. The
    // shared gallery/cutscene callers are excluded by the source stack guard.
    static thread_local std::array<unsigned, 3> seen{};
    static constexpr std::array reason = {"unrelated", "packet-bounds", "alpha", "image-range",
                                           "descriptor-geometry", "material", "nonneutral", "render-admission"};
    const auto index = static_cast<unsigned>(check);
    if (const auto bit = 1u << index; !(seen[mode] & bit)) {
        seen[mode] |= bit;
        std::fprintf(stderr, "[native-title-source] branch=%s refused=%s; original path retained\n",
                     mode == 2 ? "direct" : mode == 1 ? "two" : "one", render_reason ? render_reason : reason[index]);
    }
    return false;
}
bool arm(Cpu &c, std::uint32_t packet, bool transition, bool direct) {
    if (use_original_title()) return false;
    SourceCheck check;
    const auto plan = from_source({PS2_RAM, kRamSize}, c.r[29].w[0], packet, transition, direct, &check);
    if (check == SourceCheck::unrelated) return false;
    const unsigned mode = direct ? 2 : transition ? 1 : 0;
    if (!plan.count) return refuse(mode, check, nullptr);
    if (!gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return refuse(mode, check, "transfer-owner");
    if (lease_cpu) submit(TitleOp::cancel, lease_id);
    lease_cpu = nullptr;
    if (!++next_id) ++next_id;
    if (!submit(TitleOp::begin, next_id, &plan)) return refuse(mode, check, "render-begin");
    lease_id = next_id; lease_branch = mode;
    lease_draw_only = false;
    lease_cpu = &c; lease_sp = c.r[29].w[0];
    return true;
}
bool finish(const Cpu &c) {
    if (!active(c) || lease_draw_only) return false;
    lease_cpu = nullptr;
    return submit(TitleOp::finish, lease_id) || refuse(lease_branch, SourceCheck::ready, "packet-or-render-commit");
}
void end(const Cpu &c) {
    if (!active(c)) return;
    lease_cpu = nullptr;
    submit(TitleOp::cancel, lease_id);
}

void arm_strips(Cpu &c, std::uint32_t packet) {
    if (use_original_title() || lease_cpu || !gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
    const auto plan = from_source({PS2_RAM, kRamSize}, c.r[29].w[0], packet, false, false, nullptr, true);
    if (!plan.count) return;
    if (!++next_id) ++next_id;
    if (!submit(TitleOp::begin, next_id, &plan)) return;
    lease_id = next_id;
    lease_cpu = &c;
    lease_sp = c.r[29].w[0];
    lease_draw_only = true;
}

void end_strips(const Cpu &c, bool complete) {
    // An unwinding callee may already have changed SP; this cancellation
    // site is specific to the authenticated strip producer. Only its normal
    // epilogue may commit, and then at the same stack frame that armed it.
    if (!lease_draw_only || lease_cpu != &c || (complete && !active(c))) return;
    lease_cpu = nullptr;
    const bool blocked = !queue::vu_active() && !gif::native_ui_transfer_ready();
    const bool committed = submit(complete && !blocked ? TitleOp::finish : TitleOp::cancel, lease_id);
    if (committed) {
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::fputs("[native-backdrop] source-bound CT24 strip transaction: one draw, original transfers\n", stderr);
        }
    }
}
}

namespace at1_new_game_transition {
void render_capture_setup(const std::uint8_t *data, std::uint32_t qwc, const ReadbackSlice &slice) {
#ifdef PS2_GPU
    auto *previous=std::exchange(g_native_capture_source,use_original_title() ? nullptr : &slice);
#endif
    gif::render(2,data,qwc);
#ifdef PS2_GPU
    g_native_capture_source=previous;
#else
    (void)slice;
#endif
}
#ifdef PS2_GPU
namespace {
thread_local const Cpu *armed_cpu;
thread_local std::uint32_t armed_sp;
thread_local unsigned armed_page;
thread_local std::uint64_t next_id, armed_id;
thread_local const Cpu *pair_cpu;
thread_local std::uint64_t pair_id;
thread_local std::optional<BackdropPair> pair_source;
struct BandLease {
    const Cpu *cpu{};
    kernel::Incarnation owner{};
    std::uint64_t id{};
    std::uint32_t sp{}, scratch{};
    bool parked{};
    std::optional<PairPacket> packet;
};
thread_local BandLease band_lease;

bool submit(NewGameOp op, std::uint64_t id, Frame frame = {}, const BackdropPair *pair = nullptr) {
    std::shared_ptr<NativeUiRequest> request;
    try { request = std::make_shared<NativeUiRequest>(); }
    catch (const std::bad_alloc &) { return false; } // no queue write; following work drains any prefix
    request->new_game_frame = frame;
    request->new_game_pair = pair;
    request->new_game_id = id;
    request->new_game_op = op;
    const auto pointer = reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi, 0, 0, &pointer, sizeof pointer);
    queue::outbox().flush();
    for (auto done = request->done.load(std::memory_order_acquire); !done; done = request->done.load(std::memory_order_acquire))
        queue::wait(request->done, done);
    return request->accepted;
}

void observe_live_pair(const Cpu &cpu, PairSeam seam) noexcept {
    const Source ram({PS2_RAM,kRamSize});
    if (seam==PairSeam::begin) {
        if (pair_cpu || !gpu_on() || !queue::active() || queue::role()!=queue::Role::Emulation ||
            (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
        pair_source=g_new_game_snapshot.pair(cpu,ram);
        if (!pair_source) {
            static thread_local unsigned budget=4;
            if (budget) {
                --budget;
                std::fprintf(stderr,"[native-new-game-pair] producer=%llu preflight=source-refused retired=0\n",
                    static_cast<unsigned long long>(frame_count()));
            }
            return;
        }
        if (!++next_id) ++next_id;
        if (submit(NewGameOp::pair_begin,next_id)) {
            pair_id=next_id;
            pair_cpu=&cpu;
        } else pair_source.reset();
        return;
    }
    if (pair_cpu!=&cpu) return;
    pair_cpu=nullptr;
    const bool complete=seam==PairSeam::returned && g_new_game_snapshot.pair_return(cpu,ram);
    submit(complete ? NewGameOp::pair_finish : NewGameOp::pair_cancel,pair_id,{},
           complete ? &*pair_source : nullptr);
    pair_source.reset();
}

bool band_owner(const Cpu &cpu) {
    const auto owner = kernel::current_incarnation();
    return band_lease.cpu == &cpu && owner.thread && owner.machine == band_lease.owner.machine &&
           owner.thread == band_lease.owner.thread;
}

void cancel_band(const Cpu &cpu, const char *reason) {
    const auto id = band_lease.id;
    static thread_local unsigned budget=24;
    if (id && budget) {
        --budget;
        std::fprintf(stderr,"[native-new-game-band-ee] source=%llu reason=%s pc=%08x ra=%08x sp=%08x owner_sp=%08x parked=%u\n",
            static_cast<unsigned long long>(frame_count()),reason,cpu.pc,cpu.r[31].w[0],cpu.r[29].w[0],
            band_lease.sp,unsigned(band_lease.parked));
    }
    band_lease = {};
    if (id) offer_authored_band({id,{},{}});
}

void observe_live_band(const Cpu &cpu, PairSeam seam) noexcept {
    const Source ram({PS2_RAM,kRamSize});
    if (seam == PairSeam::begin) {
        cancel_band(cpu,"superseded");
        const auto owner = kernel::current_incarnation();
        if (!owner.thread || !gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation ||
            (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
        auto band = g_new_game_snapshot.old_band(cpu, ram);
        if (!band) {
            static thread_local unsigned budget = 4;
            if (budget) {
                --budget;
                std::fputs("[native-new-game-band] result=source-refused\n", stderr);
            }
            return;
        }
        const unsigned scratch = band->scratch_block;
        std::unique_ptr<OldBand> owned(new (std::nothrow) OldBand(std::move(*band)));
        if (!owned) return;
        if (!++next_id) ++next_id;
        if (offer_authored_band({next_id,std::move(owned),{}}))
            band_lease = {&cpu, owner, next_id, cpu.r[29].w[0], scratch, false, {}};
    } else if (band_lease.cpu == &cpu) {
        if (seam == PairSeam::first_author_unwind && band_owner(cpu) && !band_lease.packet &&
            cpu.r[29].w[0] + 64 == band_lease.sp && g_new_game_snapshot.old_band_unwind(cpu, ram)) {
            // No authorization at a suspended scheduler PC. Only the
            // authentic 111844 return can nominate the scratch packet later.
            band_lease.parked = true;
        } else cancel_band(cpu,seam==PairSeam::first_author_unwind ? "author-unwind" :
                           seam==PairSeam::returned ? "pair-returned" : "other-unwind");
    }
}

void observe_live_band_packet(const Cpu &cpu, PairLayer layer) noexcept {
    if (band_lease.cpu != &cpu) return;
    const Source ram({PS2_RAM,kRamSize});
    if (layer != PairLayer::old || !band_owner(cpu) || cpu.r[29].w[0] != band_lease.sp || band_lease.packet ||
        (band_lease.parked && cpu.pc != 0x134724u) || !g_new_game_snapshot.old_band_return(cpu, ram, band_lease.scratch)) {
        cancel_band(cpu,"packet-source");
        return;
    }
    band_lease.packet = g_new_game_snapshot.pair_packet(cpu, ram, Source({g_spr,kScratchpadSize}), layer);
    if (!band_lease.packet || band_lease.packet->kick) cancel_band(cpu,"packet-owner");
}

void send_old_band(const Cpu &cpu) noexcept {
    if (!band_lease.packet || !band_owner(cpu)) return;
    const Source ram({PS2_RAM,kRamSize});
    const auto sp = cpu.r[29].w[0];
    const auto &packet = *band_lease.packet;
    // SDK normal GIF DMA (64-byte frame), under old 10694C (32 bytes).
    // No other SDK STR is allowed to spend the value from 134724.
    if (sp + 96 != band_lease.sp || cpu.r[31].w[0] != 0x1069cc || ram.word(sp+64+16) != 0x13472c) return;
    if (cpu.r[16].w[0] != 0x1000a000 || cpu.r[18].w[0] != packet_owner ||
        (cpu.r[2].w[0] & 0x10du) != 0x101u || cpu.r[17].w[0] != packet.dma_source() ||
        ram.word(packet_owner+48) != packet.qwc || ram.word(packet_owner+4) != packet.source ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) {
        cancel_band(cpu,"dma-owner");
        return;
    }
    offer_authored_band({band_lease.id,{},packet});
    band_lease = {};
}

void observe_live_scratch(const Cpu &cpu, PairLayer layer) noexcept {
    if (!gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation || !gif::authored_path3_boundary()) return;
    auto image = g_new_game_snapshot.scratch_image(cpu, Source({PS2_RAM,kRamSize}), layer);
    if (!image) return;
    std::unique_ptr<ScratchImage> owned(new (std::nothrow) ScratchImage(std::move(*image)));
    if (owned) offer_authored_band({0, {}, {}, std::move(owned)});
}
}
#endif

void freeze(const Cpu &cpu) {
#ifdef PS2_GPU
    if (!use_original_title() && gpu_on() && queue::active() && queue::role() == queue::Role::Emulation) {
        const bool captured=g_new_game_snapshot.freeze(cpu,Source({PS2_RAM,kRamSize}));
        if (captured && qualify_new_game_pair()) pair_source_observer=observe_live_pair;
        else if (captured && enable_new_game_band()) {
            pair_source_observer = observe_live_band;
            pair_packet_observer = observe_live_band_packet;
            old_band_dma_observer = send_old_band;
        } else if (captured) pair_image_observer = observe_live_scratch;
    }
#else
    (void)cpu;
#endif
}

void arm(const Cpu &cpu) {
#ifdef PS2_GPU
    if (!gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
    const auto frame = g_new_game_snapshot.direct(cpu, Source({PS2_RAM, kRamSize}));
    if (frame.rgb.empty()) return;
    if (!++next_id) ++next_id;
    if (!submit(NewGameOp::begin, next_id)) return;
    armed_cpu = &cpu;
    armed_sp = cpu.r[29].w[0];
    armed_page = frame.page;
    armed_id = next_id;
#else
    (void)cpu;
#endif
}

void finish(const Cpu &cpu) {
#ifdef PS2_GPU
    if (armed_cpu != &cpu || armed_sp != cpu.r[29].w[0]) return;
    armed_cpu = nullptr;
    // Recheck the owner's memory and bank after BIOS submission; the actual
    // queued GIF is checked independently against the same frozen value.
    const auto frame = g_new_game_snapshot.direct(cpu, Source({PS2_RAM, kRamSize}));
    submit(NewGameOp::finish, armed_id, frame.page == armed_page ? frame : Frame{});
#else
    (void)cpu;
#endif
}

void end(const Cpu &cpu) {
#ifdef PS2_GPU
    pair_image_observer = nullptr;
    if (pair_source_observer==observe_live_pair) {
        observe_live_pair(cpu,PairSeam::cancel);
        pair_source_observer=nullptr;
    } else if (pair_source_observer == observe_live_band) {
        cancel_band(cpu,"invocation-end");
        pair_source_observer = nullptr;
        pair_packet_observer = nullptr;
        old_band_dma_observer = nullptr;
    }
#endif
    g_new_game_snapshot.end(cpu);
}
}

namespace at1_fmv {
#ifdef PS2_GPU
void prepare_subtitle_source() noexcept {
    // Only the explicit resource manifest selects original-source subtitle art.
    try {
        subtitle_source().prepare(os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1"
            ? os::env("PS2_AT1_MOVIE_SUBTITLES") : std::string{});
    } catch (const std::exception &) {
        subtitle_source().prepare({});
    }
}

namespace {
thread_local SourceLease movie_lease;
thread_local std::uint64_t next_movie_token;

bool send_movie(FmvOp op, std::uint64_t token, Frame *frame = nullptr) try {
    auto request = std::make_shared<NativeUiRequest>();
    request->movie_op = op;
    request->movie_id = token;
    request->movie_frame = frame;
    const auto pointer = reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi, 0, 0, &pointer, sizeof pointer);
    queue::outbox().flush();
    for (auto done = request->done.load(std::memory_order_acquire); !done; done = request->done.load(std::memory_order_acquire))
        queue::wait(request->done, done);
    return request->accepted;
} catch (const std::bad_alloc &) { return false; }
}
#endif

void arm(const Cpu &c) {
#ifdef PS2_GPU
    // The same whole-transaction gate applies to every authenticated retail
    // profile. Original playback remains a bounded QA control.
    static const Playback playback = [] {
        const char *mode=std::getenv("PS2_AT1_FMV_MODE");
        if (mode && !std::strcmp(mode,"original")) return Playback::original;
        return Playback::player;
    }();
    if (playback == Playback::original || !queue::active() || queue::role() != queue::Role::Emulation || !gpu_on() ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
    const auto record=first_upload_candidate({PS2_RAM,kRamSize},c,playback);
    if (!record) return;
    if (retail_movie(record)->subtitle_only && !subtitle_source().bound(record)) return;
    movie_lease = {};
    if (!++next_movie_token) ++next_movie_token;
    if (send_movie(FmvOp::begin,next_movie_token)) movie_lease.begin(c,next_movie_token,record);
#else
    (void)c;
#endif
}

void ready(const Cpu &c) {
#ifdef PS2_GPU
    movie_lease.observe({PS2_RAM,kRamSize},c);
    if (movie_lease.frame && movie_lease.matches(c) && c.r[17].w[0] == 0)
        movie_lease.frame->subtitle_track = subtitle_source().find(*movie_lease.frame);
#else
    (void)c;
#endif
}

void finish(const Cpu &c) {
#ifdef PS2_GPU
    if (!movie_lease.matches(c)) return;
    const auto complete = c.r[17].w[0] == geometry(movie_lease.record).strips();
    send_movie(FmvOp::finish,movie_lease.id,complete && movie_lease.frame ? &*movie_lease.frame : nullptr);
    movie_lease = {};
#else
    (void)c;
#endif
}
}

#ifdef PS2_GPU
// A source draw may replace exactly one authenticated stock kick. Still
// execute every PACKED write, including the assembler's rollover below.
static bool try_source_geometry(const State &s,const Vertex *v,int count) {
    auto *claim=at1_geometry::active_kick;
    if(!claim || std::exchange(claim->consumed,true))return false;
    const auto &d=claim->draw;
    const auto &h=d.header;
    namespace ingress=motion_ingress;
    const auto family=static_cast<at1_geometry::Family>(h.family);
    const auto observed=family==at1_geometry::Family::actor ? (claim->assembled_kind==6 ? ingress::Family::actor_sprite : ingress::Family::actor_strip) :
        family==at1_geometry::Family::qmap ? ingress::Family::qmap_sprite : ingress::Family::field;
    const bool observe=d.motion_part && ingress::gs.active();
    if(observe) ingress::gs.hit(observed,ingress::Step::kick);
    if(!at1_geometry::consumer)return false;
    const auto kind=unsigned(s.prim)&7u;
    const auto prim=(s.prmodecont&1u)?s.prim:(kind|(s.prmode&~7ull));
    if(kind!=claim->assembled_kind || (prim&~7ull)!=(h.prim&~7u) ||
       h.count!=unsigned(count) || !(h.flags&at1_geometry::source_plane) ||
       (h.flags&at1_geometry::texture_write) || !at1_geometry::valid(d) ||
       ((prim&16u) && s.ctx[(prim>>9)&1u].tex0!=h.tex0))return false;
    for(int i=0;i<count;++i) {
        const auto &p=d.vertices[i];
        const auto rgba=unsigned(v[i].r)|(unsigned(v[i].g)<<8)|(unsigned(v[i].b)<<16)|(unsigned(v[i].a)<<24);
        if(p.x!=float(v[i].x)/16 || p.y!=float(v[i].y)/16 || p.z!=v[i].z || p.fog!=v[i].f || p.rgba!=rgba)
            return false;
        if((prim&0x100u) ? (p.u!=float(v[i].u) || p.v!=float(v[i].v)) :
                           (p.u!=v[i].s || p.v!=v[i].t || p.q!=v[i].q))return false;
    }
    if(observe) ingress::gs.hit(observed,ingress::Step::matched);
    const bool accepted=at1_geometry::consumer(s,d);
    if (observe && accepted) ingress::gs.hit(observed,ingress::Step::admitted);
    return accepted;
}
#endif

// Inlined into the PACKED run (write_packed_run): as a call of its own it cost the ship about 0.15 ms of the drawing thread a frame.
[[gnu::always_inline]] static inline void kick(bool draw) {
    State &s = g_state;
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    const int needed = prim == 0 ? 1 : (prim == 1 || prim == 2 || prim == 6) ? 2 : prim == 7 ? 1 : 3;
    if (s.count < needed) return;
    if (draw) {
        namespace hse = at1_scene_capture::hse_gif;
        auto *const observation=hse::active;
        [[maybe_unused]] unsigned endpoint=0;
        if(observation) [[unlikely]] {
            // CPU primitive assembly, independently of trace/raster admission.
            const auto attrs=(s.prmodecont&1u)?s.prim:s.prmode;
            endpoint=observation->kick(prim,s.queue,needed,s.ctx[(attrs>>9)&1u].tex0);
        }
        if(at1::model_transport::receiver.active()) at1::model_transport::receiver.primitive(static_cast<unsigned>(needed));
        if (trace::g_any) [[unlikely]] trace::observe_draw(s, needed);
        at1_scene_provenance::primitive(prim,s.queue,needed);
#ifdef PS2_GPU
        if (title_replay) title_replay(s, s.queue);
        else if (fmv_kick) fmv_kick(s, s.queue);
        else if (gpu_on()) {
            if (const auto *band = std::exchange(g_new_game_band_kick, nullptr); band) [[unlikely]] {
                const bool accepted = prim == 6 && needed == 2 && gpu::draw_authored_rgb24_band(s, s.queue, band->rgb);
                report_new_game_band(accepted ? "draw-replaced" : "renderer-refused", at1_new_game_transition::pair_image_messages);
                if (!accepted) gpu::draw(s, s.queue, needed);
            } else if(at1_geometry::active_kick && try_source_geometry(s,s.queue,needed)) [[unlikely]] {
                // The typed renderer owns this ordered raster, not the GS GPU path.
            } else if(endpoint) [[unlikely]] {
                const hse::RasterScope scope(observation->claim,endpoint,&s,s.queue);
                gpu::draw(s, s.queue, needed);
            } else if (prim==4 && needed==3 && (atlas_dma::active || atlas_dma::quad_kick::active)) [[unlikely]] {
                const auto attr=(s.prmodecont&1u)?s.prim:((s.prim&7u)|(s.prmode&~7ull));
                const auto *cell=atlas_dma::active;
                if(cell && (attr!=cell->attr || s.ctx[(attr>>9)&1u].tex0!=cell->tex0 || !atlas_dma::consumer))
                    cell=nullptr;
                auto *const claim=atlas_dma::quad_kick::active;
                if(const auto *endpoint=atlas_dma::quad_kick::peek(s,s.queue,needed);
                   endpoint && endpoint->source.version==scene_source::qmap_version &&
                   endpoint->source.kind==scene_source::qmap_quad && cell==atlas_dma::active &&
                   gpu::draw_native_qmap_kick(s,s.queue,needed,cell,*endpoint))
                    claim->consumed=true;
                else if(cell)atlas_dma::consumer(s,s.queue,needed,cell->cell);
                else gpu::draw(s,s.queue,needed);
            } else gpu::draw(s, s.queue, needed);
        }
#endif
        ++g_primitives;
    }
    switch (prim) {
    case 2:
        s.queue[0] = s.queue[1];
        s.count = 1;
        break;
    case 4:
        s.queue[0] = s.queue[1];
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    case 5:
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    default:
        s.count = 0;
        break;
    }
}

[[gnu::always_inline]] static inline void vertex(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint8_t f, bool draw) {
    State &s = g_state;
    if (s.count >= 3) s.count = 2;
    Vertex &v = s.queue[s.count++];
    v.x = x;
    v.y = y;
    v.z = z;
    v.f = f;
    v.r = static_cast<std::uint8_t>(s.rgbaq);
    v.g = static_cast<std::uint8_t>(s.rgbaq >> 8);
    v.b = static_cast<std::uint8_t>(s.rgbaq >> 16);
    v.a = static_cast<std::uint8_t>(s.rgbaq >> 24);
    std::uint32_t qbits = static_cast<std::uint32_t>(s.rgbaq >> 32), sbits = static_cast<std::uint32_t>(s.st), tbits = static_cast<std::uint32_t>(s.st >> 32);
    std::memcpy(&v.q, &qbits, 4);
    std::memcpy(&v.s, &sbits, 4);
    std::memcpy(&v.t, &tbits, 4);
    v.u = static_cast<std::uint32_t>(s.uv) & 0x3FFFu;
    v.v = static_cast<std::uint32_t>(s.uv >> 16) & 0x3FFFu;
    kick(draw);
}

static const char *const g_gsseq = std::getenv("PS2_TRACE_GSSEQ");

void write(std::uint32_t reg, std::uint64_t value) {
    State &s = g_state;
    ++g_writes[reg & 127u];
    constexpr std::uint64_t kVertexRegs = (1ull << 0x01) | (1ull << 0x02) | (1ull << 0x03) | (1ull << 0x04) | (1ull << 0x05) | (1ull << 0x0A) | (1ull << 0x0C) | (1ull << 0x0D);
    if (reg >= 64 || !((kVertexRegs >> reg) & 1u)) ++g_setup_generation;
    if (g_gsseq) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(g_gsseq, nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(value));
    }
    switch (reg) {
    case 0x00:
        s.prim = value;
        s.count = 0;
        break;
    case 0x01: s.rgbaq = value; break;
    case 0x02: s.st = value; break;
    case 0x03: s.uv = value; break;
    case 0x04: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), true); break;
    case 0x05: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), true); break;
    case 0x06: case 0x07:
        s.ctx[reg - 6].tex0 = value;
        load_clut(value);
        break;
    case 0x08: case 0x09: s.ctx[reg - 8].clamp = value; break;
    case 0x0A: s.fog = value; break;
    case 0x0C: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), false); break;
    case 0x0D: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), false); break;
    case 0x14: case 0x15: s.ctx[reg - 0x14].tex1 = value; break;
    case 0x16: case 0x17: {
        Context &c = s.ctx[reg - 0x16];
        const std::uint64_t mask = 0xFFFFFFE0'03F00000ull;
        c.tex0 = (c.tex0 & ~mask) | (value & mask);
        load_clut(c.tex0);
        break;
    }
    case 0x18: case 0x19: s.ctx[reg - 0x18].xyoffset = value; break;
    case 0x1A: s.prmodecont = value; break;
    case 0x1B: s.prmode = value; break;
    case 0x1C: s.texclut = value; break;
    case 0x22: s.scanmsk = value; break;
    case 0x34: case 0x35: s.ctx[reg - 0x34].miptbp1 = value; break;
    case 0x36: case 0x37: s.ctx[reg - 0x36].miptbp2 = value; break;
    case 0x3B: s.texa = value; break;
    case 0x3D: s.fogcol = value; break;
    case 0x3F:
#ifdef PS2_GPU
        if (gpu_on()) gpu::texflush();
#endif
        break;
    case 0x40: case 0x41: s.ctx[reg - 0x40].scissor = value; break;
    case 0x42: case 0x43: s.ctx[reg - 0x42].alpha = value; break;
    case 0x44: s.dimx = value; break;
    case 0x45: s.dthe = value; break;
    case 0x46: s.colclamp = value; break;
    case 0x47: case 0x48: s.ctx[reg - 0x47].test = value; break;
    case 0x49: s.pabe = value; break;
    case 0x4A: case 0x4B: s.ctx[reg - 0x4A].fba = value; break;
    case 0x4C: case 0x4D: s.ctx[reg - 0x4C].frame = value; break;
    case 0x4E: case 0x4F: s.ctx[reg - 0x4E].zbuf = value; break;
    case 0x50: s.bitbltbuf = value; break;
    case 0x51: s.trxpos = value; break;
    case 0x52: s.trxreg = value; break;
    case 0x53:
        if (trace_display()) {
            std::fprintf(stderr, "[gs] trx dir %llu buf 0x%016llX pos 0x%016llX reg 0x%016llX\n", static_cast<unsigned long long>(value & 3u),
                         static_cast<unsigned long long>(s.bitbltbuf), static_cast<unsigned long long>(s.trxpos), static_cast<unsigned long long>(s.trxreg));
        }
        trace::transfer(s, value);
        s.trxdir = value;
        g_transfer = Transfer{};
        g_carried = 0;
#ifdef PS2_GPU
        if (gpu_on() && !title_replay && !g_new_game_replay) {
            if ((value & 3u) == 0) gpu::image_begin(s);
            else if ((value & 3u) == 2) gpu::local_copy(s);
            else if ((value & 3u) == 1) download_source(s);
        }
#endif
        if ((value & 3u) == 0) g_transfer.active = true;
        else if ((value & 3u) == 1) g_transfer.active = true;
        break;
    case 0x54:
        feed_image(reinterpret_cast<const std::uint8_t *>(&value), 8);
        break;
    case 0x60: case 0x61: case 0x62:
        if (!queue::active()) signal(reg, value);
        break;
    default:
        break;
    }
}

// A game that counts FINISH events (Metal Gear Solid 3) would lose those that land while CSR.FINISH is still set from the one
// before: they merge into one. So a FINISH that arrives with the bit set waits and is raised, one by one, as the game clears the
// bit (follows upstream 75ccb0b, where the FINISH is raised at the write itself).
static bool trace_finish() {
    static const bool on = !ps2::os::env("PS2_TRACE_FINISH").empty();   // debugging: one line for every FINISH event and every write to CSR
    return on;
}

void raise_finish() {
    if (trace_finish()) std::fprintf(stderr, "[gs] FINISH event f%llu csr %llX imr %llX pending %u\n", static_cast<unsigned long long>(frame_count()),
                                     static_cast<unsigned long long>(g_csr), static_cast<unsigned long long>(g_imr), g_finish_pending);
    if (g_csr & 2u) ++g_finish_pending;
    else raise(2);
    if (g_finish_queued) {
        --g_finish_queued;
        schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
    }
}

void signal(std::uint32_t reg, std::uint64_t value) {
    const std::uint32_t mask = static_cast<std::uint32_t>(value >> 32), id = static_cast<std::uint32_t>(value);
    switch (reg) {
    case 0x60:
        g_siglblid = (g_siglblid & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        raise(1);
        break;
    case 0x61:
        // The GS only gets to FINISH after it has drawn what came before, so it must not be visible the
        // moment the DMA starts: ps2sdk's graph_wait_vsync writes CSR back right after starting the DMA,
        // and a FINISH that is already set would be wiped before draw_wait_finish ever sees it.
        // The scheduler keeps one event per id, so a second FINISH written before the first has fired would replace it and one event
        // would be lost; a game that counts them (Metal Gear Solid 3 sends three in a row and waits for all three) then waits for ever.
        // The later ones wait in g_finish_queued and follow one kFinishDelay apart.
        if (scheduled_at(hw::kEventGsFinish) != UINT64_MAX) {
            ++g_finish_queued;
            if (trace_finish()) std::fprintf(stderr, "[gs] FINISH write f%llu queued behind an earlier one (%u waiting)\n",
                                             static_cast<unsigned long long>(frame_count()), g_finish_queued);
        } else schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
        break;
    case 0x62: {
        const std::uint64_t label = (g_siglblid >> 32 & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        g_siglblid = (g_siglblid & 0xFFFFFFFFull) | (label << 32);
        break;
    }
    default: break;
    }
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q);

// The register writes of the PACKED mode that make up almost every shape (colour, texture coordinates, vertices) go straight to the code that
// stores them; write() would unpack the vertex words into one 64-bit value just for vertex() to take them apart again. It counts the register
// in g_writes (statistics) and does not change g_setup_generation for these registers, as write() does. The rest, and everything while
// PS2_TRACE_GSSEQ prints the writes, goes the old way.
[[gnu::always_inline]] static inline void packed_one(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    switch (reg) {
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0C : 0x04];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, (q.w[2] >> 4) & 0xFFFFFFu, static_cast<std::uint8_t>((q.w[3] >> 4) & 0xFFu), !adc);
        break;
    }
    case 0x5: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0D : 0x05];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, q.w[2], static_cast<std::uint8_t>(s.fog >> 56), !adc);
        break;
    }
    default: write_packed_generic(reg, q); break;
    }
}

// The native renderer replaces pixels, not persistent GS register/vertex state.
// Trace modes keep the original packet so register and primitive trace ordering
// is never approximated. Retirement cannot refuse or call back into the guest;
// a fatal renderer/CLUT allocation failure must not replay the original draw.
namespace {
bool native_sprite_ready() { return !g_gsseq && !trace::g_any; }
void retire_native_sprite(const at1::native_ui::Canvas &canvas) {
    const auto &t=canvas.sprite_tail;
    const auto xyz=[&](unsigned x,unsigned y) {
        return std::uint64_t(x+1728*16) | (std::uint64_t(y+1824*16)<<16) | (std::uint64_t(t.depth)<<32);
    };
    g_state.q=1.0f; // actual GIF tag boundary, including REGLIST
    write(0x00,0x146); // explicit PRIM owner resets the old vertex count
    write(0x01,0xffffffu|(std::uint64_t(t.opacity)<<24));
    write(0x0d,xyz(t.x0,t.y0)); // real vertex/kick owner, draw=false
    write(0x0d,xyz(t.x1,t.y1));
    // Account for the omitted repeated writes/draws, not the two XYZ3 used
    // solely to retire state. The packet wrote PRIM once per span.
    g_writes[0x00]+=t.spans-1;
    g_setup_generation+=t.spans-1;
    g_writes[0x0d]-=2;
    g_writes[0x05]+=2*t.spans;
    g_writes[0x01]+=t.spans-1;
    g_primitives+=t.spans;
}
void retire_native_texture(const at1::native_ui::Canvas &canvas) {
    const auto &t = canvas.texture_tail;
    g_state.q = 1.0f; // original REGLIST tag boundary
    write(0x00, 0x156);
    write(0x06, t.tex0); // native admission proved any palette read disjoint from the canvas
    write(0x01, t.rgbaq);
    write(0x03, t.uv0);
    write(0x0d, t.xyz0);
    write(0x03, t.uv1);
    write(0x0d, t.xyz1);
    write(0x0f, 0); // actual eighth REGLIST descriptor; counts as setup write
    g_writes[0x0d] -= 2;
    g_writes[0x05] += 2;
    ++g_primitives;
}
void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {
    // Distinct source packets, in list order. Only XYZ kicks are suppressed:
    // ALPHA, PRIM, TEX0/CLD, RGBAQ, NOP, Q boundaries and vertex queues retain
    // their real owners. A sign's NOP follows its vertices. The numeric
    // header has NREG=3: its fourth word is padding, never a NOP write.
    for (unsigned i=0;i<draw.run_count;++i) {
        const auto &run=draw.runs[i];
        if (run.numeric) {
            g_state.q=1.f;
            write(0x42,0x44);
        }
        g_state.q=1.f;
        write(0x00,0x156);
        write(0x06,run.tex0);
        write(0x01,run.rgbaq);
        if (run.numeric) g_state.q=1.f;
        for (unsigned j=0;j<run.count;++j) {
            const auto &s=run.sprites[j];
            write(0x03,s.uv0);write(0x0d,s.xyz0);
            write(0x03,s.uv1);write(0x0d,s.xyz1);
        }
        if (!run.numeric) write(0x0f,0);
        g_writes[0x0d]-=2*run.count;
        g_writes[0x05]+=2*run.count;
        g_primitives+=run.count;
    }
}
}

void write_packed(std::uint32_t reg, const Reg128 &q) {
    if (g_gsseq) [[unlikely]] {
        write_packed_generic(reg, q);
        return;
    }
    packed_one(reg, q);
}

// `count` qwords of PACKED data in a row, the first for descriptor `reg` of `regs` (`nreg` of them): the same writes in the same order as
// write_packed for each one, but one call for the run instead of one per qword. On the God of War ship (about 53,000 small triangles a
// frame, nine qwords each) the calls, the trace check and the reloads around them took about 0.3 ms of the drawing thread a frame.
void write_packed_run(const std::uint8_t *data, std::uint32_t count, std::uint64_t regs, std::uint32_t nreg, std::uint32_t reg) {
    for (std::uint32_t k = 0; k < count; ++k) {
        Reg128 q;
        std::memcpy(&q, data + static_cast<std::size_t>(k) * 16, 16);
        const std::uint32_t r = static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu;
        if (g_gsseq) [[unlikely]] write_packed_generic(r, q);
        else packed_one(r, q);
        if (++reg >= nreg) reg = 0;
    }
}

#ifdef PS2_GPU
static bool native_geometry_slot_available() {
    return !g_gsseq && !trace::g_any && !title_replay && !fmv_kick && !g_new_game_band_kick &&
        !at1_geometry::active_kick && !at1_scene_capture::hse_gif::active &&
        !at1::model_transport::receiver.active() && !at1_scene_provenance::active.claim &&
        !motion_ingress::gs.active();
}
#endif

bool draw_path1_untextured_triangles(const std::uint8_t *data,unsigned corners) {
#ifdef PS2_GPU
    auto &s=g_state;
    if(!corners || corners%3 || s.count || s.prim!=3u || (s.prmodecont&1u) ||
       (s.prmode&~0x40ull) || !gpu_on() || !native_geometry_slot_available()) return false;

    // The material has already been applied by A+D in GIF order. Feed
    // complete typed triangles to the existing ordered raster recorder.
    // ADC belongs to the last corner of each independent triangle; rejected
    // triangles still leave the exact final FIFO/register tail and counters.
    const auto uv=static_cast<std::uint32_t>(s.uv);
    for(unsigned i=0;i<corners;i+=3,data+=144) {
        std::array<std::uint32_t,3> fog;
        for(unsigned j=0;j<3;++j) {
            std::memcpy(&fog[j],data+48*j+44,4);
            ++g_writes[(fog[j]&0x8000u) ? 0x0c : 0x04];
        }
        const bool draw=!(fog[2]&0x8000u);
        if(!draw && i+3<corners) continue;
        for(unsigned j=0;j<3;++j) {
            Reg128 st,rgba,xyz;
            std::memcpy(&st,data+48*j,16);
            std::memcpy(&rgba,data+48*j+16,16);
            std::memcpy(&xyz,data+48*j+32,16);
            auto &v=s.queue[j];
            v.x=xyz.w[0]&65535u;v.y=xyz.w[1]&65535u;v.z=(xyz.w[2]>>4)&0xffffffu;
            v.r=rgba.w[0]&255u;v.g=rgba.w[1]&255u;v.b=rgba.w[2]&255u;v.a=rgba.w[3]&255u;
            v.f=(fog[j]>>4)&255u;
            v.s=std::bit_cast<float>(st.w[0]);v.t=std::bit_cast<float>(st.w[1]);v.q=std::bit_cast<float>(st.w[2]);
            v.u=uv&0x3fffu;v.v=(uv>>16)&0x3fffu;
            if(j==2) {
                s.st=st.d[0];
                s.q=v.q;
                s.rgbaq=std::uint64_t(v.r)|(std::uint64_t(v.g)<<8)|(std::uint64_t(v.b)<<16)|
                         (std::uint64_t(v.a)<<24)|(std::uint64_t(st.w[2])<<32);
            }
        }
        if(draw) {
            s.count=3;
            gpu::draw(s,s.queue,3);
            ++g_primitives;
            s.count=0;
        }
    }
    return true;
#else
    (void)data;
    (void)corners;
    return false;
#endif
}

// The bound RECT already contains exact XY, UV, Z and color.
// Apply the live material once at the actual tag boundary, then give its
// native draw to the same ordered planner. Only the final guest FIFO and
// registers remain on success; refusal executes the original XYZF2 once.
void write_atlas_rectangle(const std::uint8_t *data,unsigned ctx,const at1_geometry::Draw &source) {
    const auto regs=atlas_dma::rect_regs(ctx);
#ifdef PS2_GPU
    auto &s=g_state;
    const auto attr=(s.prmodecont&1u)?s.prim:((s.prim&7u)|(s.prmode&~7ull));
    if(gpu_on() && !s.count && s.q==1.f && attr==source.header.prim &&
       at1_geometry::consumer && native_geometry_slot_available()) {
        s.rgbaq=source.vertices[0].rgba|(std::uint64_t{0x3f800000}<<32);
        write(0x06u+ctx,source.header.tex0); // this also owns the ordered CLD
        if(at1_geometry::consumer(s,source)) {
            for(unsigned i=0;i<2;++i) {
                const auto &p=source.vertices[i];
                auto &v=s.queue[i];
                v.x=unsigned(p.x*16.f);v.y=unsigned(p.y*16.f);v.z=p.z;v.f=p.fog;
                v.r=p.rgba&255u;v.g=(p.rgba>>8)&255u;v.b=(p.rgba>>16)&255u;v.a=p.rgba>>24;
                v.q=1.f;v.s=std::bit_cast<float>(std::uint32_t(s.st));
                v.t=std::bit_cast<float>(std::uint32_t(s.st>>32));
                v.u=unsigned(p.u);v.v=unsigned(p.v);
            }
            s.uv=s.queue[1].u|(s.queue[1].v<<16);
            g_writes[0x04]+=2;
            ++g_primitives;
            return;
        }
        // Material and CLUT are already final. The vertex-only tail is the
        // original fallback; it must not call the same rejected owner again.
        write_packed_run(data+32,4,regs,6,2);
        return;
    }
#endif
    const at1_geometry::KickScope scope(source);
    write_packed_run(data,6,regs,6,0);
}

// Only the authenticated complete Qmap quad reaches here. Keep the normal
// GS material/CLUT owner. Native takes a whole supported strip; the fixed
// packet layout remains the exact per-kick fallback for refused sources.
void write_atlas_quad(const std::uint8_t *data, unsigned ctx, const atlas_dma::Proof &proof) {
    const auto put=[&]<unsigned Reg>(unsigned index) {
        Reg128 q;
        std::memcpy(&q,data+16*index,16);
        if (g_gsseq) [[unlikely]] write_packed_generic(Reg,q);
        else packed_one(Reg,q);
    };
    put.template operator()<0x1>(0);
    if (ctx) put.template operator()<0x7>(1);
    else put.template operator()<0x6>(1);
    const atlas_dma::Kick cell{proof.cell,atlas_dma::word<std::uint64_t>(data+16),0x174u|(ctx<<9)};
#ifdef PS2_GPU
    auto &s=g_state;
    if(gpu_on() && !s.count && s.q==1.f && native_geometry_slot_available() &&
       proof.motion.part && atlas_dma::current(proof.motion.lifetime>>32)) {
        Vertex vertices[4]{};
        bool complete=true;
        for(unsigned i=0;i<4;++i) {
            using atlas_dma::word;
            const auto *uv=data+32+32*i,*xyz=uv+16;
            const auto fog=word<std::uint32_t>(xyz+12);
            complete&=(fog&0x8000u)==0;
            auto &v=vertices[i];
            v.x=word<std::uint16_t>(xyz);v.y=word<std::uint16_t>(xyz+4);
            v.z=(word<std::uint32_t>(xyz+8)>>4)&0xffffffu;v.f=(fog>>4)&255u;
            v.u=word<std::uint16_t>(uv)&0x3fffu;v.v=word<std::uint16_t>(uv+4)&0x3fffu;
            v.r=data[0];v.g=data[4];v.b=data[8];v.a=data[12];v.q=1.f;
            v.s=std::bit_cast<float>(std::uint32_t(s.st));
            v.t=std::bit_cast<float>(std::uint32_t(s.st>>32));
        }
        if(complete && gpu::replace_native_qmap_quad(s,vertices,proof.apron?&cell:nullptr,proof)) {
            // The actual strip leaves vertices 2 and 3 live; the scratch
            // slot still contains vertex 3 for the next GS operation.
            s.queue[0]=vertices[2];s.queue[1]=s.queue[2]=vertices[3];s.count=2;
            s.uv=vertices[3].u|(vertices[3].v<<16);
            g_writes[0x04]+=4;g_primitives+=2;
            return;
        }
    }
#endif
    for (unsigned corner=0;corner<2;++corner) {
        const auto i=2+2*corner;
        put.template operator()<0x3>(i);
        put.template operator()<0x4>(i+1);
    }
    atlas_dma::quad_kick::Packet tracked(proof,data);
    for (unsigned corner=2;corner<4;++corner) {
        const auto i=2+2*corner;
        put.template operator()<0x3>(i);
        const atlas_dma::quad_kick::Armed armed(tracked,corner-2);
        if (proof.apron) {
            const atlas_dma::Scope apron(cell);
            put.template operator()<0x4>(i+1);
        } else put.template operator()<0x4>(i+1);
    }
}

namespace {
namespace field=at1_backdrop::field_motion;
#ifdef PS2_GPU
// One complete field tag has already decoded XYZ/STQ/RGBA. The
// specialized assembler never unpacks the same vertex through GS registers.
void field_vertex_registers(State &s,const at1_geometry::Vertex &v) {
    const auto bits=[](float value){return std::bit_cast<std::uint32_t>(value);};
    s.st=std::uint64_t(bits(v.u)) | (std::uint64_t(bits(v.v))<<32);
    s.q=v.q;
    s.rgbaq=v.rgba | (std::uint64_t(bits(v.q))<<32);
}
void field_fifo_vertex(Vertex &out,const State &s,const at1_geometry::Vertex &v) {
    out.x=unsigned(v.x*16.f);out.y=unsigned(v.y*16.f);out.z=v.z;
    out.f=static_cast<std::uint8_t>(s.fog>>56);
    out.r=v.rgba&255u;out.g=(v.rgba>>8)&255u;out.b=(v.rgba>>16)&255u;out.a=v.rgba>>24;
    out.s=v.u;out.t=v.v;out.q=v.q;
    // FST is off for this tag, but the real FIFO still retains live UV.
    out.u=static_cast<std::uint32_t>(s.uv)&0x3fffu;
    out.v=static_cast<std::uint32_t>(s.uv>>16)&0x3fffu;
}
void write_typed_field_vertex(const at1_geometry::Vertex &v) {
    auto &s=g_state;
    field_vertex_registers(s,v);
    ++g_writes[0x05];
    if(s.count>=3)s.count=2;
    field_fifo_vertex(s.queue[s.count++],s,v);
    kick(true);
}

// The raster owner has committed the complete fan in order. Only the first
// and last vertices survive its stock assembler; queue[2] still contains
// the last submitted vertex. Preserve that tail without feeding N kicks.
void finish_typed_field_fan(const at1_geometry::Draw &fan) {
    auto &s=g_state;
    const auto &tail=fan.vertices[fan.header.count-1];
    field_vertex_registers(s,tail);
    field_fifo_vertex(s.queue[0],s,fan.vertices[0]);
    field_fifo_vertex(s.queue[2],s,tail);
    s.queue[1]=s.queue[2];
    s.count=2;
    g_writes[0x05]+=fan.header.count;
    g_primitives+=fan.header.count-2;
}
#endif
void write_field_fan_impl(const std::uint8_t *data,unsigned corners,bool reflect,const field::Tag *id) {
#ifdef PS2_GPU
    const auto &s = g_state;
    const auto attr = s.prmodecont & 1u ? s.prim : (s.prim & 7u) | (s.prmode & ~7ull);
    const auto &ctx = s.ctx[(attr >> 9) & 1u];
    const bool starting = gpu_on() && !s.count && (attr & 0x117u) == 0x15u;
    bool typed=starting && id && corners>=3 && corners<=field::max_corners &&
        at1_geometry::consumer && ctx.tex0==id->tex0;
    const unsigned origin=ctx.xyoffset&65535u;
    const bool extend=reflect && starting && (ctx.scissor&0xffffffffu)==(639u<<16) &&
                      ((ctx.frame>>16)&63u)==10u;
    bool qualified=typed || (extend && !id && at1_geometry::consumer);
    bool all_non_adc=true;
    std::array<at1_geometry::Vertex,field::max_corners> expected{};
    if(qualified) for(unsigned i=0;i<corners;++i) {
        Reg128 st,rgba,xyz;
        std::memcpy(&st,data+i*48,16);
        std::memcpy(&rgba,data+i*48+16,16);
        std::memcpy(&xyz,data+i*48+32,16);
        auto &p=expected[i];
        p={float(xyz.w[0]&65535u)/16.f,float(xyz.w[1]&65535u)/16.f,xyz.w[2],
           (rgba.w[0]&255u)|((rgba.w[1]&255u)<<8)|((rgba.w[2]&255u)<<16)|((rgba.w[3]&255u)<<24),
           std::bit_cast<float>(st.w[0]),std::bit_cast<float>(st.w[1]),std::bit_cast<float>(st.w[2]),
           unsigned(s.fog>>56)};
        all_non_adc &= !(xyz.w[3]&0x8000u);
        if(!std::isfinite(p.u)||!std::isfinite(p.v)||!std::isfinite(p.q)||p.q<=0.f) {typed=qualified=false;break;}
    }
    std::optional<at1_geometry::Draw> field_draw;
    if(typed) {
        auto &draw=field_draw.emplace();
        const auto layer=id->layer==field::Layer::floor ? at1_geometry::Family::floor :
                         id->layer==field::Layer::decor ? at1_geometry::Family::decor : at1_geometry::Family::backdrop;
        draw.header={unsigned((attr&~7ull)|3u),id->tex0,id->scale,at1_geometry::world|at1_geometry::source_plane,
                     3,unsigned(layer),{}};
        draw.motion_lifetime=id->life;
        const bool ordinary=id->layer==field::Layer::floor ||
            (id->layer==field::Layer::decor && corners==4);
        if(ordinary && id->life && !reflect && all_non_adc && native_geometry_slot_available()) {
            draw.header.prim=unsigned(attr);
            draw.header.count=corners;
            draw.motion_part=field::part(*id,0);
            std::copy_n(expected.begin(),corners,draw.vertices.begin());
            if(gpu::replace_native_field_fan(s,draw)) {
                finish_typed_field_fan(draw);
                return;
            }
            // No raster was recorded. Leave all register and kick state for
            // the ordinary path, including the authenticated per-kick owner.
            draw.header.prim=unsigned((attr&~7ull)|3u);
            draw.header.count=3;
        }
    }
    if(qualified && extend && all_non_adc && native_geometry_slot_available() &&
       (!id || (id->layer==field::Layer::backdrop && id->life))) {
        // The ordered renderer supplies the drawable scale for the unmarked
        // stock panorama; only marked commands own persistent motion keys.
        auto &draw=field_draw ? *field_draw : field_draw.emplace();
        draw.header={unsigned(attr),ctx.tex0,id?id->scale:1.f,
                     at1_geometry::world|at1_geometry::source_plane,4,
                     unsigned(at1_geometry::Family::backdrop),{}};
        draw.motion_part=id?field::part(*id,0):0;
        draw.motion_lifetime=id?id->life:0;
        std::copy_n(expected.begin(),4,draw.vertices.begin());
        if(gpu::replace_native_field_fan(s,draw,true)) {
            finish_typed_field_fan(draw);
            return;
        }
        draw.header.prim=unsigned((attr&~7ull)|3u);
        draw.header.count=3;
    }
    const auto triangle=[&](unsigned ordinal,const at1_geometry::Vertex &a,const at1_geometry::Vertex &b,
                            const at1_geometry::Vertex &c) -> const at1_geometry::Draw & {
        auto &draw=*field_draw;
        draw.motion_part=field::part(*id,ordinal);
        draw.vertices[0]=a;draw.vertices[1]=b;draw.vertices[2]=c;
        return draw;
    };
    if (typed || extend) {
        std::array<Vertex, 4> v;
        const bool direct=typed && all_non_adc && !g_gsseq;
        const auto write_corner=[&](unsigned i) {
            if (direct) write_typed_field_vertex(expected[i]);
            else write_packed_run(data+i*48,3,0x512,3,0);
        };
        for (unsigned i = 0; i < corners; ++i) {
            if(typed && i>=2) {
                const auto &d=triangle(i-2,expected[0],expected[i-1],expected[i]);
                const at1_geometry::KickScope scope(d,5u);
                write_corner(i);
            } else write_corner(i);
            if(extend) v[i]=s.queue[i!=0];
        }
        if(!extend) return;
        // Only a non-degenerate rectangle strictly beyond the canonical
        // left edge can contribute the extra wide draw.
        if(!at1_backdrop::reflect_left({v[0].x,v[1].x,v[2].x,v[3].x},
                                      {v[0].y,v[1].y,v[2].y,v[3].y},origin))return;
        const auto edge=v[0].x;
        for (auto &p : v) {
            if (!std::isfinite(p.q) || p.q <= 0.f || !std::isfinite(p.s) || !std::isfinite(p.t)) return;
            p.x = 2u*edge - p.x;
        }
        const auto reflected=[&](unsigned i) {
            const Vertex vertices[]{v[0],v[i-1],v[i]};
            if(typed) {
                auto a=expected[0],b=expected[i-1],c=expected[i];
                a.x=float(vertices[0].x)/16.f;b.x=float(vertices[1].x)/16.f;c.x=float(vertices[2].x)/16.f;
                const auto &d=triangle(8+i-2,a,b,c);
                const at1_geometry::KickScope scope(d,5u);
                if(try_source_geometry(s,vertices,3)) return;
            }
            gpu::draw(s,vertices,3);
        };
        reflected(2);reflected(3);
        return;
    }
#else
    (void)reflect;(void)id;
#endif
    write_packed_run(data,3*corners,0x512,3,0);
}
} // namespace
void write_backdrop_fan(const std::uint8_t *data) {
    write_field_fan_impl(data,4,true,nullptr);
}
void write_field_fan(const std::uint8_t *data,unsigned corners,bool reflect,const field::Tag &id) {
    write_field_fan_impl(data,corners,reflect,&id);
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    static const char *const seq = std::getenv("PS2_TRACE_GSSEQ");
    if (seq) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(seq, nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(q.d[0]));
    }
    switch (reg) {
    case 0x0: write(0x00, q.d[0] & 0x7FFu); break;
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                                (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                                (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56);
        write(((q.d[1] >> 47) & 1u) ? 0x0C : 0x04, v);
        break;
    }
    case 0x5: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32);
        write(((q.d[1] >> 47) & 1u) ? 0x0D : 0x05, v);
        break;
    }
    case 0xA: s.fog = static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56; break;
    case 0xC: write(0x0C, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                              (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                              (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56)); break;
    case 0xD: write(0x0D, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32)); break;
    case 0xE: write(static_cast<std::uint32_t>(q.d[1] & 0xFFu), q.d[0]); break;
    case 0xF: break;
    default: write(reg, q.d[0]); break;
    }
}

void write_image(const std::uint8_t *data, std::uint32_t qwords) { feed_image(data, static_cast<std::size_t>(qwords) * 16); }

std::atomic<std::uint32_t> g_downloads{0};

void read_image(std::uint8_t *data, std::uint32_t qwords) {
    const auto profile = rb::config.on ? rb::token(frames_run(), rb::EE) : rb::Token{};
    rb::add(profile, rb::ee_read);
    rb::add(profile, rb::qwords, qwords);
    rb::add(profile, rb::fifo_bytes, std::uint64_t(qwords) * 16);

    if (!queue::active()) {
        rb::add(profile, rb::ee_direct);
        if (rb::config.on) rb::render_boundary(frames_run());
        render_read_image(data, qwords);
        return;
    }
    DownloadKey key = g_shadow;
    key.qwords = qwords;
    g_shadow.offset += qwords * 16;
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    // A depth buffer is always read as it is now: a game that reads its depth and writes it back (Digital Devil Saga does it in
    // every frame) would otherwise put the depth of the frame before back and draw against it (lights that are tested against
    // the ceiling go missing while the camera moves).
    const std::uint32_t spsm = static_cast<std::uint32_t>(key.buf >> 24) & 0x3Fu;
    const bool depth = spsm == PSMZ32 || spsm == PSMZ24 || spsm == PSMZ16 || spsm == PSMZ16S;
    if (depth) rb::add(profile, rb::ee_depth);
    if (!depth) {
        std::lock_guard lock(g_cache_mutex);
        const auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
        if (it != g_download_cache.end() && it->data.size() == bytes && frames_run() - it->frame <= kCacheFrames) {
            std::memcpy(data, it->data.data(), bytes);
            it->used = ++g_cache_clock;
            it->frame = frames_run();
            rb::add(profile, rb::ee_cache_hit);
            queue::post(queue::kDownloadAsync, qwords, 0, &key, sizeof key);
            return;
        }
    }
    const std::uint32_t seen = g_downloads.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(data);
    rb::add(profile, rb::ee_barrier);
    const auto posted = rb::clock_ns(profile);
    queue::post(queue::kDownload, qwords, 0, &target, sizeof target);
    while (g_downloads.load() == seen) queue::wait(g_downloads, seen);
    rb::elapsed(profile, rb::ee_post_wake_ns, posted);
    remember(key, data, bytes);
}

void note_transfer(std::uint32_t reg, std::uint64_t value) {
    switch (reg) {
    case 0x50: g_shadow.buf = value; break;
    case 0x51: g_shadow.pos = value; break;
    case 0x52: g_shadow.reg = value; break;
    default: g_shadow.offset = 0; break;
    }
}

void render_read_image(std::uint8_t *data, std::uint32_t qwords) {
    const auto profile = rb::render_token();
    rb::Scope packing(profile, rb::render_pack_ns);
    rb::add(profile, rb::qwords, qwords);
    rb::add(profile, rb::fifo_bytes, std::uint64_t(qwords) * 16);

    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    std::memset(data, 0, bytes);
    if (!g_transfer.active || (g_state.trxdir & 3u) != 1) return;
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    const std::uint32_t bits = bits_per_pixel(spsm);
    auto next = [&]() {
        const std::uint32_t v = read_pixel(spsm, sbp, sbw, (ssax + g_transfer.x) & 0x7FFu, (ssay + g_transfer.y) & 0x7FFu);
        if (++g_transfer.x >= rrw) {
            g_transfer.x = 0;
            if (++g_transfer.y >= rrh) g_transfer.active = false;
        }
        return v;
    };
    if (bits == 24) {
        std::size_t i = 0;
        for (; i < bytes && (g_transfer.active || g_carried); ++i) {
            if (!g_carried) {
                const std::uint32_t v = next();
                g_carry[0] = static_cast<std::uint8_t>(v);
                g_carry[1] = static_cast<std::uint8_t>(v >> 8);
                g_carry[2] = static_cast<std::uint8_t>(v >> 16);
                g_carried = 3;
            }
            data[i] = g_carry[3 - g_carried--];
        }
        rb::add(profile, rb::packed_bytes, i);
        return;
    }
    std::size_t bit = 0;
    for (; bit + bits <= bytes * 8 && g_transfer.active; bit += bits) {
        const std::uint32_t v = next();
        if (bits == 4) data[bit / 8] |= static_cast<std::uint8_t>((v & 15u) << (bit & 4));
        else std::memcpy(data + bit / 8, &v, bits / 8);
    }
    rb::add(profile, rb::packed_bytes, (bit + 7) / 8);
}

std::uint64_t read_privileged(std::uint32_t address) {
    switch (address & 0x1FFFu) {
    case 0x1000: return g_csr | (g_odd_field ? 0x2000u : 0u);
    case 0x1010: return g_imr;
    case 0x1040: return g_busdir;
    case 0x1080: return g_siglblid;
    default: return 0;
    }
}

void write_privileged(std::uint32_t address, std::uint64_t value) {
    switch (address & 0x1FF0u) {
    case 0x0000:
        if (trace_display() && value != g_pmode) std::fprintf(stderr, "[gs] pmode 0x%llX\n", static_cast<unsigned long long>(value));
        g_pmode = value;
        break;
    case 0x0010: g_smode1 = value; break;
    case 0x0020:
        if (trace_display() && value != g_smode2) std::fprintf(stderr, "[gs] smode2 0x%llX\n", static_cast<unsigned long long>(value));
        g_smode2 = value;
        break;
    case 0x0030: g_srfsh = value; break;
    case 0x0040: g_synch1 = value; break;
    case 0x0050: g_synch2 = value; break;
    case 0x0060: g_syncv = value; break;
    case 0x0070:
        if (value != g_dispfb[0]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb1 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture();  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[0] = value;
        break;
    case 0x0080:
        if (trace_display() && value != g_display[0]) std::fprintf(stderr, "[gs] display1 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[0] = value;
        break;
    case 0x0090:
        if (value != g_dispfb[1]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb2 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture();  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[1] = value;
        break;
    case 0x00A0:
        if (trace_display() && value != g_display[1]) std::fprintf(stderr, "[gs] display2 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[1] = value;
        break;
    case 0x00B0: g_extbuf = value; break;
    case 0x00C0: g_extdata = value; break;
    case 0x00D0: g_extwrite = value; break;
    case 0x00E0: g_bgcolor = value; break;
    case 0x1000:
        if (trace_finish()) std::fprintf(stderr, "[gs] CSR write %llX f%llu csr %llX pending %u\n", static_cast<unsigned long long>(value),
                                         static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(g_csr), g_finish_pending);
        g_csr &= ~(value & 0x1Fu);
        if ((value & 2u) && g_finish_pending) {
            --g_finish_pending;
            raise(2);
        }
        if (value & 0x200u) {
            g_finish_pending = 0;
            g_finish_queued = 0;
            g_csr = 0x551B4000ull;
            // Invalidate before enqueue: held/queued claims must not cross
            // CSR reset, and valid post-reset traffic keeps its new epoch.
            at1_scene_capture::reset_battle_hse();
            q38_source::invalidate();
            if (queue::active()) queue::post(queue::kSoftReset, 0, 0, nullptr, 0);
            else soft_reset();
        }
        break;
    case 0x1010:
        g_imr = value;
        if (g_csr & ~(g_imr >> 8) & 0x1Fu) hw::intc_raise(0);
        break;
    case 0x1040: g_busdir = value; break;
    case 0x1080: g_siglblid = value; break;
    default: break;
    }
}

void vblank(bool start) {
    if (start) {
        g_odd_field = !g_odd_field;
        raise(8);
        const auto frame=frame_count();
        motion_ingress::ee.turn(motion_ingress::range(),frame,"ee");
        if (queue::active()) queue::post(queue::kVblank, static_cast<std::uint32_t>(frame), 0, nullptr, 0);
        else {
            motion_ingress::gs.turn(motion_ingress::range(),frame,"gs");
            rb::render_boundary(frame_count());
            trace::frame_start(frame_count());
#ifdef PS2_GPU
            if (gpu_on()) gpu::flush();
#endif
        }
    }
}

bool interlaced_odd_field() { return g_odd_field; }

bool attach_window(int kind, void *display, std::uint64_t window, void *surface, std::uint32_t width, std::uint32_t height) {
    const WindowTarget window_target{static_cast<WindowTarget::Kind>(kind), display, window, surface, width, height};
    init_for_window(&window_target);

#ifdef PS2_GPU
    if (gpu::mode() != gpu::Mode::primary) return false;
    const gpu::SurfaceTarget target{static_cast<gpu::SurfaceTarget::Kind>(kind), display, window, surface, width, height};
    return gpu::attach_surface(target);
#else
    (void)kind, (void)display, (void)window, (void)surface, (void)width, (void)height;
    return false;
#endif
}

void resize_window(std::uint32_t width, std::uint32_t height) {

#ifdef PS2_GPU
    gpu::resize_surface(width, height);
#else
    (void)width, (void)height;
#endif
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
#ifdef PS2_GPU
    return gpu::configure_window_video(width, height, render_percent, present_mode, frame_latency);
#else
    (void)width; (void)height; (void)render_percent; (void)present_mode; (void)frame_latency;
    return "Native renderer unavailable";
#endif
}

double gpu_busy_ms() {
#ifdef PS2_GPU
    return gpu::busy_ms();
#else
    return 0.0;
#endif
}

DisplayRegs display_regs() {
    return {g_pmode, g_smode2, {g_dispfb[0], g_dispfb[1]}, {g_display[0], g_display[1]}};
}

// The no-queue path owns the same source-frame lifecycle as kPresent.
static void stamp_direct_present();
static bool g_present_movie = false;
static ::at1::camera::AspectRatio g_next_scene_aspect = ::at1::camera::classic_aspect;
static std::int64_t g_present_ee_time_ns = -1;
bool present() { stamp_direct_present(); return present(display_regs()); }

bool present(const DisplayRegs &r) {

#ifdef PS2_GPU
    if (!gpu::has_surface()) return false;
    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) { gpu::advance_blank_source(g_next_scene_aspect); return true; }
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t width = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) {
        gpu::advance_blank_source(g_next_scene_aspect);
        return true;
    }
    const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                 static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, width, height,
                                 (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1]), g_present_movie, true};
    return gpu::present(src, present_pointer_source(), present_aspect(), g_next_scene_aspect, g_present_ee_time_ns);
#else
    return false;
#endif
}

bool display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return display(display_regs(), rgba, width, height); }

bool display(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {

    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) return false;
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t fbp = static_cast<std::uint32_t>(fb) & 0x1FFu, fbw = static_cast<std::uint32_t>(fb >> 9) & 0x3Fu;
    const std::uint32_t psm = static_cast<std::uint32_t>(fb >> 15) & 0x1Fu;
    const std::uint32_t dbx = static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, dby = static_cast<std::uint32_t>(fb >> 43) & 0x7FFu;
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t dw = (static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1;
    width = dw / magh;
    height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return false;
    const bool halved = (r.smode2 & 3u) == 3u;
#ifdef PS2_GPU
    if (gpu_on()) {
        const gpu::DisplaySource src{fbp * 32, fbw, psm, dbx, dby, width, height, halved, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        return gpu::display(src, rgba, width, height);
    }
#endif
    rgba.clear();
    width = height = 0;
    return false;
}

bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return copy_frame(display_regs(), rgba, width, height); }

bool copy_frame(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    static std::vector<std::uint32_t> previous;
    bool got = false;
#ifdef PS2_GPU
    if (gpu_on()) {
        const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
        if (circuit < 0) return false;
        const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
        const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
        const std::uint32_t w = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, h = display_height(disp, r.smode2);
        if (!w || !h || w > 2048 || h > 2048) return false;
        const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                     static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, w, h, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        got = gpu::display_async(src, rgba, width, height);
    } else
#endif
        got = display(r, rgba, width, height);
    if (!got) return false;
    if (previous.size() != rgba.size()) {
        previous = rgba;
        return true;
    }
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const bool blend = (r.smode2 & 3u) == 3u && !weave_off;
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        const std::uint32_t c = rgba[i];
        if (blend) rgba[i] = (c & previous[i]) + (((c ^ previous[i]) & 0xFEFEFEFEu) >> 1);
        previous[i] = c;
    }
    return true;
}

std::atomic<std::uint32_t> g_presented{0};
std::uint32_t g_posted_presents = 0;

void flush_and_wait() {
#ifdef PS2_GPU
    if (gpu_on()) gpu::wait_idle();
#endif
}

// The drawing thread's ring, 8 MiB: the largest message seen in nine games is 256 KiB, anything over
// 2 MiB goes through a heap copy (queue.cpp), and a smaller ring keeps the copy in the cache (Silent Hill 2 6 % faster than with 32 MiB).
// PS2_GS_RING_MB=<n> sets another size (a power of two is taken).
void start_thread() {
    const char *mb = std::getenv("PS2_GS_RING_MB");
    queue::render().start((mb && std::atoi(mb) > 0 ? static_cast<std::size_t>(std::atoi(mb)) : 8u) << 20);
}

std::uint32_t g_present_frame = 0;
std::uint64_t g_present_pointer_source = 0;
int g_present_aspect = -1;

namespace {
struct QueuedPicture {
    DisplayRegs regs;
    std::uint32_t timeline;
    ::at1::camera::AspectRatio next_scene_aspect;
    std::int64_t ee_time_ns;
};
// Decompose the conversion so the EE cycle count can never overflow a
// multiplication by one billion. Unrepresentable time disables motion only.
std::int64_t source_time_ns(std::uint64_t cycles) noexcept {
    constexpr std::uint64_t second=1'000'000'000;
    static_assert(kEeClock<=UINT64_MAX/second);
    const auto fraction=(cycles%kEeClock)*second/kEeClock;
    const auto seconds=cycles/kEeClock;
    return seconds>(INT64_MAX-fraction)/second ? -1 : std::int64_t(seconds*second+fraction);
}
// EE only. Guest clocks are serialized; this host generation never is.
struct SourceAspectTimeline {
    std::uint64_t sealed_frame{};
    std::uint32_t queued_aspect{}; // 0 inherit, 1 original media, 2 native world
    std::uint32_t generation{};
} g_source_aspect;
}

std::uint32_t reset_source_timeline(std::uint64_t next_frame) {
    if (g_source_aspect.generation == UINT32_MAX)
        throw std::runtime_error("native presentation timeline exhausted");
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && (!next_frame || next_frame == UINT64_MAX))
        throw std::runtime_error("invalid native presentation timeline start");
    wide.reset_presentation_timeline();
    if (wide.enabled() && !wide.begin_frame(next_frame))
        throw std::runtime_error("invalid native presentation timeline start");
    g_source_aspect.sealed_frame=0;
    g_source_aspect.queued_aspect=0;
    return ++g_source_aspect.generation;
}

std::uint32_t present_frame() { return g_present_frame; }
std::uint64_t present_pointer_source() { return g_present_pointer_source; }
int present_aspect() { return g_present_aspect; }

static std::uint32_t submit_source_aspect(std::uint64_t frame) {
    auto &sealed_frame = g_source_aspect.sealed_frame;
    auto &queued_aspect = g_source_aspect.queued_aspect;
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && frame > sealed_frame) {
        const auto stamp = wide.finish_frame(frame);
        const auto before = queued_aspect;
        if (stamp.frame_id != frame) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::native_4_3) queued_aspect = 1;
        else if (stamp.aspect == at1_widescreen::DisplayAspect::hor_plus_16_9) {
            // A repeated FMV framebuffer does not become wide just because no
            // new movie strip was submitted this refresh. Switch on positively
            // observed UI/scene producers in this exact source frame. Camera
            // observations are read-only; no patched matrix or global counter
            // participates in presentation ownership.
            if (queued_aspect != 1 || stamp.ui_vertices || stamp.scene_observations) queued_aspect = 2;
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::unsupported_mixed) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] unsupported_mixed frame=%llu\n", static_cast<unsigned long long>(frame));
        } else {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        }
        if (before != queued_aspect)
            std::fprintf(stderr, "[at1-wide-frame] frame=%llu chart=%s ui=%llu movie_strips=%llu scene_observations=%llu\n",
                static_cast<unsigned long long>(frame), queued_aspect == 1 ? "original" : "world",
                static_cast<unsigned long long>(stamp.ui_vertices), static_cast<unsigned long long>(stamp.movie_draws),
                static_cast<unsigned long long>(stamp.scene_observations));
        sealed_frame = frame;
        if (!wide.begin_frame(frame + 1)) throw std::runtime_error("invalid next native presentation frame");
    }
    // Admission is source-scoped and confirms ONLY in the matching selector.
    // Unsupported renderer/UI-coordinate modes never publish guessed hitboxes.
    // Requested widescreen alone is insufficient: movie/mixed/missing stamps
    // may queue a 4:3 surface while the host normalizes clicks for 16:9.
    const bool pointer_viewport_matches = native_pointer_viewport_matches(
        g_options.widescreen, wide.enabled(), queued_aspect);
    native_pointer_submitted(frame, pointer_viewport_matches);
    return queued_aspect;
}

static void stamp_direct_present() {
    const auto frame = frame_count();
    const auto aspect = submit_source_aspect(frame);
    g_present_frame = static_cast<std::uint32_t>(frame);
    g_present_pointer_source = native_pointer_source(g_source_aspect.generation, g_present_frame);
    g_present_ee_time_ns = -1; // direct capture is not a scheduled motion source
    g_present_aspect = aspect == 1 ? 0 : aspect == 2 ? 1 : -1;
    g_present_movie = at1_widescreen::session().take_movie_packet();
    g_next_scene_aspect = ::at1::camera::latch_aspect();
}

void post_present() {
    const auto frame = frame_count();
    const auto queued_aspect = submit_source_aspect(frame);
    const auto movie = at1_widescreen::session().take_movie_packet();
    const QueuedPicture picture{display_regs(), g_source_aspect.generation, ::at1::camera::latch_aspect(), source_time_ns(ps2::now())};
    {
        const tail_trace::Scope enqueue("ee-present-enqueue", frame, queue::vu_active());
        queue::post(queue::kPresent, static_cast<std::uint32_t>(frame), queued_aspect | (movie ? 4u : 0u), &picture, sizeof picture);
    }
    ++g_posted_presents;
    for (std::uint32_t done = g_presented.load(); g_posted_presents - done > 2; done = g_presented.load()) {
        tail_trace::Scope span("ee-ack-wait", frame, g_posted_presents-2, done);
        queue::wait(g_presented, done);
    }
}

#ifdef PS2_GPU
static bool draw_world_battle_particles(const ::at1::effect_author::Group &group, authored_scene::transport::Stamp stamp) {
    if (stamp!=authored_scene::source_stamp(trace::g_frame) || !gpu_on() ||
        !native_sprite_ready() || group.surfaces.empty()) return false;
    const auto &clip=group.surfaces.front().clip;
    // The authenticated tag selects PRE/PRIM 0x174 (context 0) and
    // does not write SCISSOR or XYOFFSET. Match the inherited world clip
    // before dropping the old draw; a narrow source clip stays original.
    const auto &ctx=g_state.ctx[0];
    if (!(g_state.prmodecont&1) || !clip.width || !clip.height ||
        (ctx.scissor&0x07ff07ff07ff07ffull)!=
            ((std::uint64_t(clip.width-1)<<16) | (std::uint64_t(clip.height-1)<<48)) ||
        (ctx.xyoffset&0x0000ffff0000ffffull)!=
            (std::uint64_t(clip.x16) | (std::uint64_t(clip.y16)<<32))) return false;
    // The source material projects additive RGB onto a CT24 target with
    // no depth writes. Authenticated geometry cannot authorize replacing
    // another inherited blend, alpha/depth test or channel write policy.
    if ((ctx.frame>>24&63)!=PSMCT24 || (ctx.frame>>32&0xffffff) ||
        !(ctx.zbuf&(1ull<<32)) || (ctx.test&0x77fffull)!=0x5140b ||
        (ctx.alpha&0xff)!=0x48 || (g_state.pabe&1) || !(g_state.colclamp&1) ||
        (g_state.scanmsk&3) || (g_state.fogcol&0xffffff) || (ctx.fba&1)) return false;
    return gpu::draw_authored_scene_for_target(group,ctx.frame,ctx.zbuf);
}
#endif

static void render_battle_particle_gif(battle_particle_ordered::Trailer trailer, const std::uint8_t *payload,
                                       unsigned qwc, bool allowed) {
    const auto stamp=allowed && native_sprite_ready() ? authored_scene::source_stamp(trace::g_frame) :
        authored_scene::transport::Stamp{};
    battle_particle_ordered::render(trailer,payload,qwc,stamp,[&](const auto &group,unsigned count) {
#ifdef PS2_GPU
        if (!draw_world_battle_particles(group,stamp)) return false;
        if (tail_trace::includes(stamp.scene)) std::fprintf(stderr,
            "[authored-particle-ordered] frame=%llu retired=%u materials=%zu first=%u second=%u\n",
            static_cast<unsigned long long>(stamp.scene),count,group.images.size(),
            group.images.empty() ? 0u : unsigned(group.images[0].ordinal),
            group.images.size()<2 ? 0u : unsigned(group.images[1].ordinal));
        return true;
#else
        (void)group; (void)count;
        return false;
#endif
    });
}

Rendered render_pending(const std::function<void(const DisplayRegs &)> &on_present, double budget_ms) {
    queue::role() = queue::Role::Render;
#ifdef PS2_GPU
    // A diagnostic selected the exact retained source. Yield to the host's
    // ordinary deadline pump before later GIF/UI/display work can replace it.
    if (gpu_on() && gpu::capture_source_pending()) return Rendered::busy;
    static host_presentation::SourceTurn source_turn; // one render owner
#endif
    queue::Header h;
    const std::uint8_t *payload = nullptr;
    const auto start = std::chrono::steady_clock::now();
    // PS2_HITCH_LOG=<ms>: per picture, how long the window thread worked on each kind of message (wall clock and its own CPU time), and any
    // single message that took longer than the limit (docs/hitches.md). The picture's lines are printed when it is handed to the screen.
    static double busy[16] = {};
    static std::uint32_t messages[16] = {}, last_frame = 0;
    static double cpu_at_start = 0;
    const bool hitch_on = hitch::on();
    for (std::uint32_t n = 1; queue::render().peek(h, payload); ++n) {
        // One native item can consume the entire host slice. Checking only
        // every eighth message let six more expensive items cross a source
        // or motion deadline before the host could present its ready image.
        // Always make progress, then return between complete FIFO messages.
        if (n > 1 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= budget_ms) return Rendered::busy;
#ifdef PS2_GPU
        // Keep the future marker at the head, before GS seal can replace the
        // eligible predecessor. Return to the normal host pump, not an EE
        // fence, capture hold, sleep or new presentation slot.
        if (h.type == queue::kPresent && gpu::pending_source_precedes(h.arg0) &&
            source_turn.yield(h.arg0, g_options.pal ? 50 : 60, std::chrono::steady_clock::now()))
            return Rendered::busy;
        if (h.type != queue::kPresent && gpu::pending_midpoint_turn()) return Rendered::busy;
#endif
        bool presented = false;
        hitch::Clock::time_point step_start{};
        double step_cpu = 0;
        if (hitch_on) {
            step_start = hitch::Clock::now();
            step_cpu = hitch::thread_cpu_ms();
            if (!cpu_at_start) cpu_at_start = step_cpu;
        }
#ifdef PS2_GPU
        if (g_new_game_scratch.image && stage_new_game_scratch(h, payload)) {
            queue::render().pop(h);
            continue;
        }
#endif
        const auto particle=h.type==queue::kGif ? battle_particle_ordered::trailer(h.arg0,payload,h.arg1,h.bytes) : std::nullopt;
        if (particle && !h.arg1) {
            battle_particle_ordered::retire(*particle);
            queue::render().pop(h);
            continue;
        }
        auto original=h;
        if (particle) original.bytes=h.arg1*16;
        const bool particle_blocked=particle && (g_title_capture.id || at1::model_transport::receiver.active()
#ifdef PS2_GPU
            || g_new_game_band.id || g_new_game_pair_capture || g_new_game_capture.id || g_fmv_capture.id
#endif
            );
#ifdef PS2_GPU
        auto band = g_new_game_band.id ? observe_new_game_band_message(original, payload) : std::nullopt;
        if (g_new_game_pair_capture && stage_new_game_pair_gif(original,payload)) {
            if (particle) battle_particle_ordered::retire(*particle);
            queue::render().pop(h);
            continue;
        }
        if (g_new_game_capture.id && stage_new_game_gif(original, payload)) {
            if (particle) battle_particle_ordered::retire(*particle);
            queue::render().pop(h);
            continue;
        }
#endif
        // Protected title/FMV staging gets the original header extent; a
        // staged item does not retain an HSE claim. Pop the actual ring header.
        if (g_title_capture.id
#ifdef PS2_GPU
            || g_fmv_capture.id
#endif
        ) {
            if (h.type == queue::kGif && !(g_title_capture.id && g_title_capture.plan.draw_only))
                original.bytes = gif::stream_bytes(h.arg0,h.arg1,h.bytes);
            const auto *original_payload=payload;
            if (h.type==queue::kGifAtlas && !atlas_dma::original_bytes(h.arg1,{payload,h.bytes}).empty()) {
                original.type=queue::kGif; original.bytes=h.arg1*16;
            }
            if (stage_title_gif(original,original_payload)
#ifdef PS2_GPU
                || stage_fmv_gif(original,original_payload)
#endif
            ) {
                if (particle) battle_particle_ordered::retire(*particle);
                queue::render().pop(h);
                continue;
            }
        }
        std::optional<hitch::GifWork> gif_work;
        // Match an expensive queue item to the interval before the next seal.
        // The ID here is a queue-side hint, not a claim about the item author.
        const auto next_seal = h.type == queue::kPresent ? h.arg0 : tail_trace::source_frame + 1;
        const auto message_begin = tail_trace::includes(next_seal) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
        switch (h.type) {
        case queue::kGif: {
            if (hitch_on) gif_work.emplace();
            hitch::GifWork::Message sample(gif_work ? &*gif_work : nullptr,step_start);
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.packet(h.arg0);
#ifdef PS2_GPU
            if (band) {
                if (particle) battle_particle_ordered::retire(*particle);
                render_ordered_gif(original, payload, &*band);
            }
            else
#endif
            {
                if (particle) render_battle_particle_gif(*particle,payload,h.arg1,!particle_blocked);
                else gif::render_queued(static_cast<int>(h.arg0), payload, h.arg1, h.bytes);
            }
            break;
        }
        case queue::kModelOwnership: {
            if(h.bytes!=sizeof(at1::model_transport::Marker)) at1::model_transport::receiver.reset();
            else { at1::model_transport::Marker m;std::memcpy(&m,payload,sizeof m);
                if(m.kind==at1::model_transport::Kind::end && (!gif::native_ui_render_ready() || trace::g_any)) m.kind=at1::model_transport::Kind::cancel;
                at1::model_transport::receiver.marker(m,static_cast<unsigned>(g_state.count || !gif::native_ui_render_ready() || trace::g_any)); }
            break;
        }
        case queue::kGifScene: {
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
            if(h.bytes==sizeof(at1_scene_provenance::Message)){at1_scene_provenance::Message m;std::memcpy(&m,payload,sizeof m);gif::render_scene(m);}
            break;
        }
        case queue::kGifAtlas: {
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
            gif::render_atlas_queued(payload,h.arg1,h.bytes);
            break;
        }
        case queue::kGifNative: {
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
            gif::render_native_queued(payload,h.arg1,h.bytes); break;
        }
        case queue::kAuthoredScene: {
            authored_scene::Command command{};
#ifdef AT1_NATIVE_MODEL_SHADOW
            authored_scene::ModelCommand model{};
            const bool has_model=h.bytes==sizeof model;
            if (has_model) {
                std::memcpy(&model,payload,sizeof model);
                command=model.base;
            } else
#endif
            {
                if (h.bytes!=sizeof command) break;
                std::memcpy(&command,payload,sizeof command);
            }
            const bool model_shadow=command.shadow==authored_scene::Command::Shadow::model;
#ifdef AT1_NATIVE_MODEL_SHADOW
            const bool valid_kind=has_model==model_shadow;
#else
            constexpr bool valid_kind=true;
#endif
            const auto stamp=(valid_kind && !h.arg0 && (model_shadow || gif::native_ui_render_ready()) && !at1::model_transport::receiver.active()) ?
                authored_scene::source_stamp(trace::g_frame) : authored_scene::transport::Stamp{};
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            bool observed_model=false;
#endif
            [[maybe_unused]] const auto delivery=authored_scene::receive(command,stamp,[&](const authored_scene::transport::Work &work) {
                if (command.shadow!=authored_scene::Command::Shadow::none) {
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
                    if (!has_model || !model_shadow || command.requires_receipt || command.offset || command.bytes ||
                        command.transfer || !command.invocation || command.invocation!=model.pose.generation ||
                        work.stamp.layout!=model.pose.layout) return false;
                    if (gpu_on() && gpu::hw::model_motion_enabled()) {
                        observed_model=gpu::hw::stage_model_motion(work.stamp,model.pose,model.time_ns,work.group);
                        return false; // private staging is never a live draw receipt
                    }
                    const bool submitted=gpu_on() && gpu::hw::draw_authored_shadow(
                        work.group,work.stamp.scene,work.stamp.layout,gpu::hw::ShadowDepth::preview);
                    if (tail_trace::includes(work.stamp.scene))
                        std::fprintf(stderr,"[hip-model-shadow] source=%llu layout=%llu generation=%llu submitted=%u\n",
                            (unsigned long long)work.stamp.scene,(unsigned long long)work.stamp.layout,
                            (unsigned long long)command.invocation,unsigned(submitted));
                    return submitted;
#else
                    return false;
#endif
                }
#if defined(PS2_GPU) && defined(AT1_HSE_SHADOW)
                if (command.transfer) {
                    static std::uint64_t last_shadow_ticket=0;
                    if (command.requires_receipt || !command.invocation || !command.bytes ||
                        (command.offset&15u) || (command.bytes&15u) ||
                        std::uint64_t(command.offset)+command.bytes>8192 || command.ticket.serial<=last_shadow_ticket)
                        return false;
                    last_shadow_ticket=command.ticket.serial;
                    const auto submitted=gpu_on() && gpu::hw::draw_authored_shadow(work.group,work.stamp.scene,work.stamp.layout);
                    if (tail_trace::includes(work.stamp.scene))
                        std::fprintf(stderr,"[authored-shadow] source=%llu layout=%llu ticket=%llu invocation=%llu transfer=%llu offset=%u bytes=%u parts=%zu submitted=%u\n",
                            (unsigned long long)work.stamp.scene,(unsigned long long)work.stamp.layout,
                            (unsigned long long)command.ticket.serial,(unsigned long long)command.invocation,
                            (unsigned long long)command.transfer,command.offset,command.bytes,work.group.passes.size(),unsigned(submitted));
                    return submitted;
                }
#endif
                if (command.transfer) return false; // never send a Shadow to the main target
#ifdef PS2_GPU
                return gpu_on() && gpu::draw_authored_scene(work.group);
#else
                (void)work;
                return false;
#endif
            });
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            // WorkPool delivery only means bytes arrived. A malformed
            // duplicate also cuts the interval, even if the ticket was valid.
            if ((model_shadow || has_model) && gpu::hw::model_motion_enabled() &&
                (!observed_model || delivery!=authored_scene::transport::Delivery::delivered))
                gpu::hw::reject_model_motion();
#endif
            break;
        }
        case queue::kGifReset:
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            gpu::hw::reset_model_motion();
#endif
            at1::model_transport::receiver.reset(); gif::render_reset(); break;
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            tail_trace::source_frame = h.arg0;
            motion_ingress::gs.turn(motion_ingress::range(),h.arg0,"gs");
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            // kPresent, if any, already chose the scanout. Never allow the
            // closing interval to supply evidence to the next picture.
            if (gpu::hw::model_motion_enabled()) gpu::hw::reset_model_motion();
#endif
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
            rb::render_boundary(h.arg0);
            trace::frame_start(h.arg0);
#ifdef PS2_GPU
            if (gpu_on()) gpu::flush();
#endif
            break;
        case queue::kPresent: {
            tail_trace::source_frame = h.arg0;
            motion_ingress::gs.seal(h.arg0);
            const tail_trace::Scope seal("gs-seal", h.arg0, g_presented.load(std::memory_order_relaxed)+1);
            at1::model_transport::receiver.present(h.arg0);
            QueuedPicture picture;
            std::memcpy(&picture, payload, sizeof picture);
            g_next_scene_aspect = picture.next_scene_aspect;
            g_present_frame = h.arg0;
            g_present_pointer_source = native_pointer_source(picture.timeline, h.arg0);
            g_present_ee_time_ns = picture.ee_time_ns;
            const auto aspect = h.arg1 & 3u;
            g_present_aspect = aspect == 1 ? 0 : aspect == 2 ? 1 : -1;
            g_present_movie = (h.arg1 & 4u) != 0;
#ifdef PS2_GPU
            if (gpu::title_pending) gpu::reset_title();
#endif
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            struct ModelPictureScope {
                bool enabled;
                ~ModelPictureScope() { if (enabled) gpu::hw::finish_model_picture(); }
            } model_picture{gpu_on() && gpu::hw::model_motion_enabled()};
            if (model_picture.enabled) {
                const bool adjacent=trace::g_frame<h.arg0 && h.arg0-trace::g_frame==1;
                // Both IDs come from the actual queue boundary. Adjacency
                // is an extra refusal check, not how the picture ID is made.
                gpu::hw::seal_model_motion(adjacent && !g_present_movie ?
                    authored_scene::source_stamp(trace::g_frame) : authored_scene::transport::Stamp{},h.arg0);
            }
#endif
            on_present(picture.regs);
            presented = true;
            break;
        }
        case queue::kState:
#if defined(PS2_GPU) && defined(AT1_NATIVE_MODEL_SHADOW)
            gpu::hw::reset_model_motion();
#endif
            if(at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
            serve_state(payload); break;
        case queue::kAuthoredBand:
#ifdef PS2_GPU
            consume_authored_band(h,payload);
#endif
            break;
        case queue::kNativeUi: {
            std::uintptr_t pointer;
            std::memcpy(&pointer, payload, sizeof pointer);
            auto request = reinterpret_cast<NativeUiRequest *>(pointer)->shared_from_this();
            if (request->new_game_op != NewGameOp::none) {
#ifdef PS2_GPU
                request->accepted = render_new_game(*request, h.arg0 != 0);
#endif
            } else if (request->movie_op != FmvOp::none) {
#ifdef PS2_GPU
                request->accepted = render_fmv(*request, h.arg0 != 0);
#endif
            } else {
                if (request->title_op == TitleOp::none && at1::model_transport::receiver.active()) at1::model_transport::receiver.poison();
                request->accepted = request->title_op != TitleOp::none ? render_title(*request, h.arg0 != 0) :
                    !h.arg0 && (request->numbers ? render_battle_numbers(*request->numbers) :
                        request->window ? render_window_ui(*request->window) : render_native_ui(*request->canvas));
            }
            request->done.store(1, std::memory_order_release);
            queue::notify(request->done);
            break;
        }
        case queue::kDownload: {
            std::uintptr_t target;
            std::memcpy(&target, payload, sizeof target);
            const auto profile = rb::render_token();
            rb::add(profile, rb::render_download);
            {
                rb::Scope exact(profile, rb::render_exact_ns);
                exact_download();
            }
            render_read_image(reinterpret_cast<std::uint8_t *>(target), h.arg0);
            {
                rb::Scope notify(profile, rb::render_notify_ns);
                g_downloads.fetch_add(1);
                queue::notify(g_downloads);
            }
            break;
        }
        case queue::kDownloadAsync: {
            rb::add(rb::render_token(), rb::render_async_refresh);
            DownloadKey key;
            std::memcpy(&key, payload, sizeof key);
            std::vector<std::uint8_t> fresh(static_cast<std::size_t>(h.arg0) * 16);
            render_read_image(fresh.data(), h.arg0);
            if (key.buf == g_state.bitbltbuf && key.pos == g_state.trxpos && key.reg == g_state.trxreg) remember(key, fresh.data(), fresh.size());
            else forget(key);
            break;
        }
        default: break;
        }
        if (message_begin != tail_trace::Clock::time_point{}) {
            const auto end = tail_trace::Clock::now();
            if (end - message_begin >= std::chrono::milliseconds(2))
                tail_trace::event("render-message", next_seal, h.type, h.bytes, message_begin, end);
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = h.type < 16 ? h.type : 15;
            busy[kind] += ms;
            ++messages[kind];
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms()) {
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg0=%u arg1=%u, %u payload bytes) took %.1f ms (its CPU time %.1f ms), around frame %u\n",
                             h.type, h.arg0, h.arg1, h.bytes, ms, hitch::thread_cpu_ms() - step_cpu, last_frame);
                if (gif_work) {
                    std::fprintf(stderr,"[hitch-gif] frame=%u path=%u qwc=%u",last_frame,h.arg0,h.arg1);
                    for (unsigned i=0;i<hitch::GifWork::count;++i)
                        std::fprintf(stderr," %s_ms=%.2f",hitch::GifWork::names[i],
                            std::chrono::duration<double,std::milli>(gif_work->times[i]).count());
                    std::fprintf(stderr," tile_shapes=%llu tile_refs=%llu clut_full=%llu submits=%llu commands=%llu clut_dispatches=%llu clut_loads=%llu arena_bytes=%llu\n",
                        static_cast<unsigned long long>(gif_work->tile_shapes),
                        static_cast<unsigned long long>(gif_work->tile_refs),
                        static_cast<unsigned long long>(gif_work->clut_full),
                        static_cast<unsigned long long>(gif_work->submits),
                        static_cast<unsigned long long>(gif_work->commands),
                        static_cast<unsigned long long>(gif_work->clut_dispatches),
                        static_cast<unsigned long long>(gif_work->clut_loads),
                        static_cast<unsigned long long>(gif_work->arena_bytes));
                }
            }
            if (presented) {
                double total = 0;
                for (const double b : busy) total += b;
                static std::FILE *const table = [] {  // PS2_HITCH_PICTURES=<file>: one line per picture
                    const std::string path = os::env("PS2_HITCH_PICTURES");
                    std::FILE *f = path.empty() ? nullptr : os::open(path.c_str(), "w");
                    if (f) std::fprintf(f, "frame gap_ms gif_msgs gif_ms other_ms flush_ms acquire_ms submit_ms present_ms\n");
                    return f;
                }();
                if (table) {
                    static hitch::Clock::time_point last_picture = hitch::Clock::now();
                    const auto now = hitch::Clock::now();
                    const hitch::PictureTimes &pt = hitch::picture_times();
                    std::fprintf(table, "%u %.2f %u %.2f %.2f %.2f %.2f %.2f %.2f\n", last_frame, std::chrono::duration<double, std::milli>(now - last_picture).count(), messages[queue::kGif],
                                 busy[queue::kGif], total - busy[queue::kGif] - busy[queue::kPresent], pt.flush, pt.acquire, pt.submit, pt.present);
                    last_picture = now;
                }
                if (total > hitch::threshold_ms()) {
                    std::fprintf(stderr, "[hitch] window thread, picture after frame %u: %.1f ms busy (CPU %.1f ms):", last_frame, total, hitch::thread_cpu_ms() - cpu_at_start);
                    static const char *const names[] = {"wrap", "gif", "gif-reset", "reset", "soft-reset", "vblank", "present", "download", "vif1", "vif1-write", "vu-reset", "state", "vu-fence", "download-async", "path3-idle"};
                    for (unsigned k = 0; k < 16; ++k)
                        if (messages[k]) std::fprintf(stderr, " %s %u msgs %.1f ms;", k < sizeof names / sizeof *names ? names[k] : "other", messages[k], busy[k]);
                    std::fprintf(stderr, "\n");
                }
                for (unsigned k = 0; k < 16; ++k) busy[k] = 0, messages[k] = 0;
                cpu_at_start = 0;
            }
        }
        queue::render().pop(h);
        if (presented) {
            g_presented.fetch_add(1);
            queue::notify(g_presented);
            return Rendered::presented;
        }
    }
    return Rendered::idle;
}

std::uint64_t primitives_drawn() { return g_primitives; }
#ifdef AT1_SCENE_GEOMETRY_DIAG
std::uint64_t geometry_source() noexcept { return trace::g_frame; }
#endif

void dump_region(const char *spec) {
#ifdef PS2_GPU
    if (gpu_on()) gpu::download(g_memory);
#endif
    unsigned bp = 0, bw = 0, psm = 0, w = 0, h = 0;
    char path[256] = {};
    if (std::sscanf(spec, "%x,%u,%u,%u,%u,%255s", &bp, &bw, &psm, &w, &h, path) != 6) return;
    std::FILE *f = os::open(path, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            const std::uint32_t c = read_pixel(psm, bp, bw, x, y);
            const std::uint8_t px[3] = {static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
    std::fclose(f);
}

// PS2_DUMP_VRAM_RAW=<path>: the 4 MB of graphics memory as the program ends, and its hash on the log.
void dump_raw(const char *path) {
#ifdef PS2_GPU
    if (gpu_on()) gpu::download(g_memory);
#endif
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint32_t i = 0; i < kMemorySize; ++i) h = (h ^ g_memory[i]) * 1099511628211ull;
    std::fprintf(stderr, "[gs] graphics memory hash %016llx\n", static_cast<unsigned long long>(h));
    if (std::FILE *f = os::open(path, "wb")) {
        std::fwrite(g_memory, 1, kMemorySize, f);
        std::fclose(f);
    }
}

void stats() {
    using namespace at1::native_packets;
    const auto staged = staged_count.load(std::memory_order_relaxed);
    if (staged) {
        std::fprintf(stderr, "[at1-caption-packets] staged=%llu sealed=%llu taken=%llu rendered=%llu\n",
            static_cast<unsigned long long>(staged),
            static_cast<unsigned long long>(sealed_count.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(taken_count.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_native_packets_rendered));
    }

    if (const std::string spec = os::env("PS2_DUMP_VRAM"); !spec.empty()) dump_region(spec.c_str());
    if (const std::string raw = os::env("PS2_DUMP_VRAM_RAW"); !raw.empty()) dump_raw(raw.c_str());
#ifdef PS2_GPU
    if (g_fmv_counts.accepted || g_fmv_counts.refused)
        std::fprintf(stderr,"[native-fmv-summary] whole=%u fallback=%u opening35=%u ending94=%u\n",
                     g_fmv_counts.accepted,g_fmv_counts.refused,g_fmv_counts.opening,g_fmv_counts.ending);
    if (g_fmv_counts.roll || g_fmv_counts.roll_refused)
        std::fprintf(stderr,"[native-fmv-roll-summary] record=85 whole=%u fallback=%u\n",
                     g_fmv_counts.roll,g_fmv_counts.roll_refused);
    gpu::stats();
#endif
    std::fprintf(stderr, "[gs] %llu primitives drawn, register writes:", static_cast<unsigned long long>(g_primitives));
    for (int r = 0; r < 128; ++r)
        if (g_writes[r]) std::fprintf(stderr, " %02X:%llu", r, static_cast<unsigned long long>(g_writes[r]));
    std::fprintf(stderr, "\n");
}

}

namespace ps2::gs {

namespace {

std::atomic<std::uint32_t> g_state_done{0};
std::string g_state_error;

void render_state(ps2::state::Stream &s) {
    flush_and_wait();
    if (s.loading()) {
        // What was read back from the picture memory of the program that has run on is not the picture memory that is loaded now: the
        // copies kept to answer the next read (and the ranges that are read a frame late) start again, as in a program that was
        // started to load the state.
        {
            std::lock_guard lock(g_cache_mutex);
            g_download_cache.clear();
        }
#ifdef PS2_GPU
        gpu::reset_downloads(true);
        g_seen_ranges.clear();
        g_transfer_stale = false;
#endif
    }
    s.pod(g_state);
    g_clut_comparators.state(s);
    ++g_setup_generation;
    s.pod(g_pmode);
    s.pod(g_smode1);
    s.pod(g_smode2);
    s.pod(g_srfsh);
    s.pod(g_synch1);
    s.pod(g_synch2);
    s.pod(g_syncv);
    s.pod(g_dispfb);
    s.pod(g_display);
    s.pod(g_extbuf);
    s.pod(g_extdata);
    s.pod(g_extwrite);
    s.pod(g_bgcolor);
    s.pod(g_csr);
    s.pod(g_imr);
    s.pod(g_busdir);
    s.pod(g_siglblid);
    if (s.version() >= 9) s.pod(g_finish_pending);
    else g_finish_pending = 0;
    if (s.loading()) g_finish_queued = 0;   // a state keeps the event that is on its way, not the ones queued behind it
    s.pod(g_primitives);
    s.pod(g_odd_field);
    s.pod(g_transfer);
    s.pod(g_carry);
    s.size(g_carried);
    std::vector<std::uint32_t> vram, clut;
    std::uint32_t scale = 1;
#ifdef PS2_GPU
    if (s.saving() && gpu_on()) {
        gpu::download(g_memory);
        gpu::read_state(vram, scale, clut);
    }
#endif
    s.bytes(g_memory, kMemorySize);
    s.pod(scale);
    s.vec(vram);
    s.vec(clut);
#ifdef PS2_GPU
    if (s.loading() && gpu_on()) {
        if (vram.empty()) {
            vram.resize(kMemorySize / 4);
            std::memcpy(vram.data(), g_memory, kMemorySize);
            clut.assign(g_state.clut, g_state.clut + 512);
            scale = 1;
        }
        gpu::write_state(vram, scale, clut);
    }
#endif
}

}

void serve_state(const void *payload) {
    std::uintptr_t target;
    std::memcpy(&target, payload, sizeof target);
    try {
        render_state(*reinterpret_cast<ps2::state::Stream *>(target));
    } catch (const std::exception &e) {
        g_state_error = e.what();
    }
    g_state_done.fetch_add(1);
    queue::notify(g_state_done);
}

void state(ps2::state::Stream &s) {
    s.tag("gs");
    if (s.loading()) g_new_game_snapshot.clear();
    if (!queue::active()) {
        render_state(s);
        return;
    }
    g_state_error.clear();
    const std::uint32_t seen = g_state_done.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(&s);
    queue::post(queue::kState, 0, 0, &target, sizeof target);
    while (g_state_done.load() == seen) queue::wait(g_state_done, seen);
    if (!g_state_error.empty()) throw std::runtime_error(g_state_error);
}

}

