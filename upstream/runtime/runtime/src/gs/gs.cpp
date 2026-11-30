#include "at1_dialogue_scene.hpp"
#include "at1_geometry.hpp"
#include "at1_scene_capture.hpp"
#include "at1_title_backdrop.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_scene_fade.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "at1_ordered_gif_capture.hpp"
#include "gs.hpp"
#include "clut_comparators.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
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
#include "../hw.hpp"
#include "../kernel.hpp"
#include "../dmac.hpp"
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
#include <bit>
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
#include <exception>
#include <variant>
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
// The emulation thread owns display control. A queued picture copies its
// concrete scanout ID, independently of later display turns on either thread.
std::optional<::at1::display_resources::Turn> g_native_display_control;
struct WorldMaterialBinding {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    std::array<scene_source::ImageSource,6> mips{};
};
std::array<WorldMaterialBinding,2> g_world_material_bindings{}; // render owner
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

// The ordinary ordered bus owns these leases until the render thread consumes
// their marker. Geometry itself remains shared with the persistent scene; a
// source/visual frame only contributes the instance state and material binding.
using WorldWork=scene_source::WorldDraw;
struct ImageUploadWork {
    at1_tim2_transfer::SourceIdentity source;
    std::uint32_t width,height,format,block,pitch;
    std::vector<std::uint8_t> pixels;
    bool placement;
    explicit ImageUploadWork(const at1_tim2_transfer::Upload &value)
        :source(value.source),width(value.width),height(value.height),format(value.format),
         block(value.block),pitch(value.pitch),pixels(value.pixels.begin(),value.pixels.end()),placement(value.placement) {}
    at1_tim2_transfer::Upload view() const {return {source,width,height,format,block,pitch,pixels,placement};}
};
struct ImageRetirement {std::uint64_t object;};
using WorldPreparation=std::variant<std::shared_ptr<scene_source::WorldUvValue>,scene_source::WorldMeshResource,
                                    ImageUploadWork,ImageRetirement,::at1::display_resources::Turn>;
// A field transition can prepare hundreds of resources while the preceding
// frame is rendering. Give those preparations their own space and allow two
// source bursts of draws. Both streams deliver through the same ordered bus;
// only exhaustion wakes the author, on the exact credit it is waiting for.
authored_scene::transport::WorkStream<512,WorldWork> g_world_draws{queue::notify};
authored_scene::transport::WorkStream<1024,WorldPreparation> g_world_preparations{queue::notify};
void apply_world_material(const scene_source::WorldMaterial &);
void apply_world_tail(const scene_source::MaterialTail &);
void draw_world(const scene_source::WorldDraw &, bool raster=true);
void apply_native_display(const ::at1::display_resources::Turn &);
void retire_image_binding(std::uint64_t);

authored_scene::transport::Stamp world_stamp(unsigned kind) {
    return kind ? authored_scene::transport::Stamp{1,1} :
        authored_scene::source_stamp(scene_source::world_epoch.load(std::memory_order_acquire));
}

template<std::size_t Capacity,class Work>
bool submit_world_work(authored_scene::transport::WorkStream<Capacity,Work> &stream,unsigned kind,Work &&owned) {
    if (queue::role()!=queue::Role::Emulation || ((kind==0 || kind==5) && !gif::authored_path3_boundary())) return false;
    // Resource preparation and source UV values own no render target and
    // consume no GS state; an unfinished compatibility packet cannot block them.
    const auto stamp=world_stamp(kind);
    for (;;) {
        const auto status=stream.try_publish(stamp,std::move(owned),[kind](const auto &ticket) noexcept {
            try {
                queue::outbox().post(queue::kWorldScene,0,kind,&ticket,sizeof ticket);
                return true;
            } catch (...) { return false; }
        });
        if (status==authored_scene::transport::Publish::queued) return true;
        if (status!=authored_scene::transport::Publish::full)
            throw std::runtime_error("persistent scene publication failed");
        // Required scene work has backpressure, never an optional-work drop.
        // Publish before waiting: the consumer must be able to retire a lease.
        const tail_trace::Scope stall("ee-world-lease-wait", frame_count(),kind);
        queue::outbox().flush();
        stream.wait_for_space(queue::wait);
    }
}

bool submit_world_geometry(Cpu &,unsigned,const scene_source::WorldDraw &source) {
#ifdef PS2_GPU
    if (!gpu_on() || !scene_source::valid(source)) return false;
    if (!queue::active()) {
        draw_world(source);
        return true;
    }
    return submit_world_work(g_world_draws,0,WorldWork{source});
#else
    (void)source;
    return false;
#endif
}

bool prepare_world_uv(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &value) {
#ifdef PS2_GPU
    if (!gpu_on() || !value) return false;
    if (!queue::active()) { gpu::prepare_world_uv(value); return true; }
    return submit_world_work(g_world_preparations,1,WorldPreparation{value});
#else
    (void)value;
    return false;
#endif
}

bool prepare_world_geometry(const scene_source::WorldMeshResource &source) {
#ifdef PS2_GPU
    if (!gpu_on() || !source.resource || !source.lifetime || !source.geometry ||
        !scene_source::valid_lease(*source.geometry)) return false;
    if (!queue::active()) { gpu::prepare_world_geometry(source); return true; }
    return submit_world_work(g_world_preparations,2,WorldPreparation{source});
#else
    (void)source;
    return false;
#endif
}

bool submit_source_image(Cpu &,unsigned,const at1_tim2_transfer::Upload &source) {
#ifdef PS2_GPU
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active()) {gpu::publish_image(source);return true;}
    return submit_world_work(g_world_preparations,3,WorldPreparation{ImageUploadWork{source}});
#else
    (void)source;return false;
#endif
}

void retire_source_images(Cpu &,std::uint64_t object) {
#ifdef PS2_GPU
    if(!gpu_on())return;
    if(!queue::active()) {retire_image_binding(object);return;}
    if(!submit_world_work(g_world_preparations,4,WorldPreparation{ImageRetirement{object}}))
        throw std::logic_error("native image retirement crossed its source owner");
#else
    (void)object;
#endif
}

void consume_world_geometry(const queue::Header &header,const std::uint8_t *payload) {
    using namespace authored_scene::transport;
    if (header.bytes!=sizeof(Ticket) || header.arg1>5) throw std::logic_error("invalid world scene marker");
    Ticket ticket;
    std::memcpy(&ticket,payload,sizeof ticket);
    // A resize can revoke the raster target without undoing ordered GS
    // material writes. A different world epoch revokes both.
    const auto stamp=world_stamp(header.arg1);
    const auto current=header.arg0 ? Stamp{} : stamp;
    const auto status=header.arg1==0
        ? g_world_draws.consume(ticket,current,[&](const auto &work) {
#ifdef PS2_GPU
            draw_world(work.group,work.stamp.layout==stamp.layout);
#else
            (void)work;
#endif
        },StampScope::source)
        : g_world_preparations.consume(ticket,current,[&](const auto &work) {
            if (work.group.index()+1!=header.arg1) throw std::logic_error("world scene marker type mismatch");
#ifdef PS2_GPU
            if (const auto *value=std::get_if<std::shared_ptr<scene_source::WorldUvValue>>(&work.group))
                gpu::prepare_world_uv(*value);
            else if(const auto *value=std::get_if<scene_source::WorldMeshResource>(&work.group))
                gpu::prepare_world_geometry(*value);
            else if(const auto *value=std::get_if<ImageUploadWork>(&work.group))
                gpu::publish_image(value->view());
            else if(const auto *value=std::get_if<ImageRetirement>(&work.group))
                retire_image_binding(value->object);
            else
                apply_native_display(std::get<::at1::display_resources::Turn>(work.group));
#endif
        },StampScope::source);
    if (status==Delivery::unknown_ticket)
        throw std::logic_error("expired world scene marker");
    if (header.arg0)
        throw std::logic_error("world scene object overtook an unfinished material transfer");
}

// Saving resolves native UV history once, after prior ordered scene work.
// The request owns its completion word until the render-side wake finishes.
struct WorldUvReadback : std::enable_shared_from_this<WorldUvReadback> {
    std::span<const std::shared_ptr<scene_source::WorldUvValue>> values;
    std::span<std::array<std::uint32_t,2>> result;
    std::atomic<std::uint32_t> done{};
    bool accepted{};
    std::exception_ptr error;
};
bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>> values,
                      std::span<std::array<std::uint32_t,2>> result) {
#ifdef PS2_GPU
    if (!gpu_on() || values.size()!=result.size()) return false;
    if (!queue::active()) return gpu::resolve_world_uv(values,result);
    if (queue::role()!=queue::Role::Emulation) return false;
    auto request=std::make_shared<WorldUvReadback>();
    request->values=values;request->result=result;
    const auto pointer=reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kWorldUvResolve,0,0,&pointer,sizeof pointer);
    queue::outbox().flush();
    for (auto done=request->done.load(std::memory_order_acquire);!done;done=request->done.load(std::memory_order_acquire))
        queue::wait(request->done,done);
    if (request->error) std::rethrow_exception(request->error);
    return request->accepted;
#else
    (void)values;(void)result;
    return false;
#endif
}
void consume_world_uv_readback(const queue::Header &header,const std::uint8_t *payload) {
    if (header.bytes!=sizeof(std::uintptr_t)) throw std::logic_error("invalid world UV state request");
    std::uintptr_t pointer;
    std::memcpy(&pointer,payload,sizeof pointer);
    auto request=reinterpret_cast<WorldUvReadback *>(pointer)->shared_from_this();
    try {
#ifdef PS2_GPU
        request->accepted=gpu_on() && gpu::resolve_world_uv(request->values,request->result);
#endif
    } catch (...) { request->error=std::current_exception(); }
    request->done.store(1,std::memory_order_release);
    queue::notify(request->done);
}

struct NativeCaptureRequest : std::enable_shared_from_this<NativeCaptureRequest> {
    ::at1::display_resources::CaptureTile source;
    std::array<std::uint8_t,::at1::display_resources::capture_tile_bytes> result;
    std::atomic<std::uint32_t> done{};
    bool accepted{};
    std::exception_ptr error;
};
bool capture_native_color(Cpu &,const ::at1::display_resources::CaptureTile &source,
                          std::span<std::uint8_t,::at1::display_resources::capture_tile_bytes> result) {
#ifdef PS2_GPU
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active())return gpu::capture_tile(source,result);
    if(queue::role()!=queue::Role::Emulation || !gif::authored_path3_boundary())return false;
    auto request=std::make_shared<NativeCaptureRequest>();request->source=source;
    const auto pointer=reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeCapture,0,0,&pointer,sizeof pointer);
    queue::outbox().flush();
    for(auto done=request->done.load(std::memory_order_acquire);!done;done=request->done.load(std::memory_order_acquire))
        queue::wait(request->done,done);
    if(request->error)std::rethrow_exception(request->error);
    if(request->accepted)std::copy(request->result.begin(),request->result.end(),result.begin());
    return request->accepted;
#else
    (void)source;(void)result;return false;
#endif
}
void consume_native_capture(const queue::Header &header,const std::uint8_t *payload) {
    if(header.bytes!=sizeof(std::uintptr_t))throw std::logic_error("invalid native capture request");
    std::uintptr_t pointer;std::memcpy(&pointer,payload,sizeof pointer);
    auto request=reinterpret_cast<NativeCaptureRequest *>(pointer)->shared_from_this();
    try {
        if(header.arg0)throw std::logic_error("native capture overtook an unfinished transfer");
#ifdef PS2_GPU
        request->accepted=gpu_on() && gpu::capture_tile(request->source,request->result);
#endif
    } catch(...) {request->error=std::current_exception();}
    request->done.store(1,std::memory_order_release);queue::notify(request->done);
}

