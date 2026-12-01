#include "at1_dialogue_scene.hpp"
#include "at1_geometry.hpp"
#include "at1_scene_capture.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_scene_fade.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "gs.hpp"
#include "clut_comparators.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "at1_q38_source.hpp"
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


namespace ps2::gs {

namespace trace {  // defined further down (PS2_TRACE_DRAWS)
extern std::uint64_t g_frame, g_number;
bool traced(std::uint64_t frame);
extern const bool g_any;  // PS2_TRACE_DRAWS is set: kick() looks at this flag instead of calling into the trace code for every shape
}

State g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

namespace {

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
    std::uint64_t surface{};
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
    std::uint32_t width,height,format;
    std::vector<std::uint8_t> pixels;
    explicit ImageUploadWork(const at1_tim2_transfer::Upload &value)
        :source(value.source),width(value.width),height(value.height),format(value.format),
         pixels(value.pixels.begin(),value.pixels.end()) {}
    at1_tim2_transfer::Upload view() const {return {source,width,height,format,pixels};}
};
struct ImageRetirement {std::uint64_t object;};
struct SurfaceUploadWork {
    ::at1::display_resources::Lease resources;
    ::at1::display_resources::SurfaceId target;
    unsigned width,height;
    std::vector<std::uint8_t> rgb;
    explicit SurfaceUploadWork(const at1_backdrop_source::SurfaceImage &value)
        : resources(value.resources),target(value.target),width(value.width),height(value.height),
          rgb(value.rgb.begin(),value.rgb.end()) {}
};
using WorldPreparation=std::variant<std::shared_ptr<scene_source::WorldUvValue>,scene_source::WorldMeshResource,
                                    ImageUploadWork,ImageRetirement,::at1::display_resources::Turn,SurfaceUploadWork>;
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
    if (queue::role()!=queue::Role::Emulation || ((kind==0 || kind==5 || kind==6) && !gif::authored_path3_boundary())) return false;
    // Resource preparation and source UV values own no render target and
    // consume no GS state; an unfinished source packet cannot block them.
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

bool submit_surface_image(Cpu &,const at1_backdrop_source::SurfaceImage &source) {
#ifdef PS2_GPU
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active()) {
        gpu::upload_surface_rgb24(source.target.value,source.width,source.height,source.rgb);
        return true;
    }
    return submit_world_work(g_world_preparations,6,WorldPreparation{SurfaceUploadWork{source}});
#else
    (void)source;return false;
#endif
}