bool valid_native_display(const ::at1::display_resources::Turn &turn) {
    namespace display=::at1::display_resources;
    const auto &r=turn.resources;
    return r && r->object && r->epoch && r->lifetime && r->colors[0] && r->colors[1] && r->depth &&
        r->colors[0]!=r->colors[1] && r->colors[0]!=r->depth && r->colors[1]!=r->depth &&
        r->spec==display::SurfaceSpec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16} &&
        r->scanout==display::Scanout{640,448,true,false} && turn.serial &&
        turn.draw_bank==(turn.source_counter&1u) && turn.present_bank==(turn.draw_bank^1u) &&
        turn.viewport==display::Viewport{0,0,640,448} && !turn.clear.depth &&
        (!turn.initializing || turn.source_counter<2);
}

void update_native_display_control(const ::at1::display_resources::Turn &turn) {
    const std::uint64_t dispfb=(turn.present_bank ? 0u : 140u)|(10u<<9)|(1u<<15);
    const bool new_picture=dispfb!=g_dispfb[1];
    g_native_display_control=turn;
    g_pmode=0x66;g_smode2=1;g_dispfb[1]=dispfb;
    g_display[1]=636ull|(50ull<<12)|(3ull<<23)|(2559ull<<32)|(447ull<<44);
    g_bgcolor=0;
    if(new_picture)kernel::pace_picture();
}

bool submit_native_display(const ::at1::display_resources::Turn &turn) {
#ifdef PS2_GPU
    if(!gpu_on() || !valid_native_display(turn))return false;
    if(queue::active()) {
        if(!submit_world_work(g_world_preparations,5,WorldPreparation{turn}))return false;
    } else apply_native_display(turn);
    update_native_display_control(turn);
    return true;
#else
    (void)turn;return false;
#endif
}

void apply_native_display(const ::at1::display_resources::Turn &turn) {
    if(!valid_native_display(turn))throw std::logic_error("invalid native display material");
    const std::uint64_t frame=(turn.draw_bank ? 0u : 140u)|(10u<<16)|(1u<<24);
    for(unsigned i=0;i<2;++i) {
        auto &context=g_state.ctx[i];
        context.frame=frame;context.zbuf=280u|(10ull<<24);
        context.xyoffset=0x0000720000006c00ull;
        context.scissor=(639ull<<16)|(447ull<<48);
        context.test=i ? 0x50000u : 0x30000u;
    }
    g_state.prmodecont=1;g_state.colclamp=1;g_state.dthe=0;
    g_state.prim=6;g_state.count=0;g_state.q=1.f;
    g_state.rgbaq=(0x3f800000ull<<32)|turn.clear.rgba;
    ++g_setup_generation;
#ifdef PS2_GPU
    if(gpu_on())gpu::publish_display(turn);
#endif
}

void retire_image_binding(std::uint64_t object) {
    const auto retired=[&](std::uint64_t value) {
        return object ? value==object : !(value&at1_tim2_transfer::kNativeSourceBit);
    };
    for(auto &binding:g_world_material_bindings) {
        if(retired(binding.image.object))binding.image={};
        if(retired(binding.palette.image.object))binding.palette={};
        for(auto &mip:binding.mips)if(retired(mip.object))mip={};
    }
#ifdef PS2_GPU
    gpu::retire_images(object);
#endif
}

bool submit_world_material(Cpu &,unsigned display,const scene_source::MaterialTail &tail) {
#ifdef PS2_GPU
    if (!gpu_on()) return false;
    if (!queue::active()) { apply_world_tail(tail); return true; }
    if (queue::role()!=queue::Role::Emulation || !gif::authored_path3_boundary()) return false;
    queue::outbox().post(queue::kWorldMaterial,0,display,&tail,sizeof tail);
    return true;
#else
    (void)display;(void)tail;
    return false;
#endif
}

void retire_world_geometry(std::uint32_t begin,unsigned bytes) {
#ifdef PS2_GPU
    if (!bytes || !gpu_on()) return;
    if (queue::active()) queue::post(queue::kWorldRetire,begin,bytes,nullptr,0);
    else gpu::retire_world_geometry(begin,bytes);
#else
    (void)begin;(void)bytes;
#endif
}

// Ordinary source-bound packet/sprite replacements still use a synchronous
// admission. Native text has a single mandatory owner: the request transfers
// its immutable instance geometry in the same FIFO, without waiting for ACK.
enum class TitleOp { none, begin, finish, cancel };
enum class FmvOp { none, begin, finish };
enum class NewGameOp { none, begin, finish };
struct NativeUiRequest : std::enable_shared_from_this<NativeUiRequest> {
    const at1::native_ui::Canvas *canvas = nullptr;
    // Mandatory text requests transfer their allocation to the ordered render owner.
    std::optional<at1::native_ui::Canvas> owned_ink{};
    const at1::window_ui::Canvas *window = nullptr;
    const at1::battle_numbers::Draw *numbers = nullptr;
    const at1_title_backdrop::Plan *title = nullptr;
    std::uint64_t title_id{};
    TitleOp title_op{};
    at1_fmv::Frame *movie_frame{};
    std::uint64_t movie_id{};
    FmvOp movie_op{};
    at1_new_game_transition::Frame new_game_frame{};
    std::uint64_t new_game_id{};
    NewGameOp new_game_op{};
    std::atomic<std::uint32_t> done{0};
    bool accepted = false;
};
std::uint64_t g_native_ui_accepted = 0, g_native_ui_refused = 0;
std::uint64_t g_native_packets_rendered = 0, g_native_prompts_rendered = 0;
std::atomic<std::uint64_t> g_native_hse_sprites{};
std::atomic<unsigned> g_native_tim2_formats[64]{};
std::atomic<unsigned> g_native_tim2_completed{};
bool native_sprite_ready();
void render_title_band(unsigned block,std::span<const std::uint8_t> tiled);
#ifdef PS2_GPU
// The verified title image owns the upload. This flag applies only to the
// compatibility transfer bookkeeping within that one synchronous capture.
bool g_title_skip_uploads{};
void retire_title_sprite(const at1_title_backdrop::Plan &, unsigned sprite);
void retire_rgb24_transfer(unsigned block,unsigned tile_count,unsigned page=0);
#endif
struct TitleCapture : OrderedGifCapture<std::max(at1_title_backdrop::max_capture_qwc, at1_title_backdrop::strip_stream_qwc)> {
    at1_title_backdrop::Plan plan{};
    std::vector<std::uint8_t> snapshot;
#ifdef PS2_GPU
    using Band=at1_title_backdrop::CompactBandDma;
    static constexpr unsigned band_qwc=at1_title_backdrop::strip_qwc-at1_title_backdrop::strip_tail_qwc;
    struct StagedBand {
        unsigned raw_offset, strip;
        bool keyed;
    };
    struct Strip {
        unsigned upload, draw;
        bool typed;
    };
    std::array<StagedBand,at1_title_backdrop::strips> bands;
    unsigned typed_bands{};

    unsigned scratch_block() const { return plan.tex0 & 0x3fffu; }
    std::span<const std::uint8_t> strip_bytes(unsigned strip) const {
        return plan.layers[0].rgb.subspan(strip*Band::byte_count,Band::byte_count);
    }
    unsigned tape_qwc() const { return used+typed_bands*band_qwc; }
    bool stage_band(const Band::Source &band,std::span<const std::uint8_t> tiled) {
        namespace title=at1_title_backdrop;
        const auto offset=tape_qwc();
        const auto strip=offset/title::strip_qwc;
        if (!id || !plan.draw_only || plan.direct || plan.count!=1 || band.block!=scratch_block() ||
            strip>=bands.size() || offset%title::strip_qwc || plan.layers[0].rgb.size()!=title::rgb_bytes ||
            tiled.size()!=Band::byte_count || std::memcmp(strip_bytes(strip).data(),tiled.data(),tiled.size())) return false;
        // The offset and actual bytes are independent of the source hint. A
        // mismatched hint cannot name a strip; the whole draw still needs the
        // exact upload, TEXFLUSH and sprite tape at this authenticated owner.
        bands[typed_bands++]={used,strip,band.owner==id && band.strip==strip};
        return true;
    }
    bool qualify_bands(at1_title_backdrop::Sampling sampling,std::span<Strip> proof) const {
        namespace title=at1_title_backdrop;
        if (tape_qwc()!=title::strip_stream_qwc) return false;
        const auto raw=stream();
        unsigned offset=0, band=0;
        for (unsigned i=0;i<proof.size();++i) {
            const bool typed=band<typed_bands && bands[band].strip==i;
            const auto size=typed ? title::strip_tail_qwc : title::strip_qwc;
            if (size>raw.size()-offset) return false;
            const auto packet=raw.subspan(offset,size);
            if (typed) {
                if (bands[band++].raw_offset!=offset ||
                    !title::qualify_strip_tail(packet,plan,sampling,i)) return false;
            } else {
                auto strip_plan=plan;
                strip_plan.y+=i*title::strip_height*16;
                title::Sampling first;
                if (!title::qualify(packet,strip_plan,sampling,first,nullptr,i)) return false;
            }
            proof[i]={offset,offset+size-gif::packed_image_sprite_qwc,typed};
            offset+=size;
        }
        return offset==raw.size() && band==typed_bands;
    }

    template<class Drain,class Emit>
    void deliver_bands(Drain &&drain,Emit &&emit) {
        unsigned band=0;
        const auto emit_at=[&](unsigned offset) {
            while (band<typed_bands && bands[band].raw_offset==offset) emit(bands[band++].strip);
        };
        const auto end=used;
        drain([&](int path,const std::uint8_t *data,unsigned qwc) {
            emit_at(static_cast<unsigned>(reinterpret_cast<const Reg128 *>(data)-bytes.data()));
            gif::render(path,data,qwc);
        });
        emit_at(end);
        assert(band==typed_bands);
    }
    using ScratchRgb=std::array<std::uint8_t,at1_new_game_transition::band_bytes>;
    bool publish_scratch(unsigned strip,ScratchRgb &rgb) const {
        if (!gpu::upload_authored_rgb24_scratch) return false;
        namespace scratch=at1_new_game_transition;
        static_assert(Band::byte_count==scratch::band_bytes && at1_title_backdrop::width==scratch::width);
        const auto source=strip_bytes(strip);
        for (unsigned tile=0;tile<scratch::band_tiles;++tile)
            for (unsigned row=0;row<scratch::tile;++row) {
                constexpr unsigned stride=scratch::tile*3;
                std::memcpy(rgb.data()+scratch::linear_offset(tile,row),
                            source.data()+tile*scratch::tile_bytes+row*stride,stride);
            }
        const auto block=scratch_block();
        if (!gpu::upload_authored_rgb24_scratch(block,rgb)) return false;
        retire_rgb24_transfer(block,scratch::band_tiles);
        return true;
    }
    static void report_scratch(unsigned replaced) {
        static bool reported=false;
        if (!replaced || reported) return;
        reported=true;
        std::fprintf(stderr,"[native-backdrop] scratch-ct24 strips=%u retired_image=%u\n",
            replaced,replaced*at1_new_game_transition::band_tiles);
    }
    void publish_bands(std::span<const Strip> proof) {
        struct Cut { unsigned begin,end,strip; bool upload; };
        std::array<Cut,at1_title_backdrop::strips*2> cuts;
        unsigned count=0;
        for (unsigned strip=0;strip<proof.size();++strip) {
            const auto &item=proof[strip];
            if (!item.typed && gpu::upload_authored_rgb24_scratch)
                cuts[count++]={item.upload,item.upload+band_qwc,strip,true};
            cuts[count++]={item.draw,item.draw+gif::packed_image_sprite_qwc,strip,false};
        }
        ScratchRgb rgb;
        unsigned replaced=0;
        deliver_bands([&](auto render) {
            replay_retiring(count,[&](unsigned i) {
                return std::array{cuts[i].begin,cuts[i].end};
            },render,[&](unsigned i) {
                const auto &cut=cuts[i];
                if (cut.upload) {
                    const bool accepted=publish_scratch(cut.strip,rgb);
                    replaced+=accepted;
                    return accepted;
                }
                retire_title_sprite(plan,cut.strip);
                return true;
            });
        },[&](unsigned strip) {
            if (publish_scratch(strip,rgb)) ++replaced;
            else render_title_band(scratch_block(),strip_bytes(strip));
        });
        report_scratch(replaced);
        static bool reported=false;
        if (!reported && typed_bands==at1_title_backdrop::strips &&
            std::ranges::all_of(std::span(bands).first(typed_bands),&StagedBand::keyed)) {
            reported=true;
            std::fprintf(stderr,"[native-backdrop] compact-title-renderer bands=%u direct_uploads=%u\n",typed_bands,replaced);
        }
        clear_plan();
    }
#endif
    void clear_plan() {
#ifdef PS2_GPU
        typed_bands=0;
#endif
        plan = {};
        snapshot.clear();
    }
    void replay() {
#ifdef PS2_GPU
        if (typed_bands) {
            deliver_bands([&](auto render) { OrderedGifCapture::replay(render); },
                [&](unsigned strip) { render_title_band(scratch_block(),strip_bytes(strip)); });
        } else
#endif
        OrderedGifCapture::replay(gif::render);
        clear_plan();
    }
#ifdef PS2_GPU
    void publish(std::span<const unsigned> draw_offsets) {
        struct UploadScope {
            UploadScope() { g_title_skip_uploads = true; }
            ~UploadScope() { g_title_skip_uploads = false; }
        } uploads;
        replay_retiring_sprites(draw_offsets,gif::render,[&](unsigned sprite) { retire_title_sprite(plan,sprite); });
        clear_plan();
    }
#endif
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
    if (h.type == queue::kGif && h.arg0 == 3 &&
#ifdef PS2_GPU
        (!g_title_capture.typed_bands || h.arg1<=at1_title_backdrop::strip_stream_qwc-g_title_capture.tape_qwc()) &&
#endif
        g_title_capture.append(payload,h.arg1,h.bytes)) return true;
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
        if (transfer_blocked || !gpu_on() || !native_sprite_ready() || !gif::native_ui_render_ready()) return false;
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
        std::array<TitleCapture::Strip,at1_title_backdrop::strips> proof;
        if (!native_sprite_ready() || !gif::native_ui_render_ready() || !strip_draw_state(capture.plan,g_state) ||
            !capture.qualify_bands(sampling,proof) || !gpu::prepare_title(g_state,capture.plan)) {
            capture.replay();
            return false;
        }
        capture.publish_bands(proof);
        return true;
    }
    std::array<unsigned,2> offsets{};
    const auto draws = std::span(offsets).first(capture.plan.direct ? 0u : std::min(capture.plan.count,2u));
    at1_title_backdrop::PacketMismatch mismatch;
    if (!at1_title_backdrop::qualify(capture.stream(),capture.plan,sampling,first,&mismatch,0,draws)) {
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
    capture.publish(draws);
    return true;
#else
    (void)request;
    (void)transfer_blocked;
    return false;
#endif
}
thread_local at1_new_game_transition::Snapshot g_new_game_snapshot;
void render_movie_column(at1_fmv::MovieColumnDma::Source, std::span<const std::uint8_t>, bool upload=true);
#ifdef PS2_GPU
OrderedGifCapture<at1_fmv::transaction_qwc, 1024> g_fmv_capture;
OrderedGifCapture<at1_new_game_transition::stream_qwc> g_new_game_capture;

struct NewGameBand {
    std::uint64_t id{}, layout{};
    at1_new_game_transition::OldBand source;
    std::optional<at1_new_game_transition::PairPacket> packet;
};
NewGameBand g_new_game_band;
const at1_new_game_transition::OldBand *g_new_game_band_kick{};
struct AuthoredBandWork {
    std::uint64_t id{};
    std::optional<at1_new_game_transition::PairPacket> packet;
    std::unique_ptr<at1_new_game_transition::ScratchImage> image;
    // No payload cancels the first-band draw lease.
};
// One outstanding marker per authored scratch IMAGE, in the original GIF
// order. EE can enqueue the entire pair before render reaches any of it;
// the byte rings fit it already. Bound optional ownership by one full pair,
// without a drain or a retry when even that budget is occupied.
authored_scene::transport::WorkPool<at1_new_game_transition::pair_kicks, AuthoredBandWork> g_authored_bands;

struct NewGameScratchCapture {
    OrderedGifCapture<at1_new_game_transition::pair_upload_qwc, at1_new_game_transition::pair_image_messages> gif;
    std::optional<at1_new_game_transition::ScratchImage> image;
    std::uint64_t layout{}, first_band{};
};
NewGameScratchCapture g_new_game_scratch;
bool trace_display();

bool stage_new_game_scratch(const queue::Header &h, const std::uint8_t *payload) {
    namespace ng = at1_new_game_transition;
    auto &capture = g_new_game_scratch;
    if (!capture.image) return false;
    auto &gif = capture.gif;
    const auto &image = *capture.image;
    // Require the actual ordinary PATH3 envelope (no provenance stripping).
    // A late mismatch must deliver the collected prefix *before* this item.
    if (capture.layout != authored_scene::source_stamp(1).layout || !native_sprite_ready() || trace_display() ||
        h.type != queue::kGif || h.arg0 != 3 || h.arg1 > ng::image_qwc || h.bytes != h.arg1 * 16 ||
        !ng::match_band_image(gif.messages, {reinterpret_cast<const Reg128 *>(payload), h.arg1}, image.rgb, image.block) ||
        !gif.append(payload, h.arg1, h.bytes)) {
        capture.image.reset();
        capture.first_band=0;
        gif.replay(ps2::gif::render);
        return false;
    }
    if (gif.messages != ng::pair_image_messages) return true;

    // Commit the typed upload before the next FIFO item or sprite can read
    // scratch. The original capture is still owned until the GPU accepts it.
    const auto first_band=std::exchange(capture.first_band,0);
    if (gpu::upload_authored_rgb24_scratch && gpu::upload_authored_rgb24_scratch(image.block, image.rgb)) {
        retire_rgb24_transfer(image.block,ng::band_tiles);
        gif.discard();
        if (first_band)
            g_new_game_band={first_band,capture.layout,{std::move(capture.image->rgb),image.block},{}};
        static bool reported = false;
        if (!reported) {
            reported = true;
            std::fputs("[native-new-game] result=scratch-ct24 source=old/current tiles=80 retired_gif=161\n", stderr);
        }
    } else {
        gif.replay(ps2::gif::render);
    }
    capture.image.reset();
    return true;
}

bool offer_authored_band(AuthoredBandWork &&work) noexcept {
    if (!queue::active() || queue::role() != queue::Role::Emulation) return false;
    return g_authored_bands.try_publish(authored_scene::source_stamp(1),std::move(work),[](const auto &ticket) noexcept {
        return queue::outbox().try_post(queue::kAuthoredBand,0,0,&ticket,sizeof ticket);
    }) == authored_scene::transport::Publish::queued;
}

void report_new_game_band(const char *result) {
    static unsigned budget = 40; // render thread only
    if (budget) {
        --budget;
        std::fprintf(stderr,"[native-new-game-band] source=%llu result=%s images=%u\n",
            static_cast<unsigned long long>(tail_trace::source_frame), result, at1_new_game_transition::pair_image_messages);
    }
}

// Once the typed IMAGE is accepted, vblank/present can run before the
// producer supplies the packet. Another GIF item or an unexpected ticket
// revokes the lease. The first kick still requires the original PATH3 bytes.
std::optional<at1_new_game_transition::OldBand> observe_new_game_band_message(const queue::Header &h,
                                                                             const std::uint8_t *payload) {
    namespace ng = at1_new_game_transition;
    auto &band = g_new_game_band;
    if (!band.id) return {};
    if (band.layout != authored_scene::source_stamp(1).layout) { band={}; return {}; }
    if (h.type == queue::kAuthoredBand) return {}; // consumes and validates the ticket below
    if (!band.packet && (h.type == queue::kVblank || h.type == queue::kPresent)) return {};
    const char *reason = "interleaved";
    if (band.packet && h.type == queue::kGif && h.arg0 == 3 && h.bytes == std::size_t(h.arg1) * 16 &&
        h.arg1 <= ng::image_qwc) {
        const std::span<const Reg128> gif(reinterpret_cast<const Reg128 *>(payload), h.arg1);
        if (gpu_on() && native_sprite_ready() && gif::native_ui_render_ready() && !g_title_skip_uploads &&
            ng::qualify_old_band_packet(gif, *band.packet, band.source, g_state)) {
            auto source = std::move(band.source);
            band = {};
            return source;
        }
        reason = "packet-or-registers";
    }
    report_new_game_band(reason);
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
            !g_title_capture.id && !g_fmv_capture.id && !g_new_game_capture.id;
        if (value.image) {
            if (ready && !band.id &&
                !g_new_game_scratch.image && value.image->rgb.size() == at1_new_game_transition::band_bytes) {
                g_new_game_scratch.image.emplace(std::move(*value.image));
                g_new_game_scratch.layout = work.stamp.layout;
                g_new_game_scratch.first_band = value.id;
            }
        } else if (band.id) {
            if (band.id==value.id && value.packet && ready && !band.packet) band.packet=value.packet;
            else {
                report_new_game_band(!value.packet ? "source-cancel" : "send-frontier");
                band={};
            }
        }
    });
    if (status!=transport::Delivery::delivered) band={};
}

bool render_new_game(const NativeUiRequest &request, bool transfer_blocked) {
    namespace ng = at1_new_game_transition;
    auto &capture = g_new_game_capture;
    const bool ready = !transfer_blocked && gpu_on() && native_sprite_ready() && !trace_display() &&
        gif::native_ui_render_ready() && !g_title_capture.id && !g_fmv_capture.id;
    if (request.new_game_op == NewGameOp::begin) {
        if (!ready || capture.id || !request.new_game_id) return false;
        capture.id = request.new_game_id;
        return true;
    }
    if (capture.id != request.new_game_id) return false;
    if (!ready || !ng::qualify(capture.stream(), request.new_game_frame)) {
        capture.replay(gif::render);
        return false;
    }
    // One real host-to-local CT24 IMAGE, not a sprite or window overlay.
    // The normal upload backend owns VRAM, the high byte and PC-scene mirrors.
    const auto frame = request.new_game_frame;
    State transfer{};
    transfer.bitbltbuf = ng::ct24;
    transfer.trxpos = ng::tile_position(0,frame.page);
    transfer.trxreg = ng::width | (std::uint64_t(ng::height)<<32);
    gpu::image_begin(transfer);
    gpu::image_data_resident(frame.rgb.data(), frame.rgb.size());
    retire_rgb24_transfer(0,ng::tiles,frame.page);
    capture.discard();
    static unsigned reported_pages{};
    if (const unsigned bit = frame.page ? 2u : 1u; !(reported_pages & bit)) {
        reported_pages |= bit;
        std::fprintf(stderr, "[native-new-game] page=%u result=whole-ct24\n", frame.page);
    }
    return true;
}

at1_fmv::FrameMaterial g_fmv_material;

void retire_fmv_strip(const at1_fmv::PreparedFrame &, unsigned strip);

struct MovieColumnCapture {
    using Column=at1_fmv::MovieColumnDma;
    struct OwnedColumn {
        Column::Source source;
        unsigned raw_offset;
        std::array<std::uint8_t,at1_fmv::strip_bytes> storage;
        auto pixels() const { return std::span(storage).first(Column::payload_bytes(source.record)); }
    };
    std::array<OwnedColumn,at1_fmv::strip_count> columns;
    unsigned used{};