void consume_world_geometry(const queue::Header &header,const std::uint8_t *payload) {
    using namespace authored_scene::transport;
    if (header.bytes!=sizeof(Ticket) || header.arg1>6) throw std::logic_error("invalid world scene marker");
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
            else if(const auto *value=std::get_if<::at1::display_resources::Turn>(&work.group))
                apply_native_display(*value);
            else {
                const auto &surface=std::get<SurfaceUploadWork>(work.group);
                gpu::upload_surface_rgb24(surface.target.value,surface.width,surface.height,surface.rgb);
            }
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
        context.native_color=turn.resources->colors[turn.draw_bank].value;
        context.native_depth=turn.resources->depth.value;
        context.native_width=turn.resources->spec.width;
        context.native_height=turn.resources->spec.height;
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
struct NativeUiRequest : std::enable_shared_from_this<NativeUiRequest> {
    const at1::native_ui::Canvas *canvas = nullptr;
    // Mandatory text requests transfer their allocation to the ordered render owner.
    std::optional<at1::native_ui::Canvas> owned_ink{};
    const at1::window_ui::Canvas *window = nullptr;
    const at1::battle_numbers::Draw *numbers = nullptr;
    std::atomic<std::uint32_t> done{0};
    bool accepted = false;
};
std::uint64_t g_native_ui_accepted = 0, g_native_ui_refused = 0;
std::uint64_t g_native_packets_rendered = 0, g_native_prompts_rendered = 0;
std::atomic<std::uint64_t> g_native_hse_sprites{};
bool native_sprite_ready();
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
    if (!queue::ingress_active() && !gif::native_ui_transfer_ready()) return false;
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
            !gpu::draw_native_ui(g_state,canvas))
            throw std::runtime_error("Native prompt request could not be rendered");
        retire_native_sprite(canvas);
        ++g_native_ui_accepted;
        if (!g_native_prompts_rendered++) std::fprintf(stderr,"[at1-native-ui] scratch DMA prompt consumed on GPU\n");
        return true;
    }
    // A taken claim transferred this draw to its native owner. Failure is
    // terminal for the claim; replaying the source packet would draw it twice
    // after a partial native publication and lose its immutable material.
    const auto refused = [](const char *reason) -> bool {
        throw std::runtime_error(std::string("Native caption request: ")+reason);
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
    throw std::runtime_error("Native packet consumer requires the GPU renderer");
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
    if (!queue::ingress_active() && !gif::native_ui_transfer_ready()) return false;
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
// A second independent display circuit cannot identify one native scene.
// Preserve its source eligibility check; no graphics-memory addresses cross
// the presentation boundary.
DisplayOverlay display_overlay(std::uint64_t pmode, std::uint64_t smode2,
                               std::uint64_t disp1, std::uint64_t disp2) {
    if ((pmode & 3u) != 3u || !(pmode & 0x20u) || (pmode & 0x80u) || ((pmode >> 8) & 0xFFu) != 0xFFu) return {};
    const std::uint32_t magh1 = (static_cast<std::uint32_t>(disp1 >> 23) & 0xFu) + 1, magh2 = (static_cast<std::uint32_t>(disp2 >> 23) & 0xFu) + 1;
    const std::uint32_t magv1 = (static_cast<std::uint32_t>(disp1 >> 27) & 3u) + 1, magv2 = (static_cast<std::uint32_t>(disp2 >> 27) & 3u) + 1;
    if (magh1 != magh2 || magv1 != magv2) return {};
    const auto width = ((static_cast<std::uint32_t>(disp1 >> 32) & 0xFFFu) + 1) / magh1;
    const auto height = display_height(disp1, smode2, false);
    return {width && height && width <= 2048 && height <= 2048};
}
std::uint64_t g_writes[128];
bool g_odd_field = false;

void raise(std::uint32_t bit) {
    g_csr |= bit;
    if (!(g_imr & (bit << 8))) hw::intc_raise(0);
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
        if(image) {binding.image=image;binding.mips=mips;binding.surface=0;}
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
        if((c.tex0^value)&(63ull<<20)) {binding.image={};binding.mips={};binding.surface=0;}
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;}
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
        break; // Immutable image publication already orders new versions.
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
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;}
        else if(std::any_of(material.mip_sources.begin(),material.mip_sources.end(),
            [](const auto &mip){return bool(mip);}))binding.mips=material.mip_sources;
        if(material.palette_source)binding.palette=material.palette_source;
    }
    ++g_setup_generation;
}

}

static void init_for_window([[maybe_unused]] const WindowTarget *target) {
    static bool built = false;
    if (built) return;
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
    at1_backdrop_source::surface_submit.store(submit_surface_image,std::memory_order_release);
    ::at1::display_resources::consumer.store(submit_native_display,std::memory_order_release);
    at1_native_capture_source::capture.store(capture_native_color,std::memory_order_release);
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
    // A player build requires the native GPU owner.
    if (target) throw std::runtime_error("native GPU support is required for a game window");
#endif
    built = true;
}

// Headless and lazy callers retain the original no-window initialization API.
void init() { init_for_window(nullptr); }

void render_reset() {
    at1::native_packets::reset();

    init();
    std::memset(&g_state, 0, sizeof g_state);
    g_world_material_bindings={};
#ifdef PS2_GPU
    if(gpu_on())gpu::restore_display(nullptr);
#endif
    g_clut_comparators={};
    ++g_setup_generation;
    g_primitives = 0;
}

// A reset through CSR clears the drawing environment, not just the vertex queue,
// as PCSX2 does: Downhill Domination's movie player leaves SCANMSK set for it.
void soft_reset() {
    at1::native_packets::reset();

    std::memset(&g_state, 0, sizeof g_state);
    g_world_material_bindings={};
#ifdef PS2_GPU
    if(gpu_on())gpu::restore_display(nullptr);
#endif
    g_clut_comparators={};
    ++g_setup_generation;
}

void reset() {
    g_native_display_control.reset();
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
// vertices, then the registers.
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

}

namespace at1_fmv {
void decorate_native_frame(Frame &frame) {
#ifdef PS2_GPU
    const auto *retail=retail_movie(frame.record);
    if (!retail) return;
    frame.subtitle_track=subtitle_source().find(frame);
    if (frame.subtitle_track)
        subtitles::apply(*frame.subtitle_track,frame.record,frame.source_picture,frame.source_rate,
            retail->geometry.decoded_width(),retail->geometry.decoded_height(),frame.pixels,retail->card_outline);
#else
    (void)frame;
#endif
}
#ifdef PS2_GPU
void prepare_subtitle_source() noexcept {
    try {
        subtitle_source().prepare(os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1"
            ? os::env("PS2_AT1_MOVIE_SUBTITLES") : std::string{});
    } catch (const std::exception &) {
        subtitle_source().prepare({});
    }
}
#endif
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
            if(endpoint) [[unlikely]] {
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

at1::hud_packets::TextureSource source_texture(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    const auto &binding=g_world_material_bindings[context];
    return {g_state.ctx[context].tex0,binding.image,binding.palette,binding.surface};
}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    return g_world_material_bindings[context].mips;
}
void write_source_texture(std::uint32_t reg,const at1::hud_packets::TextureSource &source) {
    if((reg!=6 && reg!=7) || !at1::texture_packets::valid(source))
        throw std::logic_error("invalid authored texture selection");
    ++g_writes[reg];++g_setup_generation;
    g_state.ctx[reg-6].tex0=source.tex0;
    g_world_material_bindings[reg-6]={source.image,source.palette,{},source.surface};
    load_world_palette(source.tex0,source.palette);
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
        if((c.tex0^value)&(63ull<<20)) {binding.image={};binding.mips={};binding.surface=0;}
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
        break; // Immutable image publication already orders new versions.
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
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54:
        throw std::logic_error("unowned graphics memory transfer reached native renderer");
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

bool scene_fade::render() {
#ifdef PS2_GPU
    if (!gpu_on() || !native_sprite_ready() || at1_scene_capture::hse_gif::active ||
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
    // Source register writes invalidate the previous native display receipt.
    // Their next picture must not retain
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
    const gpu::DisplaySource src{static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, width, height,
                                 (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.display[0], r.display[1]), g_present_movie, true,r.native_color};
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
    const std::uint32_t dbx = static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, dby = static_cast<std::uint32_t>(fb >> 43) & 0x7FFu;
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t dw = (static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1;
    width = dw / magh;
    height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return false;
    const bool halved = (r.smode2 & 3u) == 3u;
#ifdef PS2_GPU
    if (gpu_on()) {
        const gpu::DisplaySource src{dbx, dby, width, height, halved,
            display_overlay(r.pmode,r.smode2,r.display[0],r.display[1]),false,false,r.native_color};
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
        const tail_trace::Scope enqueue("ee-present-enqueue", frame, queue::ingress_active());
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
                gif::render_queued(static_cast<int>(h.arg0), payload, h.arg1, h.bytes);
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
            request->accepted = !h.arg0 && (request->numbers ? render_battle_numbers(*request->numbers) :
                request->window ? render_window_ui(*request->window) : render_native_ui(*request->canvas));
            request->done.store(1, std::memory_order_release);
            queue::notify(request->done);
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
                    static const char *const names[] = {"wrap", "gif", "gif-reset", "reset", "soft-reset", "vblank", "present", "vif1", "vif1-write", "ingress-reset", "state", "ingress-fence", "path3-idle", "native-ui", "gif-native", "gif-scene"};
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

void stats() {
    if (const auto count=g_native_hse_sprites.load(std::memory_order_relaxed))
        std::fprintf(stderr,"[native-hse-sprites] consumed=%llu\n",static_cast<unsigned long long>(count));
    using namespace at1::native_packets;
    const auto staged = staged_count.load(std::memory_order_relaxed);
    if (staged) {
        std::fprintf(stderr, "[at1-caption-packets] staged=%llu sealed=%llu taken=%llu rendered=%llu\n",
            static_cast<unsigned long long>(staged),
            static_cast<unsigned long long>(sealed_count.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(taken_count.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_native_packets_rendered));
    }

#ifdef PS2_GPU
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
        s.pod(binding.surface);
        if(s.loading() && binding.surface && (binding.image || binding.palette))
            throw std::runtime_error("conflicting native material resources");
    }
}

void render_state(ps2::state::Stream &s) {
    flush_and_wait();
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
#ifdef PS2_GPU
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