    unsigned qwords() const {
        return used ? used*(at1_fmv::upload_header_qwc+Column::qwc(columns[0].source.record)) : 0;
    }
    unsigned remaining() const {
        return at1_fmv::transaction_qwc-g_fmv_capture.used-qwords();
    }
    bool append(Column::Source source,std::span<const std::uint8_t> pixels) {
        if (!g_fmv_capture.id || source.lease!=g_fmv_capture.id || !Column::valid(source,pixels.size()) ||
            used>=columns.size() || at1_fmv::upload_header_qwc+Column::qwc(source.record)>remaining() ||
            (used && (source.column<=columns[used-1].source.column ||
                source.block!=columns[0].source.block || source.record!=columns[0].source.record))) return false;
        auto &column=columns[used++];
        column.source=source;
        column.raw_offset=g_fmv_capture.used;
        std::memcpy(column.storage.data(),pixels.data(),pixels.size());
        return true;
    }

    // Gaps can contain genuine untyped uploads if admission declined at STR.
    // Their raw bytes remain in the original buffer, at the same frontiers
    // as the sprite tails and any unrelated messages.
    void deliver(const at1_fmv::PreparedFrame *frame=nullptr,std::span<const unsigned> draws={},
                 bool terminal_only=false) {
        unsigned column=0;
        const auto emit_to=[&](unsigned offset) {
            while (column<used && columns[column].raw_offset==offset) {
                const auto &item=columns[column++];
                render_movie_column(item.source,item.pixels(),!terminal_only || column==used);
            }
        };
        const auto render=[&](int path,const std::uint8_t *data,unsigned qwc) {
            const auto *words=reinterpret_cast<const Reg128 *>(data);
            emit_to(static_cast<unsigned>(words-g_fmv_capture.bytes.data()));
            gif::render(path,data,qwc);
        };
        const auto end=g_fmv_capture.used;
        if (frame) {
            g_fmv_capture.replay_retiring_sprites(draws,render,[&](unsigned strip) { retire_fmv_strip(*frame,strip); });
        } else {
            g_fmv_capture.replay(render);
        }
        emit_to(end);
        assert(column==used);
        used=0;
    }

    std::optional<at1_fmv::PacketWitness> witness(const at1_fmv::Frame &frame,
            std::array<unsigned,at1_fmv::strip_count> &draws,at1_fmv::Refusal *why) const {
        using namespace at1_fmv;
        const auto g=geometry(frame.record);
        if (why) why->stage="column-extent";
        if (!g.scale || frame.record!=columns[0].source.record || frame.tbp!=columns[0].source.block ||
            frame.pixels.size()!=g.decoded_width()*g.decoded_height() ||
            frame.x>65535u-width*16 || frame.y>65535u-height*16) return {};
        constexpr auto row_bytes=strip_width*sizeof(std::uint32_t);
        const auto same=[](const Reg128 &q,std::uint64_t low,std::uint64_t high) {return q.d[0]==low && q.d[1]==high;};
        const auto raw=g_fmv_capture.stream();
        const auto raw_upload=upload_header_qwc+Column::qwc(frame.record);
        unsigned offset=0, column=0;
        std::uint64_t tex0=0;
        for (unsigned i=0;i<g.strips();++i) {
            const std::uint8_t *pixels;
            if (column<used && columns[column].source.column==i) {
                const auto &item=columns[column++];
                if (item.raw_offset!=offset) return {};
                pixels=item.pixels().data();
            } else {
                if (why) why->stage="column-upload";
                if (raw_upload>raw.size()-offset || !qualify_upload_header(raw.data()+offset,frame.tbp,g,same)) return {};
                pixels=reinterpret_cast<const std::uint8_t *>(raw.data()+offset+upload_header_qwc);
                offset+=raw_upload;
            }
            if (why) why->stage="column-tail";
            if (draw_qwc>raw.size()-offset) return {};
            if (!i) tex0=raw[offset+4].d[0];
            if (!qualify_draw_tail(raw.data()+offset,frame,g,i,tex0,same)) return {};
            for (unsigned y=0;y<g.decoded_height();++y) {
                const auto *expected=frame.pixels.data()+y*g.decoded_width()+i*strip_width;
                if (std::memcmp(expected,pixels+y*row_bytes,row_bytes)) {
                    if (why) why->stage="column-image";
                    return {};
                }
            }
            draws[i]=offset+draw_qwc-gif::packed_image_sprite_qwc;
            offset+=draw_qwc;
        }
        if (offset!=raw.size() || column!=used) return {};
        return packet_witness(frame,g,tex0);
    }
} g_movie_columns;

struct MovieCounters {
    using Column=at1_fmv::MovieColumnDma;
    unsigned accepted{}, refused{}, opening{}, ending{}, roll{}, roll_refused{}, opening_ct32{};
    unsigned avan{}, avan_refused{}, avan_ct32{};
    std::array<unsigned,Column::last_roll-Column::first_roll+1> roll_ct32{};
    std::array<unsigned,Column::last_loop-Column::first_loop+1> loop_ct32{};
};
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
    if (!own && g_movie_columns.used) {
        if (h.type==queue::kGif && h.arg0==3 && h.arg1<=g_movie_columns.remaining() &&
            g_fmv_capture.append(payload,h.arg1,h.bytes)) return true;
        g_movie_columns.deliver();
        return false;
    }
    return g_fmv_capture.stage(h,payload,own,gif::render);
}

bool render_fmv(NativeUiRequest &request, bool transfer_blocked) {
    const bool ready = !transfer_blocked && gpu_on() && gpu::can_draw_fmv() &&
        native_sprite_ready() && gif::native_ui_render_ready();
    if (request.movie_op == FmvOp::begin) {
        if (!ready || g_title_capture.id || g_fmv_capture.id || !request.movie_id) return false;
        g_fmv_capture.id = request.movie_id;
        return true;
    }
    const auto staged = g_fmv_capture.used+g_movie_columns.qwords();
    const auto picture = request.movie_frame ? request.movie_frame->picture : 0;
    const auto record = request.movie_frame ? request.movie_frame->record : 0;
    auto &counts = g_fmv_counts;
    const auto *movie = at1_fmv::retail_movie(record);
    const bool roll = movie && movie->family == at1_fmv::MovieFamily::roll;
    const bool avan = record == at1_fmv::avan_record;
    const bool log_refusal = (roll ? counts.roll_refused : counts.refused) < 4;
    at1_fmv::Refusal why;
    const auto before = g_state.ctx[0];
    const unsigned prmodecont = g_state.prmodecont, scanmsk = g_state.scanmsk;
    bool committed=false;
    if (g_movie_columns.used && g_fmv_capture.id==request.movie_id) {
        auto *frame=request.movie_frame;
        if (log_refusal && (!ready || !frame)) why.stage=!ready ? "owner" : "frame";
        std::array<unsigned,at1_fmv::strip_count> draws;
        if (ready && frame) if (const auto packet=g_movie_columns.witness(*frame,draws,log_refusal ? &why : nullptr))
            if (auto prepared=at1_fmv::prepare_witness(*packet,*frame,g_state,g_fmv_material,log_refusal ? &why : nullptr)) {
                using Column=at1_fmv::MovieColumnDma;
                const auto typed_columns=g_movie_columns.used;
                const auto strips=prepared->geometry.strips();
                // Both 1x producers only need the final scratch image after
                // their whole frame proves every upload and excludes aliasing.
                g_movie_columns.deliver(&*prepared,std::span(draws).first(strips),
                                        Column::terminal_upload_only(record) && typed_columns==strips);
                if (typed_columns==strips) {
                    auto &typed=avan ? counts.avan_ct32 : record==35 ? counts.opening_ct32 :
                        Column::looping(record) ? counts.loop_ct32[record-Column::first_loop] :
                        counts.roll_ct32[record-Column::first_roll];
                    if (++typed==1)
                        std::fprintf(stderr,"[native-fmv] record=%u compact-ct32 columns=%u\n",record,typed_columns);
                }
                committed=true;
            }
        if (!committed) g_movie_columns.deliver();
    } else {
        committed=at1_fmv::commit(g_fmv_capture,request.movie_id,request.movie_frame,g_state,g_fmv_material,
            ready,gif::render,retire_fmv_strip,log_refusal ? &why : nullptr);
    }
    if (committed) {
        ++counts.accepted;
        if (avan) ++counts.avan;
        if (movie && movie->family == at1_fmv::MovieFamily::opening) ++counts.opening;
        else if (movie && movie->family == at1_fmv::MovieFamily::ending) ++counts.ending;
        else if (roll) ++counts.roll;
    } else {
        ++counts.refused;
        if (avan) ++counts.avan_refused;
        if (roll) ++counts.roll_refused;
    }
    if (committed ? (roll ? counts.roll : counts.accepted) <= 4 : log_refusal)
        std::fprintf(stderr,"[native-fmv] record=%u picture=%u qwc=%u result=%s retired_strip_draws=%u\n",
                     record,picture,staged,committed ? "one-whole-draw" : "original-path",
                     committed ? at1_fmv::geometry(record).strips() : 0u);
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
#ifdef PS2_GPU
bool render_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket,
                     bool blocked) {
    if (blocked || !native_sprite_ready() || !gif::native_ui_render_ready()) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,ticket);
        return false;
    }
    return gpu::dialogue_scope(edge,ticket);
}
bool submit_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    if (!queue::active())return render_dialogue(edge,ticket,!gif::native_ui_transfer_ready());
    if (queue::role()!=queue::Role::Emulation)return false;
    return queue::outbox().try_post(queue::kNativeDialogue,0,std::uint32_t(edge),&ticket,sizeof ticket);
}
#endif

bool submit_native_ui(const at1::native_ui::Canvas &canvas) {
    if (!at1::native_ui::valid(canvas)) return false;
    if (!queue::vu_active() && !gif::native_ui_transfer_ready()) return false;
    if (!queue::active()) {return render_native_ui(canvas);}
    if (queue::role() != queue::Role::Emulation) return false;
    if(canvas.ink) {
        auto request=std::make_unique<NativeUiRequest>();
        request->owned_ink=canvas; // only an immutable geometry lease + draw values
        request->canvas=&*request->owned_ink;
        const auto pointer=reinterpret_cast<std::uintptr_t>(request.get());
        // arg1=1 transfers ownership instead of borrowing until an ACK.
        // FIFO order and the VU PATH3 gate are unchanged. Normal queue
        // backpressure is allowed; there is no per-text render receipt wait.
        queue::post(queue::kNativeUi,0,1,&pointer,sizeof pointer);
        (void)request.release();
        return true;
    }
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

#ifdef PS2_GPU
void retire_rgb24_transfer(unsigned block,unsigned tile_count,unsigned page) {
    namespace ng = at1_new_game_transition;
    // The authenticated chain contains only the same tile extent and
    // host-to-local writes. No intermediate register value has a reader.
    g_state.bitbltbuf = ng::ct24 | (std::uint64_t(block) << 32);
    g_state.trxreg = ng::tile | (std::uint64_t(ng::tile) << 32);
    g_state.trxpos = ng::tile_position(tile_count-1,page);
    g_state.trxdir = 0;
    g_transfer = Transfer{.active = true};
    g_carried = 0;
    g_writes[0x50]++;
    g_writes[0x51] += tile_count;
    g_writes[0x52]++;
    g_writes[0x53] += tile_count;
    g_setup_generation += 2 + 2*tile_count;
    gif::complete_rgb24_upload(tile_count);
}
#endif

void feed_image(const std::uint8_t *data, std::size_t bytes) {
#ifdef PS2_GPU
    if (!g_title_skip_uploads && gpu_on() && (g_state.trxdir & 3u) == 0) gpu::image_data(data, bytes);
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

void load_world_palette(std::uint64_t tex0,const scene_source::PaletteSource &source) {
    if(!source) {load_clut(tex0);return;}
    // Preserve the source comparison latch without making its GS address the
    // identity of this material's immutable palette resource.
    g_clut_comparators.load(unsigned(tex0>>61)&7u,unsigned(tex0>>37)&0x3fffu);
#ifdef PS2_GPU
    if(gpu_on() && !gpu::select_palette(source))
        throw std::logic_error("native palette source is unavailable");
#endif
}

#ifdef PS2_GPU
void draw_world(const scene_source::WorldDraw &draw, bool raster) {
    if (raster && draw.material) apply_world_material(*draw.material);
    if (draw.material_only) return;
    const auto context=(draw.prim>>9)&1u;
    auto &binding=g_world_material_bindings[context];
    const auto image=draw.image_source ? draw.image_source :
        draw.material ? draw.material->image_source : scene_source::ImageSource{};
    const auto palette=draw.palette_source ? draw.palette_source :
        draw.material ? draw.material->palette_source : scene_source::PaletteSource{};
    const auto &mips=draw.image_source ? draw.mip_sources :
        draw.material ? draw.material->mip_sources : draw.mip_sources;
    // An authored write replaces this context's binding. A draw with no
    // material write inherits the earlier source-owned resource selection.
    if (draw.tex0) {
        g_state.ctx[context].tex0=*draw.tex0;
        binding={image,palette,mips};
        ++g_setup_generation;
        load_world_palette(*draw.tex0,palette);
    } else {
        if(image) {binding.image=image;binding.mips=mips;}
        else if(std::any_of(mips.begin(),mips.end(),[](const auto &mip){return bool(mip);}))binding.mips=mips;
        if(palette)binding.palette=palette;
    }
    if(raster) {
        if(!draw.tex0 && binding.palette && !gpu::select_palette(binding.palette))
            throw std::logic_error("inherited native palette source is unavailable");
        auto selected=draw;
        selected.image_source=binding.image;selected.palette_source=binding.palette;selected.mip_sources=binding.mips;
        gpu::draw_world_geometry(g_state,selected);
    }
}
#endif

// Compatibility state at a completed source primitive. No vertex is
// assembled, transformed or kicked here: the persistent object owns it.
void apply_world_tail(const scene_source::MaterialTail &tail) {
    using namespace scene_source;
    constexpr auto fields=material_prim|material_tex0|material_rgbaq|material_uv|material_st|material_fog|
        material_prmode|material_prmodecont|material_test;
    if (tail.mask&~fields) throw std::logic_error("invalid world material fields");
    if (tail.mask&material_prim) { g_state.prim=tail.prim; g_state.count=0; }
    if (tail.mask&material_tex0) {
        const auto context=(tail.prim>>9)&1u;
        g_state.ctx[context].tex0=tail.tex0;
        g_world_material_bindings[context]={tail.image_source,tail.palette_source};
        load_world_palette(tail.tex0,tail.palette_source);
    }
    if (tail.mask&material_rgbaq) {
        g_state.rgbaq=tail.rgbaq;
        const auto q=std::uint32_t(tail.rgbaq>>32);
        std::memcpy(&g_state.q,&q,sizeof q);
    }
    if (tail.mask&material_uv) g_state.uv=tail.uv;
    if (tail.mask&material_st) g_state.st=tail.st;
    if (tail.mask&material_fog) g_state.fog=std::uint64_t(tail.fog&255u)<<56;
    if (tail.mask&material_prmode) g_state.prmode=tail.prmode;
    if (tail.mask&material_prmodecont) g_state.prmodecont=tail.prmodecont;
    if (tail.mask&material_test) g_state.ctx[(tail.prim>>9)&1u].test=tail.test;
    if (tail.mask&(material_prim|material_tex0|material_prmode|material_prmodecont|material_test)) ++g_setup_generation;
}

// Decoded once from the authored material record, separately from local
// geometry. This only updates the shared material binding; it is not a GS
// command-list replay and cannot contain transfers, signals or vertices.
void apply_world_material(const scene_source::WorldMaterial &material) {
    auto &s=g_state;
    bool selected_binding=false;
    for (const auto &[reg,value]:material.registers) switch (reg) {
    case 0x00: s.prim=value; s.count=0; break;
    case 0x01: s.rgbaq=value; break;
    case 0x02: s.st=value; break;
    case 0x03: s.uv=value; break;
    case 0x06: case 0x07:
        selected_binding=true;
        s.ctx[reg-6].tex0=value;
        g_world_material_bindings[reg-6]={material.image_source,material.palette_source,material.mip_sources};
        load_world_palette(value,material.palette_source);break;
    case 0x08: case 0x09: s.ctx[reg-8].clamp=value; break;
    case 0x0a: s.fog=value; break;
    case 0x14: case 0x15: s.ctx[reg-0x14].tex1=value; break;
    case 0x16: case 0x17: {
        selected_binding=true;
        auto &c=s.ctx[reg-0x16]; constexpr std::uint64_t mask=0xffffffe003f00000ull;
        auto &binding=g_world_material_bindings[reg-0x16];
        if((c.tex0^value)&(63ull<<20)) {binding.image={};binding.mips={};}
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;}
        binding.palette=material.palette_source;
        c.tex0=(c.tex0&~mask)|(value&mask);load_world_palette(c.tex0,material.palette_source);break;
    }
    case 0x18: case 0x19: s.ctx[reg-0x18].xyoffset=value; break;
    case 0x1a: s.prmodecont=value; break;
    case 0x1b: s.prmode=value; break;
    case 0x1c: s.texclut=value; break;
    case 0x22: s.scanmsk=value; break;
    case 0x34: case 0x35:
        s.ctx[reg-0x34].miptbp1=value;
        std::copy_n(material.mip_sources.begin(),3,g_world_material_bindings[reg-0x34].mips.begin());break;
    case 0x36: case 0x37:
        s.ctx[reg-0x36].miptbp2=value;
        std::copy_n(material.mip_sources.begin()+3,3,g_world_material_bindings[reg-0x36].mips.begin()+3);break;
    case 0x3b: s.texa=value; break;
    case 0x3d: s.fogcol=value; break;
    case 0x3f:
#ifdef PS2_GPU
        if (gpu_on()) gpu::texflush();
#endif
        break;
    case 0x40: case 0x41: s.ctx[reg-0x40].scissor=value; break;
    case 0x42: case 0x43: s.ctx[reg-0x42].alpha=value; break;
    case 0x44: s.dimx=value; break;
    case 0x45: s.dthe=value; break;
    case 0x46: s.colclamp=value; break;
    case 0x47: case 0x48: s.ctx[reg-0x47].test=value; break;
    case 0x49: s.pabe=value; break;
    case 0x4a: case 0x4b: s.ctx[reg-0x4a].fba=value; break;
    case 0x4c: case 0x4d: s.ctx[reg-0x4c].frame=value; break;
    case 0x4e: case 0x4f: s.ctx[reg-0x4e].zbuf=value; break;
    default: throw std::logic_error("world material contains a non-material operation");
    }
    if(!selected_binding) {
        auto &binding=g_world_material_bindings[(s.prim>>9)&1u];
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;}
        else if(std::any_of(material.mip_sources.begin(),material.mip_sources.end(),
            [](const auto &mip){return bool(mip);}))binding.mips=material.mip_sources;
        if(material.palette_source)binding.palette=material.palette_source;
    }
    ++g_setup_generation;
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
    at1_geometry::world_submit.store(submit_world_geometry,std::memory_order_release);
    at1_geometry::world_material.store(submit_world_material,std::memory_order_release);
    at1_geometry::world_retire.store(retire_world_geometry,std::memory_order_release);
    at1_geometry::world_uv_prepare.store(prepare_world_uv,std::memory_order_release);
    at1_geometry::world_uv_resolve.store(resolve_world_uv,std::memory_order_release);
    at1_geometry::world_mesh_prepare.store(prepare_world_geometry,std::memory_order_release);
    at1_tim2_transfer::submit.store(submit_source_image,std::memory_order_release);
    at1_tim2_transfer::retire.store(retire_source_images,std::memory_order_release);
    ::at1::display_resources::consumer.store(submit_native_display,std::memory_order_release);
    at1_new_game_transition::capture.store(capture_native_color,std::memory_order_release);
    at1::native_ui::install(submit_native_ui, at1_system_menu::rasterize_pc_glyph);
    at1::dialogue_scene::source_now.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return !g_options.widescreen || frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::dialogue_scene::enqueue.store(submit_dialogue,std::memory_order_release);
    at1::dialogue_scene::prefix_ready.store(+[] {
        // A held DMA or masked PATH3 can deliver the old prefix after the
        // renderer marker. In either case the actor group must stay closed.
        constexpr unsigned gif_chcr=0x1000a000u,start=0x100u;
        return gif::authored_path3_boundary() && !(dmac::read(gif_chcr)&start);
    },std::memory_order_release);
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
    at1::native_packets::reset();

#ifdef PS2_GPU
    if (gpu::title_pending) gpu::reset_title();
    gpu::reset_downloads(true);
    g_seen_ranges.clear();
    g_transfer_stale = false;
#endif
    init();
    std::memset(&g_state, 0, sizeof g_state);
    g_world_material_bindings={};
#ifdef PS2_GPU
    if(gpu_on())gpu::restore_display(nullptr);
#endif
    g_clut_comparators={};
    std::memset(g_memory, 0, sizeof g_memory);
    ++g_setup_generation;
    g_transfer = Transfer{};
    g_primitives = 0;
}

// A reset through CSR clears the drawing environment, not just the vertex queue,
// as PCSX2 does: Downhill Domination's movie player leaves SCANMSK set for it.
void soft_reset() {
    at1::native_packets::reset();

#ifdef PS2_GPU
    if (gpu::title_pending) gpu::reset_title();
    gpu::reset_downloads(false);
#endif
    std::uint32_t clut[512];
    std::memcpy(clut, g_state.clut, sizeof clut);
    std::memset(&g_state, 0, sizeof g_state);
    g_world_material_bindings={};
#ifdef PS2_GPU
    if(gpu_on())gpu::restore_display(nullptr);
#endif
    g_clut_comparators={};
    std::memcpy(g_state.clut, clut, sizeof clut);
    ++g_setup_generation;
}

void reset() {
    g_native_display_control.reset();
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
thread_local std::span<const std::uint8_t> strip_image;
thread_local unsigned strip_block;
struct DmaBandScope { unsigned chain{},ref{},strip{}; };
thread_local std::optional<DmaBandScope> owner_dma_band;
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
    if (lease_cpu || !gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
    const auto plan = from_source({PS2_RAM, kRamSize}, c.r[29].w[0], packet, false, false, nullptr, true);
    if (!plan.count) return;
    if (!++next_id) ++next_id;
    if (!submit(TitleOp::begin, next_id, &plan)) return;
    lease_id = next_id;
    lease_cpu = &c;
    lease_sp = c.r[29].w[0];
    lease_draw_only = true;
    strip_image=plan.layers[0].rgb;
    strip_block=plan.tex0&0x3fffu;
}

StripDmaScope::StripDmaScope(const Cpu &cpu,unsigned chain,unsigned strip) {
    if (owner_dma_band || !lease_draw_only || !active(cpu) || strip>=strips ||
        strip_image.size()!=rgb_bytes) return;
    auto base=ld32(0x58e058);
    if ((base>>28)==2) base&=0x0fffffffu;
    if (chain!=base+0x4fc00u+strip*7936u) return;
    const auto ref=static_cast<unsigned>(strip_image.data()-PS2_RAM)+strip*CompactBandDma::byte_count;
    owner_dma_band=DmaBandScope{chain,ref,strip};
    armed_=true;
}
StripDmaScope::~StripDmaScope() {
    if (armed_) owner_dma_band.reset();
}
bool offer_strip_dma(unsigned chain,unsigned &end) {
    if (!owner_dma_band || owner_dma_band->chain!=chain || trace::g_any ||
        queue::role()!=queue::Role::Emulation || !queue::active() ||
        !gif::authored_path3_boundary()) return false;
    const auto ref=owner_dma_band->ref;
    const auto bytes=std::span<const std::uint8_t>(PS2_RAM,kRamSize);
    const auto live=bytes.subspan(ref,CompactBandDma::byte_count);
    auto band=CompactBandDma::inspect(bytes,chain,ref,strip_block,live);
    if (!band) return false;
    band->source.owner=lease_id;
    band->source.strip=owner_dma_band->strip;
    if (!gif::try_title_upload(*band)) return false;
    end=band->source.end_tag;
    owner_dma_band.reset();
    return true;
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
#ifdef PS2_GPU
namespace {
thread_local const Cpu *armed_cpu;
thread_local std::uint32_t armed_sp;
thread_local unsigned armed_page;
thread_local std::uint64_t next_id, armed_id;
struct BandLease {
    const Cpu *cpu{};
    kernel::Incarnation owner{};
    std::uint64_t id{};
    std::uint32_t sp{}, scratch{};
    bool parked{};
    std::optional<PairPacket> packet;
};
thread_local BandLease band_lease;

bool submit(NewGameOp op, std::uint64_t id, Frame frame = {}) {
    std::shared_ptr<NativeUiRequest> request;
    try { request = std::make_shared<NativeUiRequest>(); }
    catch (const std::bad_alloc &) { return false; } // no queue write; following work drains any prefix
    request->new_game_frame = frame;
    request->new_game_id = id;
    request->new_game_op = op;
    const auto pointer = reinterpret_cast<std::uintptr_t>(request.get());
    queue::post(queue::kNativeUi, 0, 0, &pointer, sizeof pointer);
    queue::outbox().flush();
    for (auto done = request->done.load(std::memory_order_acquire); !done; done = request->done.load(std::memory_order_acquire))
        queue::wait(request->done, done);
    return request->accepted;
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

void observe_accepted_band(const Cpu &cpu, PairSeam seam) noexcept {
    if (seam == PairSeam::begin) {
        cancel_band(cpu,"superseded");
        return; // the exact accepted IMAGE owns the source
    }
    if (band_lease.cpu != &cpu) return;
    const Source ram({PS2_RAM,kRamSize});
    if (seam == PairSeam::first_author_unwind && band_owner(cpu) && !band_lease.packet &&
        cpu.r[29].w[0] + 64 == band_lease.sp && g_new_game_snapshot.old_band_unwind(cpu, ram)) {
        // Only the authentic 111844 return can nominate the packet after a yield.
        band_lease.parked = true;
    } else cancel_band(cpu,seam==PairSeam::first_author_unwind ? "author-unwind" :
                       seam==PairSeam::returned ? "pair-returned" : "other-unwind");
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
    offer_authored_band({band_lease.id,packet,{}});
    band_lease = {};
}

bool first_authored_band() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_NEW_GAME_FIRST_NATIVE_BAND");
        return !value || std::strcmp(value,"0")!=0;
    }();
    return enabled;
}

void observe_live_scratch(const Cpu &cpu, PairLayer layer) noexcept {
    if (!gpu_on() || !queue::active() || queue::role() != queue::Role::Emulation || !gif::authored_path3_boundary()) return;
    auto image = g_new_game_snapshot.scratch_image(cpu, Source({PS2_RAM,kRamSize}), layer);
    if (!image) return;
    const auto scratch=image->block;
    std::unique_ptr<ScratchImage> owned(new (std::nothrow) ScratchImage(std::move(*image)));
    if (!owned) return;
    auto owner=kernel::Incarnation{};
    std::uint64_t id=0;
    if (pair_source_observer==observe_accepted_band && layer==PairLayer::old && !cpu.r[19].w[0] && !band_lease.id) {
        owner=kernel::current_incarnation();
        if (owner.thread) {
            if (!++next_id) ++next_id;
            id=next_id;
        }
    }
    if (offer_authored_band({id,{},std::move(owned)}) && id)
        band_lease={&cpu,owner,id,cpu.r[29].w[0],scratch,false,{}};
}
}
#endif

void freeze(const Cpu &cpu) {
#ifdef PS2_GPU
    if (gpu_on() && queue::active() && queue::role() == queue::Role::Emulation) {
        const bool captured=g_new_game_snapshot.freeze(cpu,Source({PS2_RAM,kRamSize}));
        if (captured) {
            pair_image_observer=observe_live_scratch;
            if (first_authored_band()) {
                pair_source_observer=observe_accepted_band;
                pair_packet_observer=observe_live_band_packet;
                old_band_dma_observer=send_old_band;
            }
        }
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
    if (pair_source_observer==observe_accepted_band) {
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
struct RollScope { unsigned chain{}, ref{}; MovieColumnDma::Source source{}; };
thread_local std::optional<RollScope> roll_scope;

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
    if (!queue::active() || queue::role()!=queue::Role::Emulation || !gpu_on() ||
        (!queue::vu_active() && !gif::native_ui_transfer_ready())) return;
    const auto record=first_upload_candidate({PS2_RAM,kRamSize},c);
    if (!record) return;
    if (retail_movie(record)->subtitle_only && !subtitle_source().bound(record)) return;
    movie_lease = {};
    if (!++next_movie_token) ++next_movie_token;
    if (send_movie(FmvOp::begin,next_movie_token)) movie_lease.begin(c,next_movie_token,record);
#else
    (void)c;
#endif
}

RollDmaScope::RollDmaScope(const Cpu &c) {
#ifdef PS2_GPU
    const auto record=movie_lease.record;
    if (roll_scope || !movie_lease.matches(c) || !MovieColumnDma::supports(record) || trace::g_any) return;
    const auto movie=geometry(record);
    const auto index=c.r[17].w[0];
    if (index>=movie.strips()) return;
    const auto loop=source::physical(movie_lease.loop);
    const auto obj=source::physical(c.r[19].w[0]);
    if (obj>kRamSize-420) return;
    const bool looping=MovieColumnDma::looping(record);
    if (record==source::vm_record || looping) {
        const auto poll=ld32(loop+192);
        const auto expected_poll=looping ? source::poll_return : source::vm_poll_return;
        if (poll!=expected_poll ||
            source::supported_movie({PS2_RAM,kRamSize},loop,obj,poll)!=retail_movie(record)) return;
        if (looping && ld32(obj+204)!=1u) return;
    } else if (obj!=loop+208) return;
    const auto decoded=source::physical(ld32(loop+32));
    if (!decoded || decoded>kRamSize-movie.strips()*movie.strip_size() ||
        decoded!=source::physical(ld32(obj+56))) return;
    const auto block=unsigned(ld16(loop+20));
    roll_scope=RollScope{c.r[4].w[0],decoded+index*movie.strip_size(),
        {movie_lease.id,block,std::uint16_t(index),std::uint16_t(record)}};
    armed_=true;
#else
    (void)c;
#endif
}
RollDmaScope::~RollDmaScope() {
#ifdef PS2_GPU
    if (armed_) roll_scope.reset();
#endif
}
bool offer_roll_dma(unsigned chain,unsigned &madr) {
#ifdef PS2_GPU
    if (!roll_scope || chain!=roll_scope->chain || movie_lease.id!=roll_scope->source.lease ||
        !queue::active() || !gif::authored_path3_boundary()) return false;
    const auto pixels=MovieColumnDma::inspect({PS2_RAM,kRamSize},chain,roll_scope->ref,roll_scope->source,madr);
    if (!pixels || !gif::try_movie_upload(&roll_scope->source,*pixels)) return false;
    roll_scope.reset();
    return true;
#else
    (void)chain; (void)madr;
    return false;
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
        if (trace::g_any) [[unlikely]] trace::observe_draw(s, needed);
        at1_scene_provenance::primitive(prim,s.queue,needed);
#ifdef PS2_GPU
        if (gpu_on()) {
            if (const auto *band = std::exchange(g_new_game_band_kick, nullptr); band) [[unlikely]] {
                const bool accepted = prim == 6 && needed == 2 &&
                    gpu::draw_authored_rgb24_band(s,s.queue,band->rgb,true);
                report_new_game_band(accepted ? "draw-replaced" : "renderer-refused");
                if (!accepted) gpu::draw(s, s.queue, needed);
            } else if(endpoint) [[unlikely]] {
                const hse::RasterScope scope(observation->claim,endpoint,&s,s.queue);
                gpu::draw(s, s.queue, needed);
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

namespace {
void write_transfer_direction(std::uint64_t value,[[maybe_unused]] bool execute) {
    auto &s=g_state;
    if (trace_display()) {
        std::fprintf(stderr, "[gs] trx dir %llu buf 0x%016llX pos 0x%016llX reg 0x%016llX\n", static_cast<unsigned long long>(value & 3u),
                     static_cast<unsigned long long>(s.bitbltbuf), static_cast<unsigned long long>(s.trxpos), static_cast<unsigned long long>(s.trxreg));
    }
    trace::transfer(s, value);
    s.trxdir = value;
    g_transfer = Transfer{};
    g_carried = 0;
#ifdef PS2_GPU
    if (execute && gpu_on() && !g_title_skip_uploads) {
        if ((value & 3u) == 0) gpu::image_begin(s);
        else if ((value & 3u) == 2) gpu::local_copy(s);
        else if ((value & 3u) == 1) download_source(s);
    }
#endif
    if ((value & 3u) == 0) g_transfer.active = true;
    else if ((value & 3u) == 1) g_transfer.active = true;
}

void render_movie_column(at1_fmv::MovieColumnDma::Source source,std::span<const std::uint8_t> pixels,bool upload) {
    using Column=at1_fmv::MovieColumnDma;
    if (gif::busy(3)) throw std::logic_error("movie column split a renderer PATH3 tag");
    g_state.q=1.0f;
    write(0x50,Column::buf(source.block));
    write(0x52,Column::reg(source.record));
    write(0x51,0);
    if (upload) {
        write(0x53,0);
        write_image(pixels.data(),Column::qwc(source.record));
    } else {
        ++g_writes[0x53];
        ++g_setup_generation;
        write_transfer_direction(0,false);
    }
    gif::complete_movie_scratch_upload(Column::qwc(source.record));
}
}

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
        g_world_material_bindings[reg-6]={};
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
        auto &binding=g_world_material_bindings[reg-0x16];
        if((c.tex0^value)&(63ull<<20)) {binding.image={};binding.mips={};}
        binding.palette={};
        c.tex0 = (c.tex0 & ~mask) | (value & mask);
        load_clut(c.tex0);
        break;
    }
    case 0x18: case 0x19: s.ctx[reg - 0x18].xyoffset = value; break;
    case 0x1A: s.prmodecont = value; break;
    case 0x1B: s.prmode = value; break;
    case 0x1C: s.texclut = value; break;
    case 0x22: s.scanmsk = value; break;
    case 0x34: case 0x35:
        s.ctx[reg-0x34].miptbp1=value;
        std::fill_n(g_world_material_bindings[reg-0x34].mips.begin(),3,scene_source::ImageSource{});break;
    case 0x36: case 0x37:
        s.ctx[reg-0x36].miptbp2=value;
        std::fill_n(g_world_material_bindings[reg-0x36].mips.begin()+3,3,scene_source::ImageSource{});break;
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
    case 0x53: write_transfer_direction(value,true); break;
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
void scratch_upload_frontier(const queue::Header &header,const std::uint8_t *payload) {
#ifdef PS2_GPU
    if (g_new_game_scratch.image) stage_new_game_scratch(header,payload);
    if (g_new_game_band.id) observe_new_game_band_message(header,payload);
    if (g_new_game_capture.id) stage_new_game_gif(header,payload);
#endif
    stage_title_gif(header,payload);
#ifdef PS2_GPU
    stage_fmv_gif(header,payload);
#endif
}

void render_title_band(unsigned block,std::span<const std::uint8_t> tiled) {
    using Band=at1_title_backdrop::CompactBandDma;
    if (gif::busy(3)) throw std::logic_error("title band split a renderer PATH3 tag");
    g_state.q=1.0f;
    write(0x50,Band::transfer(block));
    write(0x52,Band::tile_size);
    for (unsigned tile=0;tile<Band::tiles;++tile) {
        write(0x51,Band::position(tile));
        write(0x53,0);
        write_image(tiled.data()+tile*Band::tile_bytes,Band::tile_bytes/16);
    }
    gif::complete_rgb24_upload(Band::tiles);
}

void render_scratch_upload(const queue::Header &header,const std::uint8_t *payload) {
    using Band=at1_title_backdrop::CompactBandDma;
    if (header.arg1==queue::tim2_setup || header.arg1==queue::tim2_pixels) {
        // A typed atlas transfer is an ordered frontier for these other
        // capture owners. They must drain any earlier staged prefix first.
        scratch_upload_frontier(header,payload);
        if (header.arg1==queue::tim2_setup) {
            at1_tim2_transfer::Setup setup;
            if (header.bytes!=sizeof setup) throw std::logic_error("invalid TIM2 setup size");
            std::memcpy(&setup,payload,sizeof setup);
            if (!setup.valid()) throw std::logic_error("invalid TIM2 setup");
            gif::render_tim2_image_begin(setup.buf,setup.rect,setup.qwc);
#ifdef PS2_GPU
            if (gpu_on()) gpu::image_source(setup.source);
#endif
            g_native_tim2_formats[(setup.buf>>56)&0x3f].fetch_add(1,std::memory_order_relaxed);
        } else {
            if (!at1_tim2_transfer::valid_payload(header.bytes)) throw std::logic_error("invalid TIM2 image size");
            gif::render_tim2_image_data(payload,header.bytes/16);
            g_native_tim2_completed.fetch_add(1,std::memory_order_relaxed);
        }
        return;
    }
    using Column=at1_fmv::MovieColumnDma;
    if (header.arg1==queue::movie_upload) {
        const auto source=Column::metadata(payload,header.bytes);
        if (!source) throw std::logic_error("invalid movie column size");
        const auto head=sizeof(Column::Source);
        const std::span pixels(payload+head,header.bytes-head);
#ifdef PS2_GPU
        if (!g_new_game_scratch.image && !g_new_game_band.id &&
            !g_new_game_capture.id && !g_title_capture.id && g_movie_columns.append(*source,pixels)) return;
#endif
        scratch_upload_frontier(header,payload);
        render_movie_column(*source,pixels);
        return;
    }
    if (header.arg1!=queue::title_upload || header.bytes!=sizeof(Band))
        throw std::logic_error("invalid ordered scratch upload");
    Band::Source source;
    std::memcpy(&source,payload+offsetof(Band,source),sizeof source);
    if (!Band::valid_block(source.block)) throw std::logic_error("invalid title scratch target");
    const std::span tiled(payload+offsetof(Band,tiled),Band::byte_count);
#ifdef PS2_GPU
    if (!g_new_game_scratch.image && !g_new_game_band.id &&
        !g_new_game_capture.id && !g_fmv_capture.id && g_title_capture.stage_band(source,tiled)) return;
#endif
    scratch_upload_frontier(header,payload);
    render_title_band(source.block,tiled);
}

bool native_sprite_ready() { return !g_gsseq && !trace::g_any; }

#ifdef PS2_GPU
template<class Emit>
void retire_packed_image_sprite(std::uint64_t tex0, std::uint32_t rgba, std::array<Vertex,2> vertices,
                                bool draw, Emit &&emit) {
    gif::complete_packed_image_sprite();
    auto &s = g_state;
    s.q = 1.0f;
    write(0x00, 0x156); // PRE resets the original assembler count.
    s.rgbaq = rgba | (std::uint64_t{0x3f800000} << 32);
    write(0x06, tex0); // CLD stays before the corresponding draw.
    for (auto &vertex : vertices) {
        vertex.r = std::uint8_t(rgba);
        vertex.g = std::uint8_t(rgba >> 8);
        vertex.b = std::uint8_t(rgba >> 16);
        vertex.a = std::uint8_t(rgba >> 24);
        vertex.q = 1.0f;
        vertex.s = std::bit_cast<float>(std::uint32_t(s.st));
        vertex.t = std::bit_cast<float>(std::uint32_t(s.st >> 32));
        vertex.f = std::uint8_t(s.fog >> 56);
    }
    s.queue[0] = vertices[0];
    s.queue[1] = vertices[1];
    s.uv = vertices[1].u | (std::uint64_t(vertices[1].v) << 16);
    g_writes[0x05] += 2;
    if (draw) {
        s.count = 2;
        emit(s,vertices.data());
    }
    s.count = 0;
    ++g_primitives;
}

void retire_title_sprite(const at1_title_backdrop::Plan &plan, unsigned sprite) {
    using namespace at1_title_backdrop;
    const auto strip = plan.draw_only ? sprite : 0u;
    const auto rgba = plan.layers[plan.draw_only ? 0u : sprite].rgba;
    const auto y = plan.y + strip*strip_height*16;
    std::array<Vertex,2> vertices{};
    vertices[0].x = plan.x;
    vertices[0].y = y;
    vertices[0].z = plan.depth[strip][0];
    vertices[0].u = vertices[0].v = 8;
    vertices[1].x = plan.x + width*16;
    vertices[1].y = y + strip_height*16;
    vertices[1].z = plan.depth[strip][1];
    vertices[1].u = width*16 + 8;
    vertices[1].v = strip_height*16 + 8;
    retire_packed_image_sprite(plan.tex0,rgba,vertices,!plan.draw_only || !strip,gpu::consume_title_sprite);
}

void retire_fmv_strip(const at1_fmv::PreparedFrame &frame, unsigned strip) {
    const auto &color = frame.first[0];
    const auto rgba = color.r | (std::uint32_t(color.g)<<8) | (std::uint32_t(color.b)<<16) | (std::uint32_t(color.a)<<24);
    retire_packed_image_sprite(frame.tex0,rgba,frame.strip_vertices(strip),!strip,
        [&](const State &state, const Vertex *vertices) {
            const auto whole = at1_fmv::whole_draw(state,vertices,frame.geometry);
            gpu::draw_fmv(whole.state,whole.vertices,frame.image,frame.native_presentation);
        });
}
#endif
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

bool scene_fade::render() {
#ifdef PS2_GPU
    if (!gpu_on() || !native_sprite_ready() || g_new_game_band_kick || at1_scene_capture::hse_gif::active ||
        g_state.prim!=prim || g_state.count || g_state.q!=1.f) return false;
    g_state.rgbaq=(std::uint64_t{0x3f800000}<<32)|rgba;
    g_writes[5]+=2;
    const auto fog=static_cast<std::uint8_t>(g_state.fog>>56);
    vertex(x0,y0,0,fog,true);
    vertex(x1,y1,0,fog,true);
    if (tail_trace::includes(trace::g_frame))
        std::fprintf(stderr,"[native-scene-fade] frame=%llu stage=ordered-render\n",
            static_cast<unsigned long long>(trace::g_frame));
    return true;
#else
    return false;
#endif
}

static bool select_packed_trace() {
    static const std::uint64_t start=std::strtoull(g_gsseq,nullptr,10);
    static std::uint64_t count=0;
    ++count;
    return count>=start && count-start<100000;
}

void render_hse_sprite(const ::at1::hse_sprite::Sprite &sprite) {
    auto &s=g_state;
    if (g_gsseq) [[unlikely]] {
        // The authored sprite owns six packed operations in this diagnostic
        // sequence. Its trace reports their meaningful values directly.
        bool selected=false;
        for (unsigned i=0;i<6;++i) selected|=select_packed_trace();
        if (selected) {
            const auto &a=sprite.endpoints[0],&b=sprite.endpoints[1];
            std::fprintf(stderr,"[native-hse-sprite] tex0=%016llx rgba=%08x uv0=%u,%u xyzf0=%u,%u,%u,%u "
                "uv1=%u,%u xyzf1=%u,%u,%u,%u\n",
                static_cast<unsigned long long>(::at1::hse_sprite::tex0),sprite.rgba,
                unsigned(a.u),unsigned(a.v),unsigned(a.x),unsigned(a.y),a.z,unsigned(a.fog),
                unsigned(b.u),unsigned(b.v),unsigned(b.x),unsigned(b.y),b.z,unsigned(b.fog));
        }
    }
    // PRE/PRIM and the GIF cursor have already advanced. Write TEX0/CLD
    // before publishing either XYZF2, using the live inherited material.
    write(0x06,::at1::hse_sprite::tex0);
    s.rgbaq=(0x3f800000ull<<32)|sprite.rgba;
    for (const auto &point:sprite.endpoints) {
        s.uv=point.u|(std::uint64_t(point.v)<<16);
        ++g_writes[0x04];
        vertex(point.x,point.y,point.z,point.fog,true);
    }
}

bool consume_hse_sprite(const ::at1::hse_sprite::Sprite &sprite) {
    auto &s=g_state;
    const auto &ctx=s.ctx[0];
    if (!gpu_on() || !native_sprite_ready() || s.prim!=0x176 || !(s.prmodecont&1u) || s.count || s.q!=1.f ||
        (ctx.frame!=0x010a0000ull && ctx.frame!=0x010a008cull) || ctx.zbuf!=0x010a000118ull ||
        ctx.test!=0x30000 || ctx.alpha!=0x8000000044ull || ctx.tex1!=0x60 || ctx.clamp ||
        ctx.scissor!=0x01bf0000027f0000ull || ctx.xyoffset!=0x0000720000006c00ull ||
        s.texclut!=0x39c0c1f335c00001ull || s.texa!=0x8000008080ull || s.fogcol!=0x400000) return false;
    render_hse_sprite(sprite);
    g_native_hse_sprites.fetch_add(1,std::memory_order_relaxed);
    return true;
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

static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    if (g_gsseq && select_packed_trace()) [[unlikely]]
        std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(q.d[0]));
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
    // These are legacy display authors. Their next picture must not retain
    // the resource identity of a prior native display control transaction.
    if((address&0x1ff0u)<=0xe0u)g_native_display_control.reset();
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
            g_native_display_control.reset();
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
    return {g_pmode,g_smode2,{g_dispfb[0],g_dispfb[1]},{g_display[0],g_display[1]},
        g_native_display_control ? g_native_display_control->present_color().value : 0};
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
                                 (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1]), g_present_movie, true,r.native_color};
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
        const gpu::DisplaySource src{fbp * 32, fbw, psm, dbx, dby, width, height, halved,
            display_overlay(r.pmode,r.smode2,r.dispfb[0],r.display[0],r.display[1]),false,false,r.native_color};
        return gpu::display(src, rgba, width, height);
    }
#endif
    rgba.clear();
    width = height = 0;
    return false;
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

Rendered render_pending(const std::function<void(const DisplayRegs &)> &on_present, double budget_ms) {
    queue::role() = queue::Role::Render;
#ifdef PS2_GPU
    // A diagnostic selected the exact retained source. Yield to the host's
    // ordinary deadline pump before later GIF/UI/display work can replace it.
    if (gpu_on() && gpu::capture_source_pending()) return Rendered::busy;
    static host_presentation::SourceTurn source_turn; // one render owner
    std::optional<gpu::PreparedOriginal> original_before_gif;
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
        // Once the first item starts, return only between complete FIFO messages.
        const auto now = n == 1 ? start : std::chrono::steady_clock::now();
        if (n > 1 && std::chrono::duration<double, std::milli>(now - start).count() >= budget_ms) return Rendered::busy;
#ifdef PS2_GPU
        // A GIF message is atomic, even when it is the first in the slice.
        // Keep it queued while a prepared original takes its presentation turn.
        if (h.type == queue::kGif && host_presentation::source_edge.original_clocked()) {
            if (!original_before_gif) original_before_gif = gpu::prepared_original();
            const auto &original = *original_before_gif;
            if (original.token) {
                using Turn = host_presentation::SourceTurn::GifTurn;
                const auto turn = source_turn.before_gif(original.token, original.deadline, now,
                    queue::render().producer_waiting_for_space());
                if (turn == Turn::wait) return Rendered::source_turn;
                if (turn == Turn::present) return Rendered::busy;
            }
        }
        if (h.type == queue::kPresent && gpu::hold_for_canonical_present()) return Rendered::busy;
        // Keep the future marker at the head, before GS seal can replace the
        // eligible predecessor. Return to the normal host pump, not an EE
        // fence, capture hold, sleep or new presentation slot.
        const auto world_draws=h.type==queue::kPresent && host_presentation::source_edge.original_clocked()
            ? gpu::pending_world_draws() : 0;
        bool exact_original=false;
        if (h.type == queue::kPresent && gpu::pending_source_precedes(h.arg0,&exact_original)) {
            const auto original_due=host_presentation::source_edge.original_clocked()
                ? gpu::scheduled_source_deadline() : host_presentation::Clock::time_point{};
            const auto now=std::chrono::steady_clock::now();
            const auto forecast=exact_original && !queue::render().producer_waiting_for_space() ? world_draws : 0;
            if (source_turn.yield(h.arg0,g_options.pal ? 50 : 60,now,original_due,forecast))
                return source_turn.clocked_deadline()>now ? Rendered::source_turn : Rendered::busy;
        }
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
        if (h.type==queue::kScratchUpload) {
            render_scratch_upload(h,payload);
            queue::render().pop(h);
            continue;
        }
        auto original=h;
#ifdef PS2_GPU
        auto band = g_new_game_band.id ? observe_new_game_band_message(original, payload) : std::nullopt;
        if (g_new_game_capture.id && stage_new_game_gif(original, payload)) {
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
            if (stage_title_gif(original,original_payload)
#ifdef PS2_GPU
                || stage_fmv_gif(original,original_payload)
#endif
            ) {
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
        case queue::kWorldScene:
            consume_world_geometry(h,payload);
            break;
        case queue::kWorldUvResolve:
            consume_world_uv_readback(h,payload);
            break;
        case queue::kNativeCapture:
            consume_native_capture(h,payload);
            break;
        case queue::kWorldMaterial: {
            if (h.arg0 || h.bytes!=sizeof(scene_source::MaterialTail))
                throw std::logic_error("world material overtook an unfinished transfer");
            scene_source::MaterialTail tail;
            std::memcpy(&tail,payload,sizeof tail);
            apply_world_tail(tail);
            break;
        }
        case queue::kWorldRetire:
#ifdef PS2_GPU
            gpu::retire_world_geometry(h.arg0,h.arg1);
#endif
            break;
        case queue::kGif: {
            const bool trace_gif=message_begin!=tail_trace::Clock::time_point{};
            if (hitch_on || trace_gif) gif_work.emplace();
            {
                hitch::GifWork::Message sample(gif_work ? &*gif_work : nullptr,trace_gif ? message_begin : step_start);
#ifdef PS2_GPU
                if (band) {
                    render_ordered_gif(original, payload, &*band);
                } else
#endif
                {
                    gif::render_queued(static_cast<int>(h.arg0), payload, h.arg1, h.bytes);
                }
            }
            if (trace_gif) {
                const auto end=tail_trace::Clock::now();
                if (end-message_begin>=std::chrono::milliseconds(2)) {
                    tail_trace::event("render-gif-packet",next_seal,h.arg0,h.arg1,message_begin,end);
                    for (unsigned i=0;i<hitch::GifWork::count;++i) {
                        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(gif_work->times[i]).count();
                        if (ns) tail_trace::event("render-gif-stage",next_seal,i,ns,message_begin,end);
                    }
                }
            }
            break;
        }
        case queue::kGifScene: {
            if(h.bytes==sizeof(at1_scene_provenance::Message)){at1_scene_provenance::Message m;std::memcpy(&m,payload,sizeof m);gif::render_scene(m);}
            break;
        }
        case queue::kGifNative: {
            gif::render_native_queued(payload,h.arg1,h.bytes,h.arg0==at1::native_packets::kCompactPath3); break;
        }
        case queue::kAuthoredScene: {
            authored_scene::Command command{};
            {
                if (h.bytes!=sizeof command) break;
                std::memcpy(&command,payload,sizeof command);
            }
            const auto stamp=(!h.arg0 && gif::native_ui_render_ready()) ?
                authored_scene::source_stamp(trace::g_frame) : authored_scene::transport::Stamp{};
            [[maybe_unused]] const auto delivery=authored_scene::receive(command,stamp,[&](const authored_scene::transport::Work &work) {
#ifdef PS2_GPU
                return gpu_on() && gpu::draw_authored_scene(work.group);
#else
                (void)work;
                return false;
#endif
            });
            break;
        }
        case queue::kGifReset:
            gif::render_reset(); break;
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            tail_trace::source_frame = h.arg0;
            motion_ingress::gs.turn(motion_ingress::range(),h.arg0,"gs");
            rb::render_boundary(h.arg0);
            trace::frame_start(h.arg0);
#ifdef PS2_GPU
            if (gpu_on()) gpu::flush();
#endif
            break;
        case queue::kPresent: {
            tail_trace::source_frame = h.arg0;
            const tail_trace::Scope seal("gs-seal", h.arg0, g_presented.load(std::memory_order_relaxed)+1);
            QueuedPicture picture;
            {
                const tail_trace::Scope prepare("gs-seal-prepare",h.arg0);
                motion_ingress::gs.seal(h.arg0);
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
            }
#ifdef PS2_GPU
            const auto seal_begin=world_draws>=128 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
#endif
            on_present(picture.regs);
#ifdef PS2_GPU
            if (world_draws>=128)
                source_turn.observe_world_seal(h.arg0,world_draws,std::chrono::steady_clock::now()-seal_begin);
#endif
            presented = true;
            break;
        }
        case queue::kState:
            serve_state(payload); break;
        case queue::kAuthoredBand:
#ifdef PS2_GPU
            consume_authored_band(h,payload);
#endif
            break;
        case queue::kNativeDialogue:
#ifdef PS2_GPU
            if (h.bytes==sizeof(at1::dialogue_scene::Ticket) && h.arg1<=unsigned(at1::dialogue_scene::Edge::cancel)) {
                at1::dialogue_scene::Ticket ticket;
                std::memcpy(&ticket,payload,sizeof ticket);
                render_dialogue(static_cast<at1::dialogue_scene::Edge>(h.arg1),ticket,h.arg0!=0);
            }
#endif
            break;
        case queue::kNativeUi: {
            std::uintptr_t pointer;
            std::memcpy(&pointer, payload, sizeof pointer);
            if(h.arg1==1) {
                std::unique_ptr<NativeUiRequest> request(reinterpret_cast<NativeUiRequest *>(pointer));
                if(!request->owned_ink || h.arg0 || !render_native_ui(*request->owned_ink))
                    throw std::runtime_error("mandatory ordered native text draw refused");
                break;
            }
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
            if (end - message_begin >= std::chrono::milliseconds(2)) {
                tail_trace::event("render-message", next_seal, h.type, h.bytes, message_begin, end);
                if (h.type==queue::kWorldScene)
                    tail_trace::event("render-world-work",next_seal,h.arg1,0,message_begin,end);
            }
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
std::uint64_t input_source_frame() noexcept { return trace::g_frame+1; }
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
    if (const auto count=g_native_hse_sprites.load(std::memory_order_relaxed))
        std::fprintf(stderr,"[native-hse-sprites] consumed=%llu\n",static_cast<unsigned long long>(count));
    if (const auto completed=g_native_tim2_completed.load(std::memory_order_relaxed)) {
        std::fprintf(stderr,"[native-tim2] completed=%u",completed);
        for (unsigned format=0; format<64; ++format) {
            if (const auto count=g_native_tim2_formats[format].load(std::memory_order_relaxed))
                std::fprintf(stderr," psm%02x=%u",format,count);
        }
        std::fputc('\n',stderr);
    }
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
    if (g_fmv_counts.avan || g_fmv_counts.avan_refused)
        std::fprintf(stderr,"[native-fmv-avan-summary] record=93 whole=%u fallback=%u typed_ct32=%u\n",
                     g_fmv_counts.avan,g_fmv_counts.avan_refused,g_fmv_counts.avan_ct32);
    if (g_fmv_counts.roll || g_fmv_counts.roll_refused)
        std::fprintf(stderr,"[native-fmv-roll-summary] record=85 whole=%u fallback=%u typed_ct32=%u\n",
                     g_fmv_counts.roll,g_fmv_counts.roll_refused,g_fmv_counts.roll_ct32.front());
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

void native_display_state(ps2::state::Stream &s) {
    namespace display=::at1::display_resources;
    bool active=g_native_display_control.has_value();
    s.pod(active);
    if(!active) {
        if(s.loading())g_native_display_control.reset();
        return;
    }
    auto turn=g_native_display_control.value_or(display::Turn{});
    auto resources=turn.resources ? *turn.resources : display::DisplayResources{};
    s.pod(resources.object);s.pod(resources.lifetime);
    for(auto &id:resources.colors)s.pod(id.value);
    s.pod(resources.depth.value);
    s.pod(resources.spec.width);s.pod(resources.spec.height);
    s.pod(resources.spec.color);s.pod(resources.spec.depth);
    s.pod(resources.scanout.width);s.pod(resources.scanout.height);
    s.pod(resources.scanout.interlaced);s.pod(resources.scanout.frame_mode);
    s.pod(turn.serial);s.pod(turn.source_counter);s.pod(turn.draw_bank);s.pod(turn.present_bank);
    s.pod(turn.viewport.left);s.pod(turn.viewport.top);s.pod(turn.viewport.width);s.pod(turn.viewport.height);
    s.pod(turn.clear.enabled);s.pod(turn.clear.rgba);s.pod(turn.clear.depth);s.pod(turn.initializing);
    if(s.loading()) {
        // The source Owner is restored before GS. Reserve the same semantic
        // IDs here as well; this control value owns its immutable copy and
        // cannot accidentally bind the later source Owner's current turn.
        display::Owner restored;
        restored.restore({resources,turn.serial,turn.clear,true},
            scene_source::world_epoch.load(std::memory_order_acquire));
        turn.resources=restored.current();
        if(!valid_native_display(turn))throw std::runtime_error("invalid native display control state");
        g_native_display_control=std::move(turn);
    }
}

void world_material_state(ps2::state::Stream &s) {
    for(auto &binding:g_world_material_bindings) {
        const auto image_state=[&](auto &image) {
            s.pod(image.object);s.pod(image.part);s.pod(image.bank);
            if(s.loading() && !at1_tim2_transfer::SourceIdentity{image.object,image.part,image.bank}.valid())
                throw std::runtime_error("invalid native material image state");
        };
        for(auto *image:{&binding.image,&binding.palette.image}) {
            image_state(*image);
        }
        for(auto &mip:binding.mips)image_state(mip);
        auto &palette=binding.palette;
        s.pod(palette.first);s.pod(palette.count);s.pod(palette.row);s.pod(palette.column);s.pod(palette.order);
        if(s.loading() && palette && (palette.image.part!=1 || palette.first>=512 ||
           (palette.count!=16 && palette.count!=256) || palette.row>1023 || palette.column>1008 ||
           palette.order>scene_source::PaletteSource::Order::index8))
            throw std::runtime_error("invalid native material palette state");
    }
}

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
    world_material_state(s);
    native_display_state(s);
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
    s.pod(g_finish_pending);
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
    gpu::image_state(s);
    if(s.loading() && gpu_on()) {
        gpu::restore_display(g_native_display_control ? &*g_native_display_control : nullptr);
    }
    gpu::surface_state(s);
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

