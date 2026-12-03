// Included after the fake C ABI. GPU Present, indexed handoff, render-only
// pacing and MotionPresenter are production code; scene raster and drawable
// come from controlled APIs here (the WGPU renderer has separate pixel tests).
namespace fake { std::atomic<std::int64_t> time_ns{}; }
using TestClock=std::chrono::steady_clock;
TestClock::time_point real_now() noexcept asm("__real__ZNSt6chrono3_V212steady_clock3nowEv");
TestClock::time_point wrapped_now() noexcept asm("__wrap__ZNSt6chrono3_V212steady_clock3nowEv");
TestClock::time_point wrapped_now() noexcept {
    const auto t=fake::time_ns.load();
    return t ? TestClock::time_point(std::chrono::nanoseconds(t)) : real_now();
}

namespace at1::wgpu_scene {
// A typed replay, not the authored branch, is the controlled source.
EffectRenderer::EffectRenderer() = default;
EffectRenderer::~EffectRenderer() = default;
ScenePlayback::ScenePlayback(At1HalDevice device,std::int64_t delay) : device_(device),delay_ns_(delay) {}
ScenePlayback::~ScenePlayback() = default;
void ScenePlayback::reset() noexcept {}
ScenePlayback::SourceTicket ScenePlayback::publish_authored(const EffectRenderer &,const AuthoredPose &,
    const effect_author::Group &,EffectTarget,hse_source::Opacity) { std::abort(); }
bool ScenePlayback::record_authored_sample(const EffectRenderer &,At1HalEncoder,PoseTarget,EffectTarget,
    scene_motion::Sample) const { std::abort(); }
}
namespace ps2::renderer::gpu::hw {
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept {
    static ::at1::wgpu_scene::EffectRenderer renderer;
    return renderer;
}
}

namespace fake {
using namespace ps2::renderer::gpu;
namespace scene=at1::wgpu_scene;
std::uintptr_t next_texture=100, scene_group=81;
bool slow_fixture=false;
std::vector<double> sampled_alphas;
std::vector<at1::scene_motion::Sample> sampled_times;
unsigned scene_x=0,scene_lifetime=1,midpoint_draws=0,scene_work=500;
std::int64_t motion_record_wall_ns{};
std::optional<double> last_midpoint;
class Quad final : public scene::MotionScene {
public:
    Quad(unsigned x,unsigned lifetime):x_(x),lifetime_(lifetime),work_(scene_work) {}
    std::size_t work_units() const noexcept override { return work_; }
    bool moves_to(const MotionScene &right) const noexcept override {
        const auto *r=dynamic_cast<const Quad *>(&right);
        return r && lifetime_==r->lifetime_ && x_!=r->x_;
    }
    bool record_to(const MotionScene &right,at1::scene_motion::Sample sample,
                   At1HalEncoder encoder,const scene::HeldSceneTarget &) const override {
        check(moves_to(right) && sample.alpha()>0 && sample.alpha()<1,
              "stationary, cut or invalid interior pose reached encoding");
        sampled_times.push_back(sample);
        sampled_alphas.push_back(sample.alpha());
        auto &finish=optional_finish;
        if (finish.render_owner!=std::thread::id{}) {
            std::lock_guard lock(finish.mutex);
            check(!finish.encoder || finish.released==finish.entered,"new optional work replaced an outstanding finish");
            finish.encoder=encoder;
            finish.allowed=false;
        }
        fake::time_ns+=motion_record_wall_ns;
        ++midpoint_draws;
        last_midpoint=std::lerp(double(x_),double(static_cast<const Quad &>(right).x_),sample.alpha());
        return true;
    }
private:
    unsigned x_,lifetime_,work_;
};
std::optional<hw::SceneMotionFrame> scene_seal;
std::uint64_t held_transport{},held_transport_last{},no_motion_source{};
bool stage_scene(std::uint64_t source) {
    if (!slow_fixture) return false;
    const auto last_held=held_transport_last ? held_transport_last : held_transport;
    if (held_transport && source>=held_transport && source<=last_held) {
        check(g_scene_texture.group && g_scene_texture.texture.color,"held test source has no previous color");
        g_scene_texture.texture.motion_candidate=0;
        return true;
    }
    auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.size={127,73,1};
    desc.mipLevelCount=desc.sampleCount=1;
    desc.usage=At1HalTextureUsage_RenderAttachment;
    desc.format=scene::Painter::color_format;
    const auto color=at1HalDeviceCreateTexture(g_device,&desc);
    desc.format=scene::Painter::depth_format;
    const auto depth=at1HalDeviceCreateTexture(g_device,&desc);
    const auto layout=ps2::renderer::authored_scene::layout.load();
    const auto target=scene::HeldSceneTarget::retain({layout,127,73},source,color,depth,999);
    check(bool(target),"could not seal exact color and depth");
    const bool has_pose=source!=no_motion_source;
    if (has_pose) {
        scene_seal=hw::SceneMotionFrame{source,layout,scene_lifetime,target,{},{},std::make_shared<Quad>(scene_x,scene_lifetime)};
        if (last_held && source==last_held+1) scene_seal->held_world_source=last_held;
    }
    retire_scene_texture();
    g_scene_texture.texture.color=color;
    g_scene_texture.texture.generation=source;
    g_scene_texture.texture.motion_candidate=has_pose ? source : 0;
    g_scene_texture.group=reinterpret_cast<At1HalBindGroup>(scene_group);
    g_picture.texture_scene=true;
    return true;
}
hw::SceneMotionFrame take_scene(std::uint64_t source,std::uint64_t layout) {
    check(scene_seal && scene_seal->picture==source && scene_seal->layout==layout,"wrong scene consumed at submit");
    return *std::exchange(scene_seal,std::nullopt);
}
} // namespace fake

extern "C" {
void at1HalTextureAddRef(At1HalTexture) {}
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *desc) {
    auto tex=reinterpret_cast<At1HalTexture>(++fake::next_texture);
    fake::textures.emplace(tex,*desc);
    return tex;
}
bool scene_texture_fixture(At1HalTexture t) { return fake::textures.contains(t); }
std::uint32_t at1HalTextureGetWidth(At1HalTexture t) { return fake::textures.at(t).size.width; }
std::uint32_t at1HalTextureGetHeight(At1HalTexture t) { return fake::textures.at(t).size.height; }
std::uint32_t at1HalTextureGetDepthOrArrayLayers(At1HalTexture t) { return fake::textures.at(t).size.depthOrArrayLayers; }
std::uint32_t at1HalTextureGetMipLevelCount(At1HalTexture t) { return fake::textures.at(t).mipLevelCount; }
std::uint32_t at1HalTextureGetSampleCount(At1HalTexture t) { return fake::textures.at(t).sampleCount; }
At1HalTextureFormat at1HalTextureGetFormat(At1HalTexture t) { return fake::textures.at(t).format; }
At1HalTextureUsage at1HalTextureGetUsage(At1HalTexture t) { return fake::textures.at(t).usage; }
}

bool g_scheduled_gpu=true, g_menu_redraw=false, g_window=true;
constexpr unsigned SDL_WINDOW_MINIMIZED=1, SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool) { return 0; }
namespace ps2 { std::uint32_t picture_frame() { return std::uint32_t(fake::latest_ee_frame); } }
#include "gpu_present_window.hpp"

void verify_uncaptured_source(const ps2::renderer::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t first=100;
    constexpr auto origin=10s;
    constexpr auto period=16'666'666ns;
    hp::set_interpolation_hz(240);
    hp::boundary.configure(240);
    auto &edge=hp::source_edge;
    edge.configure_motion(240,3);
    const auto epoch=edge.motion_epoch();
    g_live_submissions.bind_queue();
    at1::window_ui::publish_display({1280,720,1280,720,1});
    set_scheduled_presentation(true);
    set_scheduled_surface_visible(true);
    fake::slow_fixture=true;
    fake::no_motion_source=first+1;

    for (unsigned i=0;i<3;++i) {
        const auto token=first+i;
        fake::time_ns=duration_cast<nanoseconds>(origin+i*period).count();
        edge.time_motion_source(epoch,token,PresentationClock::now(),period);
        fake::scene_x=20*i;
        check(present(src,published_frame(token,(i*period).count())),"native source rejected");
        post::drain();
        service_gpu_presentation(false);
        check(fake::events().empty(),"first source deadline was bypassed");
        check(!desktop_input::pointer_bridge().original_playout_ticks(token),"prepared color authenticated pointer input");
    }
    for (unsigned i=0;i<3;++i) {
        fake::time_ns=duration_cast<nanoseconds>(origin+(3+i)*period).count();
        service_gpu_presentation(false);
        post::drain();
        fake::expect_ack(i+1,first+i,true);
        check(desktop_input::pointer_bridge().original_playout_ticks(first+i)==3,
              "successful original lost its playout delay before pointer admission");
    }
    check(fake::midpoint_draws==0,"uncertified source invented a pose");
    std::puts("uncaptured world source: three paced original ACKs PASS");
}

void verify_slow_schedule(const ps2::renderer::gpu::DisplaySource &src, std::string_view overlap) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    auto &edge=hp::source_edge;
    auto &cap=hp::boundary;
    fake::slow_fixture=true;
    hp::set_interpolation_hz(240);
    at1::window_ui::publish_display({1280,720,1280,720,1});
    g_live_submissions.bind_queue(); // one native queue across all scene resets
    auto origin=10s;
    auto advance=[&](nanoseconds t) {
        check(t.count()>=fake::time_ns.load(),"fixture rewound monotonic time");
        fake::time_ns=t.count();
    };
    auto pump=[&](nanoseconds t, bool pre=false) { advance(t); service_gpu_presentation(false,nullptr,pre); post::drain(); };
    auto time=[](nanoseconds t) { return PresentationClock::time_point(t); };
    std::uint64_t token=50;
    auto submit=[&](nanoseconds stamp,unsigned x,nanoseconds lead=-4ms,bool release=true) {
        advance(stamp);
        fake::latest_ee_frame=++token;
        fake::scene_x=x;
        edge.defer(token);
        edge.time_motion_source(edge.motion_epoch(),token,time(stamp+lead-16ms),16ms);
        const auto count=fake::events().size();
        check(present(src, published_frame(ps2::native_pointer_source(7,token),std::int64_t(token)*16'000'000),0),"source production unhandled");
        post::drain();
        check(g_live_submissions.seal_frame==token && g_live_submissions.seal_produced==time(stamp),"wrong timed indexed seal");
        check(!edge.eligible(token) && fake::events().size()==count,"source handoff consumed a display/pointer ACK");
        if (release) check(edge.release(token),"presentation touched the EE gate");
        return count;
    };
    auto ack=[&](std::size_t count,std::uint64_t f) { fake::expect_ack(count,ps2::native_pointer_source(7,f),true); };
    auto reset=[&] {
        set_scheduled_presentation(false);
        set_scheduled_presentation(true);
        set_scheduled_surface_visible(true);
        edge.configure_motion(0);
        cap.configure(0);
        cap.configure(60);
        edge.configure_motion(cap.effective_motion_rate(240));
        ++origin;
    };
    // Sources produced after their nominal presentation deadline are never
    // pushed into a catch-up queue or held to manufacture midpoint windows.
    for (const auto gap:{40ms,60ms,80ms}) {
        reset();
        auto stamp=duration_cast<nanoseconds>(origin);
        const auto drew=fake::midpoint_draws;
        for (unsigned i=0;i<5;++i,stamp+=gap) {
            const auto count=submit(stamp,10+10*i);
            check(edge.motion_deadline(token)==time(stamp-4ms),"source deadline unexpectedly moved");
            pump(stamp,true);
            ack(count+1,token);
            check(!scheduled_motion_pair(),"late source invented a midpoint window");
        }
        check(fake::midpoint_draws==drew,"expired interval spent an optional submission");
        const auto recovery=submit(stamp,70);pump(stamp);
        ack(recovery+1,token);
        ++fake::scene_lifetime;
        const auto cut=submit(stamp+gap,80);pump(stamp+gap);
        ack(cut+1,token);
        check(fake::midpoint_draws==drew,"cut produced false continuity");
    }
    // An optional midpoint that really fits an unchanged B deadline may
    // render; a planned or incomplete pose must not pause mandatory GS.
    reset();
    cap.configure(240);
    edge.configure_motion(cap.effective_motion_rate(240));
    auto stamp=duration_cast<nanoseconds>(origin);
    auto count=submit(stamp,30,-4ms);
    // A missed its own deadline: present it immediately, but an authentic
    // endpoint still lets the next on-time B fund a new motion slot.
    pump(stamp,true);ack(count+1,token);
    check(!scheduled_motion_pair(),"late endpoint created an expired motion slot");
    const auto drew=fake::midpoint_draws;
    stamp+=40ms;
    count=submit(stamp,50,20ms);
    const auto right=token;
    const auto pair=scheduled_motion_pair();
    check(pair.after==right && pair.midpoint>time(stamp) && pair.after_deadline==time(stamp+20ms),
          "funded pair did not arm before the exact canonical deadline");
    check(scheduled_source_deadline()==edge.motion_deadline(right),"funded midpoint added a hold");
    check(!pending_midpoint_turn(),"a plan without a ready output yielded a native turn");
    service_midpoint_before_native(nullptr);
    post::drain();
    check(fake::midpoint_draws==drew+1 && fake::events().size()==count,"early spare draw was not recorded without a source ACK");
    const auto phase=duration<double>(pair.midpoint-pair.before_deadline)/duration<double>(pair.after_deadline-pair.before_deadline);
    check(fake::sampled_times.back().span_ns==16'000'000 &&
          std::abs(fake::sampled_alphas.back()-phase)<1e-7 && phase>0.5,
          "adaptive spare used a fixed midpoint instead of the scheduled authored sample");
    fake::queue_empty=false;
    advance(duration_cast<nanoseconds>(pair.midpoint.time_since_epoch()));
    check(!pending_midpoint_turn(),"an incomplete midpoint parked GS");
    fake::queue_empty=true;
    check(pending_midpoint_turn() && !pending_midpoint_turn(),"a ready midpoint did not grant exactly one bounded turn");
    const auto presents=fake::presents;
    service_midpoint_before_native(nullptr);
    check(fake::presents==presents+1 && fake::events().size()==count,"ready optional present minted a source ACK");
    check(scheduled_source_deadline()==time(stamp+20ms),"shown midpoint moved canonical deadline");
    pump(stamp+20ms,true);ack(count+1,right);
    std::puts("spare midpoint: completed exact fence, one native turn, canonical deadline unchanged PASS");
    // Nominal slots do not set the adaptive plan's "presented" flag.
    // Give an actual on-grid draw the preceding slot, then release C while
    // the original B is still pending. Only B gets its source ACK.
    reset();
    cap.configure(120);
    edge.configure_motion(cap.effective_motion_rate(120));
    stamp=duration_cast<nanoseconds>(origin);
    const auto grid=hp::motion_grid(120);
    const auto first=stamp+3ms, last=first+grid*2;
    count=submit(stamp,20,3ms);
    pump(stamp,true);
    pump(first,true);ack(count+1,token);
    count=submit(first+1ms,40,last-(first+1ms));
    const auto b=token;
    const auto nominal=scheduled_motion_pair();
    check(nominal.after==b && nominal.midpoint==PresentationClock::time_point{} &&
          nominal.after_deadline==time(last),"fixture did not enter the non-adaptive route");
    const auto before=fake::presents;
    const auto recorded=fake::midpoint_draws;
    pump(first+grid-1ms);
    pump(first+grid);
    check(fake::presents==before+1 && fake::midpoint_draws==recorded+1 && fake::events().size()==count,
          "nominal motion did not present a fresh draw independent of a source ACK");
    edge.defer(b+1);
    check(edge.release(b+1) && edge.eligible(b+1),"the next EE edge did not open");
    advance(last);
    check(pending_source_precedes(b+1),"eligible next edge displaced the original after nominal motion");
    check(scheduled_source_deadline()==time(last),"the shown nominal pose moved the original deadline");
    pump(last,true);ack(count+1,b);
    check(!pending_source_precedes(b+1),"original ACK failed to consume the pending source");
    std::puts("nominal motion: exact original precedes an eligible next source PASS");

    // Adjacent native seals can overlap while A still owns its token. Once A
    // failed or B reached its unmodified deadline, A cannot take another turn.
    if (!overlap.empty()) {
        const bool failed_acquire=overlap=="older-acquire-failure";
        reset();
        cap.configure(240);
        edge.configure_motion(cap.effective_motion_rate(240));
        stamp=duration_cast<nanoseconds>(origin);
        count=submit(stamp,20,5ms);
        const auto a=token;
        const bool held=overlap=="older-successor-gate";
        submit(stamp+1ms,40,20ms,!held);
        const auto b=token;
        const auto pending_a=ps2::native_pointer_source(7,a);
        check(pending_original_frame()==a && fake::events().size()==count,
              "fixture did not retain two pending original sources");
        if (failed_acquire) {
            fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;
            pump(stamp+5ms,true);
            fake::expect_ack(count+1,pending_a,false);
            fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
            const auto acquires=fake::acquisitions;
            pump(stamp+11ms,true);
            check(fake::acquisitions==acquires,"failed older source retried ahead of its successor");
        }
        const auto acquires=fake::acquisitions;
        if (overlap=="older-cap") {
            pump(stamp+20ms,true);
            check(fake::acquisitions==acquires,"predecessor spent the cap turn needed by the successor");
        }
        if (held) {
            pump(stamp+21ms,true);
            check(fake::acquisitions==acquires && !edge.eligible(b),
                  "due successor's unresolved EE gate let the predecessor spend its cap turn");
            check(edge.release(b),"presentation touched the due successor's EE gate");
        }
        pump(stamp+21ms,true);
        ack(count+2,b);
        check(fake::acquisitions==acquires+1 && !pending_original_frame() && !g_pending_present_source,
              "older source took the successor's only due acquisition");
        const auto receipts=fake::events();
        check(receipts[count].frame==pending_a && !receipts[count].success,
              "superseded older source did not retire exactly once with a negative ACK");
        std::printf("overlapping seals: %.*s cannot take successor's turn PASS\n",int(overlap.size()),overlap.data());
    }
    set_scheduled_presentation(false);
    motion::output.reset();
    std::puts("40/60/80 ms: no late midpoint hold; source ACK, recovery and cut PASS");
}

void verify_optional_finish(const ps2::renderer::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    {
        motion::OptionalFinish finish;
        const auto base=hp::Clock::time_point(1s);
        const motion::FinishCost expensive{5'760'000,600};
        const motion::FinishCost cheaper{5'760'000,100};
        finish.missed_record(1,expensive,base,base+5ms);
        check(finish.can_prepare(1,expensive,base+6ms),"one expired CPU recording stopped subsequent slots");
        finish.missed_record(1,expensive,base+10ms,base+15ms);
        check(!finish.can_prepare(1,expensive,base+16ms),"CPU overload left repeated expired replay enabled");
        check(finish.can_prepare(1,cheaper,base+16ms),"CPU overload blocked a smaller scene");
    }
    auto &edge=hp::source_edge;
    auto &gate=fake::optional_finish;
    fake::slow_fixture=true;
    gate.render_owner=std::this_thread::get_id();
    g_shader_backend="dx12";
    hp::set_interpolation_hz(240);
    hp::boundary.configure(240);
    edge.configure_motion(240);
    at1::window_ui::publish_display({1280,720,1280,720,1});
    g_live_submissions.bind_queue();
    set_scheduled_presentation(true);
    set_scheduled_surface_visible(true);
    const auto set_time=[](TestClock::time_point t) { fake::time_ns=t.time_since_epoch().count(); };
    std::uint64_t token=100;
    const auto submit=[&](TestClock::time_point stamp,unsigned x,nanoseconds lead) {
        set_time(stamp);
        fake::scene_x=x;
        fake::latest_ee_frame=++token;
        edge.defer(token);
        constexpr auto nominal=16ms;
        edge.time_motion_source(edge.motion_epoch(),token,stamp+lead-nominal,nominal);
        check(present(src, published_frame(ps2::native_pointer_source(7,token),std::int64_t(token)*16'000'000),0),"source production unhandled");
        post::drain();
        check(edge.release(token),"optional finish affected the EE gate");
    };
    const auto pump=[&](TestClock::time_point stamp) { set_time(stamp); service_gpu_presentation(false,nullptr,true); post::drain(); };
    const auto ack=[&](unsigned count) { fake::expect_ack(count,ps2::native_pointer_source(7,token),true); };
    const auto wait_count=[&](const unsigned &count,unsigned want,const char *why) {
        std::unique_lock lock(gate.mutex);
        // Presentation uses a frozen steady clock. The failure watchdog must
        // use the real wall clock or a missing worker can wait forever.
        check(gate.cv.wait_until(lock,system_clock::now()+seconds(2),[&] { return count>=want; }),why);
    };
    const auto permit_finish=[&] {
        std::lock_guard lock(gate.mutex);
        gate.allowed=true;
        gate.cv.notify_all();
    };
    const auto wait_idle=[&] {
        const auto bound=real_now()+seconds(2);
        while (!motion::optional_finish.idle() && real_now()<bound) std::this_thread::yield();
        check(motion::optional_finish.idle(),"abandoned optional handles still occupy the finish lane");
    };
    const auto origin=TestClock::time_point(10s);
    submit(origin,10,3ms);pump(origin);pump(origin+3ms);ack(1);
    submit(origin+40ms,20,20ms);
    const auto first=scheduled_motion_pair();
    check(first.midpoint!=TestClock::time_point{} && first.after_deadline==origin+60ms,
          "moving pair did not arm within its natural window");
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,1,"optional finish did not reach the controlled API");
    const auto before=fake::submissions;
    pump(first.after_deadline);ack(2);
    check(fake::submissions==before+1 && fake::midpoint_draws==1,"expired finish blocked the canonical successor or escaped to the queue");
    // A new naturally eligible pair cannot replace the one occupied encoder.
    submit(origin+80ms,30,20ms);
    check(scheduled_motion_pair().midpoint==TestClock::time_point{},"occupied lane armed another midpoint");
    pump(origin+100ms);ack(3);
    check(fake::midpoint_draws==1,"more than one optional recording was outstanding");
    permit_finish();
    wait_count(gate.released,1,"overdue command buffer was not retired");
    check(gate.queued==0,"late optional work appeared on the canonical queue");
    wait_idle();
    const auto cold=g_live_submissions.epoch;
    const auto estimate=[&] {
        return motion::optional_finish.preparation_cost(cold,motion::record_cost,PresentationClock::now());
    };
    check(estimate()>12ms,"long Finish did not constrain the immediate lookahead");

    submit(origin+120ms,40,20ms);
    const auto next=scheduled_motion_pair();
    const auto count=fake::events().size();
    check(next.midpoint!=TestClock::time_point{} && next.after_deadline==origin+140ms,"one late finish disabled recovery");
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,2,"fresh optional finish did not reach the controlled API");
    permit_finish();
    wait_count(gate.finished,2,"fresh optional finish did not complete");
    const ScheduledMotionSlot slot{next.before,next.after,next.midpoint,next.midpoint_expires,240,1};
    const auto bound=real_now()+seconds(2);
    const auto previous=fake::submissions;
    do {
        present_scheduled_picture(false,false,&slot);
        std::this_thread::yield();
    } while (fake::submissions==previous && real_now()<bound);
    check(fake::submissions==previous+1 && gate.queued==1 && fake::events().size()==count,
          "fresh optional queue was not owned by render or consumed source ACK");
    const auto prior_presents=fake::presents;
    pump(next.midpoint);
    check(fake::presents==prior_presents+1 && fake::events().size()==count,"fresh optional command did not present once without source ACK");
    check(scheduled_source_deadline()==origin+140ms,"ready finish extended the canonical deadline");
    pump(origin+140ms);ack(4);

    // The GPU may still be executing B when the CPU could already prepare
    // its optional pose. Keep the exact source fence pending while Finish
    // completes, then admit only after the mandatory queue credit is free.
    fake::queue_empty=false;
    submit(origin+160ms,50,20ms);
    const auto overlap=scheduled_motion_pair();
    const auto source_fence=g_live_submissions.seal_index;
    const auto source_submissions=fake::submissions;
    const auto source_acquisitions=fake::acquisitions;
    check(overlap.midpoint!=TestClock::time_point{},"pending source did not retain its exact motion pair");
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,3,"pending GPU source blocked optional CPU preparation");
    check(fake::submissions==source_submissions && fake::acquisitions==source_acquisitions &&
          fake::events().size()==4 && g_live_submissions.completed<source_fence,
          "CPU preparation spent GPU credit, acquired a drawable or completed the source");
    permit_finish();
    wait_count(gate.finished,3,"overlapped optional finish did not complete");
    const ScheduledMotionSlot overlap_slot{overlap.before,overlap.after,overlap.midpoint,overlap.midpoint_expires,240,1};
    check(present_scheduled_picture(false,false,&overlap_slot)==PictureAdmission::deferred &&
          fake::submissions==source_submissions && gate.queued==1,
          "ready CPU commands bypassed the pending source fence");
    fake::poll_completed_index=source_fence;
    const auto overlap_bound=real_now()+seconds(2);
    do {
        present_scheduled_picture(false,false,&overlap_slot);
        std::this_thread::yield();
    } while (fake::submissions==source_submissions && real_now()<overlap_bound);
    check(fake::submissions==source_submissions+1 && gate.queued==2,
          "completed source did not admit its already prepared optional command");
    const auto drawing=g_live_submissions.last;
    set_time(overlap.midpoint);
    check(present_scheduled_picture(false,false,&overlap_slot)==PictureAdmission::completed &&
          g_live_submissions.completed==source_fence && g_live_submissions.last>drawing,
          "exact optional draw did not order its blit without advancing physical completion");
    check(fake::acquisitions==source_acquisitions+1 && fake::events().size()==4,
          "ordered overlapped pose was not presented exactly once without source ACK");
    fake::complete_work(g_live_submissions.last);
    g_live_submissions.collect();
    check(scheduled_source_deadline()==origin+180ms,"overlapped preparation moved the source deadline");
    fake::queue_empty=true;
    pump(origin+180ms);ack(5);

    submit(origin+200ms,60,20ms);
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,4,"reset control did not reach the controlled API");
    set_scheduled_presentation(false);
    fake::expect_ack(6,ps2::native_pointer_source(7,token),false);
    permit_finish();
    wait_count(gate.released,4,"a reset left optional work unretired");
    check(gate.queued==2,"a canceled renderer generation submitted optional work");
    wait_idle();

    // Start a nominal pose before the ordinary one-millisecond lead. The
    // window's pre-GS turn may record but cannot acquire or submit anything.
    set_scheduled_presentation(true,[] {
        auto &finish=fake::optional_finish;
        std::lock_guard lock(finish.mutex);
        ++finish.wakes;
        finish.cv.notify_all();
    });
    submit(origin+240ms,70,3ms);pump(origin+243ms);ack(7);
    submit(origin+244ms,80,15'700us);
    const auto nominal=scheduled_motion_pair();
    const auto nominal_due=origin+243ms+hp::motion_grid(240);
    check(nominal && nominal.midpoint==TestClock::time_point{} && nominal.after_deadline==origin+259'700us,
          "early preparation fixture did not retain an exact nominal pair");
    check(PresentationClock::now()+hp::motion_record_lead < nominal_due,
          "nominal preparation fixture is already in the normal recording turn");
    const auto nominal_submissions=fake::submissions, nominal_acquires=fake::acquisitions;
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,5,"nominal pre-GS turn did not start the optional finish worker");
    check(fake::submissions==nominal_submissions && fake::acquisitions==nominal_acquires &&
          fake::events().size()==7 && scheduled_source_deadline()==nominal.after_deadline,
          "nominal CPU-only preparation consumed a GPU, drawable or source turn");
    permit_finish();
    wait_count(gate.wakes,1,"nominal finish was not published and did not wake the window");
    set_time(nominal_due-hp::motion_record_lead);
    const auto nominal_bound=real_now()+seconds(2);
    do {
        service_gpu_presentation(false);
        std::this_thread::yield();
    } while (fake::submissions==nominal_submissions && real_now()<nominal_bound);
    check(fake::submissions==nominal_submissions+1 && fake::acquisitions==nominal_acquires,
          "exact nominal finish was not submitted within its original slot");
    set_time(nominal_due);
    service_gpu_presentation(false);post::drain();
    check(fake::acquisitions==nominal_acquires+1 && fake::events().size()==7,
          "nominal pose did not present at its own turn independently of source ACK");
    pump(nominal.after_deadline);ack(8);

    set_time(origin+600ms);
    check(g_live_submissions.epoch==cold && estimate()==8ms,"old Finish blocked a same-epoch probe indefinitely");
    submit(origin+610ms,90,3ms);pump(origin+613ms);ack(9);
    submit(origin+614ms,100,15'700us);
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,6,"recovered estimate did not start a fresh Finish");
    permit_finish();
    wait_count(gate.wakes,2,"fresh Finish did not publish a replacement estimate");
    check(g_live_submissions.epoch==cold && estimate()==8ms,"fresh cheap Finish inherited expired history");
    set_scheduled_presentation(false);
    fake::expect_ack(10,ps2::native_pointer_source(7,token),false);
    wait_idle();
    finish_motion_output();
    std::puts("DX12 nominal finish: early CPU-only recording, unchanged slot and source ACK PASS");
    std::puts("DX12 optional finish: CPU preparation overlaps a pending source; submit and present retain exact fences PASS");
    std::puts("DX12 optional finish: late disposal, canonical progress, exact in-window queue and ACK PASS");
}


void verify_retained_visibility(const ps2::renderer::gpu::DisplaySource &src, const char *backend) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    const auto stamp=PresentationClock::time_point(20s);
    const auto advance=[](PresentationClock::duration elapsed) {
        fake::time_ns+=duration_cast<nanoseconds>(elapsed).count();
    };
    fake::time_ns=duration_cast<nanoseconds>(stamp.time_since_epoch()).count();
    constexpr std::uint64_t source=2001;
    g_shader_backend=backend;
    hp::set_interpolation_hz(0);
    hp::boundary.configure(0);
    set_scheduled_presentation(true);
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();
    auto &pointer=desktop_input::pointer_bridge();
    pointer.publish_environment({true,true,false,1,1280,720,1280,720});
    pointer.reset_scene_timeline(0);
    pointer.shown_scene(0,source-1,false);
    constexpr std::uint64_t ring_id=91;
    desktop_input::Surface ring{desktop_input::SurfaceKind::menu,ring_id,source-1,false,false,true};
    ring.scene_pointer=desktop_input::ScenePointer::battle_commands;
    pointer.publish(ring);
    check(present(src,published_frame(source),0),"visible source was not ingested");
    post::drain();
    check(fake::events().empty(),"ingress alone acknowledged the source");
    const auto seals=fake::seal_calls;
    const auto acquired=fake::acquisitions;
    fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;
    check(present_scheduled_picture(false,false)==PictureAdmission::rejected &&
          fake::acquisitions==acquired+1 && scheduled_picture_needs_present(),
          "first source attempt did not bypass idle grace");
    fake::expect_ack(1,source,false);
    fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
    (void)present_scheduled_picture(false,false);
    post::drain();
    check(fake::acquisitions==acquired+2 && !scheduled_picture_needs_present() && fake::events().size()==1,
          "source retry was delayed or acknowledged more than once");
    desktop_input::PointerDispatch click{};
    pointer.set_event_sink([&](const auto &event){click=event;});
    pointer.click(source,32768,32768,false);
    pointer.set_event_sink({});
    desktop_input::PointerCommand command{};
    check(click.command.presented_frame==source && pointer.submit(click,source) && !pointer.take(source,ring_id,command),
          "visible retry hit the previous battle geometry while its own snapshot was unavailable");
    advance(16ms);
    check(present_scheduled_picture(true,false)==PictureAdmission::no_work && fake::acquisitions==acquired+2,
          "fresh unchanged picture spent an idle drawable");
    (void)present_scheduled_picture(false,true);
    post::drain();
    check(fake::acquisitions==acquired+3,"explicit redraw was delayed by idle grace");
    advance(50ms);

    const auto assert_repeat_deferred=[&](const char *why) {
        const auto acquisitions=fake::acquisitions, submissions=fake::submissions;
        const auto waits=fake::waited.size();
        check(present_scheduled_picture(true,false)==PictureAdmission::deferred,why);
        check(fake::acquisitions==acquisitions && fake::submissions==submissions && fake::waited.size()==waits,
              "an idle repeat touched the drawable or took canonical queue credit while deferred");
        check(present_scheduled_picture(true,false)==PictureAdmission::no_work,
              "a deferred repeat immediately retried without yielding to source work");
    };
    if (post::enabled()) {
        // Occupy the real render handoff with native work that has no
        // drawable. Its worker cannot finish while the optional turn runs.
        auto &worker=fake::native_finish;
        auto &job=post::slot();
        job.enc=at1HalBeginEncoding(g_device,nullptr);
        job.trace_route="fixture-retained-upload";
        job.trace_frame=source;
        {
            std::lock_guard lock(worker.mutex);
            worker.encoder=job.enc;
        }
        post::go();
        try {
            std::unique_lock lock(worker.mutex);
            check(worker.cv.wait_until(lock,system_clock::now()+seconds(3),[&]{return worker.entered;}),
                  "native work did not reach the submit worker");
            lock.unlock();
            assert_repeat_deferred("idle repeat waited for the native submit worker");
        } catch (...) {
            std::lock_guard lock(worker.mutex);
            worker.released=true;
            worker.cv.notify_all();
            throw;
        }
        {
            std::lock_guard lock(worker.mutex);
            worker.released=true;
            worker.cv.notify_all();
        }
        post::drain();
        advance(16ms);
    }

    const auto capture=std::to_string(source+1);
    check(ps2::os::set_env("PS2_PRESENT_CAPTURE_DIR",ps2::os::env("AGENT_OUT_DIR")) &&
          ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES",capture),"fixture capture environment");
    g_present_capture.configure(At1HalTextureUsage_CopySrc,At1HalTextureFormat_BGRA8Unorm);
    check(g_present_capture.requested(source+1),"the upcoming source capture was not armed");
    assert_repeat_deferred("idle repeat took the drawable reserved for exact capture");
    check(g_present_capture.requested(source+1),"idle repeat retired a future capture request");
    g_present_capture.discard(source+1,"ending fixture capture");
    advance(16ms);

    // Keep only the canonical credit free. Complete just the oldest work
    // and leave a newer submission outstanding when testing a deeper queue.
    fake::queue_empty=false;
    At1HalSubmissionIndex oldest{};
    for (unsigned reserved=1;reserved<LiveSubmissions::limit();++reserved) {
        const auto encoder=at1HalBeginEncoding(g_device,nullptr);
        const auto command=at1HalEncoderFinish(encoder,nullptr);
        check(command!=nullptr,"fixture native command was not recorded");
        const auto fence=g_live_submissions.submit(command);
        if (!oldest) oldest=fence;
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);
    }
    assert_repeat_deferred("idle repeat spent the last GPU submission credit");
    advance(16ms);
    fake::poll_completed_index=oldest;

    fake::PresentGate gate(post::enabled());
    const auto presents=fake::presents;
    const auto waits=fake::waited.size();
    const auto result=present_scheduled_picture(true,false);
    check(result==(post::enabled()?PictureAdmission::pending:PictureAdmission::completed),
          "idle repeat did not resume after the oldest GPU work completed");
    gate.inspect_and_release("admitted repeat did not reach native present",[&] {
        check(present_scheduled_picture(true,false)==PictureAdmission::pending && fake::acquisitions==acquired+4,
              "in-flight native repeat allowed a second drawable");
    });
    post::drain();
    check(fake::presents==presents+1 && fake::acquisitions==acquired+4 &&
          fake::waited.size()==waits && fake::events().size()==1 && fake::seal_calls==seals,
          "idle repeat waited, rerasterized, or minted a source ACK");

    fake::queue_empty=true;
    g_live_submissions.poll();
    set_scheduled_surface_visible(false);
    check(present(src,published_frame(source+1),0),"hidden source was not ingested");
    post::drain();
    check(scheduled_repeat_due(),"hidden source armed visible idle grace");
    reset_presentation();
    fake::expect_ack(2,source+1,false);
    std::puts("retained visibility: source, retry, redraw, idle grace and queue credit PASS");
}

void verify_source_history(const ps2::renderer::gpu::DisplaySource &src) {
    using namespace ps2::renderer::gpu;
    using fake::check;
    host_presentation::set_interpolation_hz(0);
    host_presentation::boundary.configure(0);
    set_scheduled_presentation(true);
    set_scheduled_surface_visible(false);
    g_live_submissions.bind_queue();
    auto field=src;
    const auto ingest=[&](const DisplaySource &source,std::uint64_t frame,bool) {
        const auto displayed=fake::seal_calls;
        check(present(source,published_frame(frame),0),"field source was not ingested"); post::drain();
        check(g_picture.frame==frame && g_picture.blit[4]==0 && fake::seal_calls==displayed+1,
              "native surface seal lost a duplicate, skipped, rewind or progressive source");
    };
    ingest(src,3000,false);
    ingest(field,3001,false);
    ingest(field,3001,false);
    ingest(field,3002,true);
    ingest(field,3004,false);
    ingest(field,3001,false);
    ingest(src,3002,false);
    ingest(field,3003,false);
    ingest(field,3004,true);
    const auto before=fake::events();
    check(std::none_of(before.begin(),before.end(),[](const auto &ack){return ack.success;}),
          "source field preparation acknowledged native success");
    (void)present_scheduled_picture(false,false); post::drain();
    fake::expect_ack(before.size()+1,3004,true);
    const auto seals=fake::seal_calls;
    (void)present_again(); post::drain();
    check(fake::seal_calls==seals && fake::events().size()==before.size()+1,"field repeat advanced or acknowledged source history");
    reset_presentation();
    check(!scheduled_picture_available(),"reset kept old field history");
    std::puts("source retention: duplicate, skipped, rewind, progressive and reset PASS");
}

void verify_clocked_originals(const ps2::renderer::gpu::DisplaySource &src,bool win32_fifo=false) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t a=2101,b=2102,c=2103;
    constexpr auto period=16'666'666ns;
    const auto first=PresentationClock::time_point(10s);
    const auto advance=[](PresentationClock::time_point t) {
        const auto value=duration_cast<nanoseconds>(t.time_since_epoch()).count();
        check(value>=fake::time_ns.load(),"clocked source fixture rewound monotonic time");
        fake::time_ns=value;
    };
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    hp::set_interpolation_hz(0);
    hp::boundary.configure(60);
    hp::source_edge.configure_motion(0,1,true);
    at1::window_ui::publish_display({1280,720,1280,720,5});
    static std::atomic<unsigned> acquire_wakes{};
    if (win32_fifo) {
        check(!post::enabled(),"fixture requires native Vulkan queue ownership");
        g_present_mode=At1HalPresentMode_Fifo;
        g_surface_target.kind=SurfaceTarget::Win32;
    }
    set_scheduled_presentation(true,win32_fifo ? +[] { ++acquire_wakes; } : nullptr);
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();
    const auto source=[](std::uint64_t frame) { return ps2::native_pointer_source(7,frame); };
    const auto stamp=[&](std::uint64_t frame,PresentationClock::time_point natural) {
        hp::source_edge.defer(frame);
        hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),frame,natural,period);
        check(present(src,published_frame(source(frame)),0),"clocked original did not reach native owner");
        post::drain();
        check(hp::source_edge.release(frame),"native render consumed the source clock gate");
    };
    const auto show_original=[&] {
        const auto due=scheduled_source_deadline();
        const auto n_wakes=acquire_wakes.load();
        const auto n_acks=fake::events().size();
        service_gpu_presentation(false); post::drain();
        if (!win32_fifo) return;
        check(fake::events().size()==n_acks && hold_for_canonical_present(),
              "paced original did not hand the wait to the acquire worker");
        const auto until=system_clock::now()+3s;
        while (acquire_wakes==n_wakes && system_clock::now()<until) std::this_thread::yield();
        check(acquire_wakes==n_wakes+1,"Win32 FIFO acquire did not wake the window owner");
        check(scheduled_source_deadline()==due,"ready drawable lost the clock turn it already owned");
        service_gpu_presentation(false); post::drain();
    };
    advance(first);
    stamp(a,first);
    check(scheduled_source_deadline()==first+period,"original did not retain its exact deadline");
    advance(first+period-500us);
    stamp(b,first+period);
    check(pending_original_frame()==a && fake::events().empty() && !pending_source_precedes(b),
          "eligible B displaced the immutable A before its cap turn");
    check(present_scheduled_picture(false,false)==PictureAdmission::no_work,"A presented early");
    const auto due=first+period+4ms;
    advance(due);
    if (win32_fifo) fake::after_acquire=[&] { advance(due+2ms); };
    show_original();
    fake::expect_ack(1,source(a),true);
    check(scheduled_source_deadline()==first+period*2 && pending_original_frame()==b &&
          hp::boundary.deadline()>scheduled_source_deadline(),"B lost its exact turn to the previous acquire delay");
    advance(first+period*2-300us);
    stamp(c,first+period*2);
    advance(first+period*2);
    show_original();
    fake::expect_ack(2,source(b),true);
    check(scheduled_source_deadline()==first+period*3 && pending_original_frame()==c,
          "third source lost the stamped deadline");
    if (win32_fifo) {
        advance(first+period*3);
        show_original();
        fake::expect_ack(3,source(c),true);
        check(fake::acquisitions==3 && fake::presents==3 && fake::texture_releases==3,
              "Win32 FIFO originals did not each spend one surface turn");
        std::puts("clocked Win32 Vulkan FIFO: acquire delay preserves all three source turns PASS");
    } else {
        hp::source_edge.configure_motion(0);
        suspend_presentation();
        fake::expect_ack(3,source(c),false);
        std::puts("clocked originals: immutable FIFO, exact deadlines and retirement PASS");
    }
    set_scheduled_presentation(false);
}

void verify_vulkan_early_acquire(const ps2::renderer::gpu::DisplaySource &src,std::string_view scenario) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t frame=2501;
    constexpr auto period=16'666'666ns;
    const auto due=PresentationClock::time_point(10s);
    const auto advance=[](PresentationClock::time_point t) {
        fake::time_ns=duration_cast<nanoseconds>(t.time_since_epoch()).count();
    };
    static std::atomic<unsigned> wakes{};
    const auto wait_for_worker=[](unsigned count) {
        const auto limit=system_clock::now()+3s;
        while (wakes<count && system_clock::now()<limit) std::this_thread::yield();
        check(wakes==count,"acquire worker did not return the exact drawable");
    };
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    g_present_mode=At1HalPresentMode_Fifo;
    g_surface_target.kind=SurfaceTarget::Win32;
    hp::boundary.configure(60);
    hp::source_edge.configure_motion(0,0,true);
    at1::window_ui::publish_display({1280,720,1280,720,5});
    set_scheduled_presentation(true,+[] { ++wakes; });
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();
    advance(due-8ms);
    hp::source_edge.defer(frame);
    hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),frame,due,period);
    check(present(src,published_frame(frame)),"original did not reach the native queue");
    const auto wake=scheduled_source_acquire_wake();
    check(wake==due-4ms && !prepare_scheduled_source_drawable() && !fake::acquisitions,
          "acquire escaped its bounded lead");
    advance(wake);
    const auto prior_waits=fake::waited.size();
    const auto cmd=reinterpret_cast<At1HalCommandBuffer>(12);
    At1HalSubmissionIndex first=0;
    if (scenario=="credit") {
        fake::queue_empty=false;
        first=g_live_submissions.submit(cmd);
        g_live_submissions.submit(cmd);
        check(!prepare_scheduled_source_drawable() && fake::waited.size()==prior_waits,
              "speculative acquire waited on a saturated live submission budget");
        fake::complete_work(first);
    }
    auto &gate=fake::native_acquire;
    gate.block=scenario=="late";
    check(prepare_scheduled_source_drawable(),"ready exact original did not start pre-acquisition");
    if (scenario=="late") {
        {
            std::unique_lock lock(gate.mutex);
            check(gate.cv.wait_for(lock,3s,[&] { return gate.entered; }),"worker did not enter acquire");
        }
        check(protected_source_acquire_until()==PresentationClock::time_point{},
              "early acquire held native work before the source edge");
        advance(due);
        check(protected_source_acquire_until()==PresentationClock::time_point{},
              "native work slept behind an unreleased source");
        check(hp::source_edge.release(frame),"production gate was consumed prematurely");
        check(protected_source_acquire_until()==due+1ms,"due source lost its bounded drawable handoff");
        advance(due+1ms);
        check(protected_source_acquire_until()==PresentationClock::time_point{},
              "unresolved acquire held native work beyond the handoff budget");
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().empty(),
              "nominal edge converted unresolved WSI work into a receipt");
        {
            std::lock_guard lock(gate.mutex);
            gate.release=true;
            gate.block=false;
            gate.cv.notify_all();
        }
    }
    wait_for_worker(1);
    if (scenario!="late") {
        check(scheduled_source_deadline()==due && !scheduled_picture_available() &&
              present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().empty() &&
              hp::boundary.deadline()==PresentationClock::time_point{},
              "finished acquire spent a source turn or produced a receipt before nominal admission");
        if (scenario=="resize") {
            fake::discard_for_resize=true;
            resize_surface(1024,768);
            fake::discard_for_resize=false;
            check(fake::surface_configures==1 && fake::texture_releases==1 && !fake::outstanding_image,
                  "old swapchain retained the pre-acquired image after resize");
            check(prepare_scheduled_source_drawable(),"source could not acquire the replacement swapchain");
            wait_for_worker(2);
        }
        if (scenario=="epoch") {
            hp::source_edge.configure_motion(0);
            hp::source_edge.configure_motion(0,0,true);
            fake::discard_for_resize=true;
            check(present_scheduled_picture(false,false)==PictureAdmission::deferred &&
                  fake::events().empty() && fake::texture_releases==1 && !fake::outstanding_image,
                  "old timing epoch presented its prefetched image");
            fake::discard_for_resize=false;
            set_scheduled_presentation(false);
            fake::expect_ack(1,frame,false);
            std::puts("Vulkan early acquire: stale timing epoch discarded PASS");
            return;
        }
        advance(due);
        check(!scheduled_picture_available(),"finished acquire bypassed the EE source edge");
        check(hp::source_edge.release(frame),"production gate was consumed prematurely");
    }
    if (scenario=="credit") {
        fake::prefetch_credit_pressure=true;
        g_live_submissions.submit(cmd);
        check(present_scheduled_picture(false,false)==PictureAdmission::pending &&
              fake::events().empty() && fake::waited.size()==prior_waits,
              "ready drawable submitted without a live credit");
        fake::queue_empty=true;
    }
    check(present_scheduled_picture(false,false)==PictureAdmission::completed,
          "a ready drawable missed the exact admitted source");
    fake::expect_ack(1,frame,true);
    check(fake::presents==1 && fake::acquisitions==1+int(scenario=="resize") &&
          fake::texture_releases==fake::acquisitions && fake::waited.size()==prior_waits,
          "early acquire lost a drawable, repeated a present, or blocked on credit");
    set_scheduled_presentation(false);
    std::puts("Vulkan early acquire: lead, exact admission and drawable lifetime PASS");
}

void verify_vulkan_source_lead(const ps2::renderer::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    constexpr std::uint64_t first=2510;
    constexpr auto period=16'666'666ns, lead=4'166'667ns;
    const auto first_stamp=PresentationClock::time_point(10s);
    const auto advance=[](PresentationClock::time_point t) {
        fake::time_ns=duration_cast<nanoseconds>(t.time_since_epoch()).count();
    };
    static std::atomic<unsigned> wakes{};
    const auto wait_for_worker=[](unsigned count) {
        const auto limit=system_clock::now()+3s;
        while (wakes<count && system_clock::now()<limit) std::this_thread::yield();
        check(wakes==count,"Vulkan source lead worker did not return its drawable");
    };
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    g_present_mode=At1HalPresentMode_Fifo;
    g_surface_target.kind=SurfaceTarget::Win32;
    hp::set_interpolation_hz(0);
    hp::boundary.configure(60);
    hp::source_edge.configure_motion(0,0,true);
    at1::window_ui::publish_display({1280,720,1280,720,5});
    set_scheduled_presentation(true,+[] { ++wakes; });
    set_scheduled_surface_visible(true);
    g_live_submissions.bind_queue();

    const auto stage=[&](std::uint64_t frame,PresentationClock::time_point stamp,bool clock_only_wait) {
        advance(stamp-8ms);
        hp::source_edge.defer(frame);
        hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),frame,stamp,period,{},clock_only_wait);
        check(present(src,published_frame(frame)),"timed source did not reach the native queue");
        post::drain();
    };
    for (unsigned i=0;i<2;++i) {
        const auto frame=first+i;
        const auto stamp=first_stamp+period*i;
        const auto due=stamp-lead;
        stage(frame,stamp,true);
        check(scheduled_source_deadline()==due && hp::source_edge.original_timing(frame).deadline==stamp,
              "source lead lost its bounded phase or rewrote the EE stamp");
        advance(due-1ns);
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::events().size()==i,
              "Vulkan lead admitted a source before the shifted turn");
        advance(due);
        check(!hp::source_edge.eligible(frame) && present_scheduled_picture(false,false)==PictureAdmission::pending,
              "sealed original did not start its drawable on the shifted turn");
        wait_for_worker(i+1);
        check(present_scheduled_picture(false,false)==PictureAdmission::completed,
              "ready drawable could not show the exact source before its EE edge");
        fake::expect_ack(i+1,frame,true);
        advance(stamp);
        check(hp::source_edge.release(frame),"early Present changed the EE gate");
        check(present_scheduled_picture(false,false)==PictureAdmission::no_work && fake::presents==int(i+1),
              "EE release repeated an original already shown early");
    }

    const auto third_stamp=first_stamp+period*2;
    stage(first+2,third_stamp,false);
    advance(third_stamp-lead);
    check(scheduled_source_deadline()==third_stamp && present_scheduled_picture(false,false)==PictureAdmission::no_work,
          "source with an unproved EE wait began an early turn");
    advance(third_stamp);
    check(present_scheduled_picture(false,false)==PictureAdmission::no_work && hp::source_edge.release(first+2),
          "source without clock-only timing bypassed its EE gate");
    check(present_scheduled_picture(false,false)==PictureAdmission::pending,"nominal source did not acquire");
    wait_for_worker(3);
    check(present_scheduled_picture(false,false)==PictureAdmission::completed,"nominal source did not present");
    fake::expect_ack(3,first+2,true);

    const auto fourth_stamp=first_stamp+period*3;
    stage(first+3,fourth_stamp,true);
    advance(fourth_stamp-lead);
    check(present_scheduled_picture(false,false)==PictureAdmission::pending,"fourth source did not acquire");
    wait_for_worker(4);
    hp::source_edge.configure_motion(0);
    hp::source_edge.configure_motion(0,0,true);
    fake::discard_for_resize=true;
    check(present_scheduled_picture(false,false)==PictureAdmission::deferred && fake::presents==3 && !fake::outstanding_image,
          "drawable from the old presentation epoch was shown");
    fake::discard_for_resize=false;
    set_scheduled_presentation(false);
    fake::expect_ack(4,first+3,false);
    check(fake::acquisitions==4 && fake::texture_releases==4,"Vulkan source lead leaked an acquired image");
    std::puts("Vulkan source lead: exact early ACK, nominal wait and stale drawable PASS");
}

enum class HeldPreparation {
    ordinary, prequeue, short_runway, producer_pressure, native_pressure, native_owner,
    held_source_pressure, held_source_room, reserve_h, reserve_h_retry,
    reserve_h_overlay, reserve_no_h, reserve_no_b, reserve_native_pressure
};
void verify_held_transport(const ps2::renderer::gpu::DisplaySource &src,HeldPreparation test=HeldPreparation::ordinary) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    namespace ui=at1::window_ui;
    constexpr std::uint64_t a=2001,h=2002,b=2003,c=2004,revision=5,owner=7;
    const auto period=16'666'667ns;
    const auto first=PresentationClock::time_point(10s);
    const auto origin=first-3*period;
    const auto advance=[](PresentationClock::time_point t) {
        const auto value=duration_cast<nanoseconds>(t.time_since_epoch()).count();
        check(value>=fake::time_ns.load(),"held transport fixture rewound monotonic time");
        fake::time_ns=value;
    };
    fake::slow_fixture=true;
    const bool reserve=test>=HeldPreparation::reserve_h;
    fake::held_transport=test==HeldPreparation::reserve_no_h ? 0 : h;
    const bool prequeue=test!=HeldPreparation::ordinary;
    auto &finish=fake::optional_finish;
    g_shader_backend=prequeue ? "dx12" : "vulkan";
    if (prequeue) finish.render_owner=std::this_thread::get_id();
    hp::set_interpolation_hz(360);
    hp::source_edge.configure_motion(360,3);
    hp::boundary.configure(reserve ? 360 : 0);
    ui::publish_display({1280,720,1280,720,revision});
    set_scheduled_presentation(true,prequeue ? +[] {
        auto &gate=fake::optional_finish;
        std::lock_guard lock(gate.mutex);
        ++gate.wakes;
        gate.cv.notify_all();
    } : nullptr);
    set_scheduled_surface_visible(true);
    g_window_pipeline=reinterpret_cast<At1HalRenderPipeline>(82);
    g_live_submissions.bind_queue();
    const auto source=[](std::uint64_t frame) { return ps2::native_pointer_source(7,frame); };
    const auto submit_source=[&](std::uint64_t frame,unsigned alias,unsigned x) {
        const auto ack_count=fake::events().size();
        const auto natural=origin+period*(frame-a);
        const auto delayed=test==HeldPreparation::producer_pressure && frame==b ? 9ms : 0ms;
        advance(natural+delayed);
        hp::source_edge.time_motion_source(hp::source_edge.motion_epoch(),frame,natural,period,hp::Clock::now());
        if (alias) {
            auto layer=std::make_shared<WindowLayer>();
            layer->packet.space=ui::space();
            layer->packet.frame=frame;
            layer->packet.owner_epoch=owner;
            layer->packet.layer=ui::Layer::hud;
            layer->packet.draws.resize(1);
            auto gpu=std::make_shared<WindowLayer::Payload>();
            gpu->group=reinterpret_cast<At1HalBindGroup>(std::uintptr_t(alias));
            layer->gpu=std::move(gpu);
            check(g_window_pictures.stage(layer),"held-test HUD not staged");
        }
        fake::scene_x=x;
        check(present(src,published_frame(source(frame),std::int64_t(frame-a)*period.count()),0),
            "transport marker did not reach the native owner");
        post::drain();
        check(fake::events().size()==ack_count,"lookahead minted source ACK");
    };
    // Actual field cadence paints the HUD on its own intervening tick.
    submit_source(a,0,20);
    submit_source(h,85,20);
    if (test==HeldPreparation::reserve_no_b) ++fake::scene_lifetime; // continuity cut, exact B still renders
    submit_source(b,0,48);
    // C renders at A's exact edge. First use A's original turn, then feed C
    // while A–B is still active. It must wait outside the displayed pair.
    advance(first);
    service_gpu_presentation(false); post::drain();
    fake::expect_ack(1,source(a),true);
    submit_source(c,0,60);
    const auto pair=scheduled_motion_pair();
    const auto middle=first+period;
    if (reserve) {
        const auto after=first+2*period;
        const auto offer=[&](unsigned ordinal,PresentationClock::time_point at) {
            const auto w=hp::motion_window(360,first,after,first,at,ordinal-1,middle);
            check(w.ordinal==ordinal,"reservation test did not run on the held grid");
            return ScheduledMotionSlot{a,b,w.deadline,w.expires,360,w.ordinal};
        };
        const auto original_at=[&](PresentationClock::time_point at,unsigned count,std::uint64_t frame) {
            advance(at);
            service_gpu_presentation(false); post::drain();
            fake::expect_ack(count,source(frame),true);
        };
        const bool exact=bool(pair) && pair.held_deadlines[0]==middle;
        const bool has_endpoints=test!=HeldPreparation::reserve_no_h && test!=HeldPreparation::reserve_no_b;
        check(exact==has_endpoints,"missing transport/continuity was accepted as an exact H pair");
        const bool overlay=test==HeldPreparation::reserve_h_overlay;
        const bool pressure=test==HeldPreparation::reserve_native_pressure;
        advance(middle-15900us);
        const auto early=offer(4,PresentationClock::now());
        const auto held=offer(6,PresentationClock::now());
        if (has_endpoints && !overlay && !pressure) {
            namespace engine=at1::wgpu_scene;
            engine::MotionSlot probe{&motion::output->right(),motion::completed(),a,motion::ns(pair.shown),
                motion::ns(PresentationClock::now()),motion::ns(held.deadline),motion::ns(held.expires),
                true,6,20'000'000,true};
            check(!motion::output->can_record(probe),"ordinary held lookahead crossed 12 ms");
            probe.now_ns=probe.deadline_ns-12'000'000;
            check(motion::output->can_record(probe),"ordinary held lookahead lost its 12 ms turn");
            probe.now_ns=motion::ns(PresentationClock::now());
            probe.reserved_held_source=true;
            probe.rate_hz=360;
            check(motion::output->can_record(probe),"presenter refused exact reserved H at 15.9 ms");
            probe.ordinal=5;
            check(!motion::output->can_record(probe),"unrelated ordinal widened exact H lookahead");
            probe.ordinal=6;
            probe.now_ns=motion::ns(pair.shown)-1;
            check(!motion::output->can_record(probe),"reserved H preparation ran before A was shown");
            const auto &left=motion::output->left();
            auto short_transport=motion::output->right();
            short_transport.held[0].timeline.time_ns=left.timeline.time_ns+14'000'000;
            check(engine::reserved_held_lookahead_ns(left,short_transport,probe.deadline_ns,6,360)==14'000'000,
                  "reserved H lead exceeded actual EE transport");
        }
        if (overlay) g_overlay.on=true;
        if (pressure) fake::world_pending_draws=512;
        prepare_nominal_motion(early);
        if (!has_endpoints || overlay || pressure) {
            check(!motion::early_slot.ordinal && !fake::midpoint_draws,"blocked transport started reserved motion");
            fake::world_pending_draws=0;
            original_at(pressure ? middle+hp::motion_grid(360) : middle,2,h);
            original_at(after,3,b);
            g_overlay.on=false;
        } else {
            check(motion::early_slot.ordinal==held.ordinal && fake::midpoint_draws==1 && fake::events().size()==1,
                  "one optional recording did not reserve exact H at 15.9 ms");
            {
                std::unique_lock lock(finish.mutex);
                check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return finish.entered;}),
                      "reserved H did not enter the Finish worker");
                advance(middle-1ms);
                finish.allowed=true;
                finish.cv.notify_all();
                check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return finish.wakes;}),
                      "reserved H Finish did not release the worker");
            }
            prepare_nominal_motion(held);
            advance(middle);
            if (test==HeldPreparation::reserve_h_retry) {
                fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;
                fake::missing_texture=true;
                check(present_scheduled_picture(false,false,&held)==PictureAdmission::rejected &&
                      !motion::shown && pending_original_frame()==h && fake::events().size()==1,
                      "failed H acquire retired an original or replayed the old scene");
                fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
                fake::missing_texture=false;
                original_at(middle+hp::motion_grid(360),2,h);
            } else {
                check(present_scheduled_picture(false,false,&held)==PictureAdmission::completed &&
                      motion::shown==1 && ui::presented(h,revision,owner,ui::Layer::hud),
                      "reserved H did not show the correct motion and HUD");
                fake::expect_ack(2,source(h),false);
            }
            original_at(after,3,b);
        }
        set_scheduled_presentation(false);
        finish_motion_output();
        std::puts("reserved exact H: ordinary B and exact accounting PASS");
        return;
    }
    check(pair.before==a && pair.after==b && pair.held_deadlines[0]==middle &&
          pending_original_frame()==h && motion::future_count==1,
          "future C evicted the held-world pair or H token");
    const auto window=hp::motion_window(360,first,pair.after_deadline,pair.shown,middle,5,middle);
    check(window.ordinal==6 && window.deadline==middle,"H did not own its exact middle grid turn");
    const ScheduledMotionSlot slot{a,b,window.deadline,window.expires,360,window.ordinal};
    if (test==HeldPreparation::held_source_pressure || test==HeldPreparation::held_source_room) {
        const bool room=test==HeldPreparation::held_source_room;
        const auto wait_for=[&](const unsigned &value,unsigned count) {
            std::unique_lock lock(finish.mutex);
            check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return value>=count;}),
                  "warm held wave did not report its worker handoff");
        };
        const auto offer=[&](unsigned ordinal) {
            const auto w=hp::motion_window(360,first,pair.after_deadline,pair.shown,
                                           PresentationClock::now(),ordinal-1,middle);
            check(w.ordinal==ordinal,"requested warm slot did not use the exact grid");
            return ScheduledMotionSlot{a,b,w.deadline,w.expires,360,ordinal};
        };
        const auto ready_draw=[&](const ScheduledMotionSlot &show,PresentationClock::time_point ready,
                                  unsigned wave) {
            wait_for(finish.entered,wave);
            advance(ready);
            {
                std::lock_guard lock(finish.mutex);
                finish.allowed=true;
                finish.cv.notify_all();
            }
            wait_for(finish.wakes,wave);
            prepare_nominal_motion(show);
        };
        fake::motion_record_wall_ns=4'000'000;
        const auto begin=room ? first : first+2ms;
        advance(begin);
        const auto pre_held=offer(room ? 3 : 4);
        prepare_nominal_motion(pre_held);
        check(motion::early_slot.ordinal==pre_held.ordinal,"first interior warm job was not admitted");
        ready_draw(pre_held,begin+7ms,1);
        advance(pre_held.deadline);
        check(present_scheduled_picture(false,false,&pre_held)==PictureAdmission::completed &&
              motion::shown==1 && fake::events().size()==1 && pending_original_frame()==h,
              "pre-H interior did not leave the real H token pending");
        const auto before_followup=fake::submissions;
        if (room) {
            const auto follow=offer(6);
            prepare_nominal_motion(follow);
            check(motion::early_slot.ordinal==follow.ordinal && fake::midpoint_draws==2,
                  "early work was denied despite finishing inside exact H runway");
            ready_draw(follow,middle-1ms,2);
            advance(middle);
            check(present_scheduled_picture(false,false,&follow)==PictureAdmission::completed &&
                  motion::shown==2 && ui::presented(h,revision,owner,ui::Layer::hud),
                  "the second interior did not show the exact H HUD");
        } else {
            advance(first+13ms); // H is 3.667 ms away, B 20.333 ms away.
            const auto follow=offer(9);
            prepare_nominal_motion(follow);
            check(!motion::early_slot.ordinal && fake::midpoint_draws==1 && fake::submissions==before_followup &&
                  pending_original_frame()==h && fake::events().size()==1,
                  "a post-H warm wave started with a still-pending H and insufficient H runway");
        }
        advance(pair.after_deadline);
        check(scheduled_picture_available() && pending_original_frame()==b,
              "B did not enter its ordinary surface turn after H retired");
        fake::expect_ack(2,source(h),false);
        service_gpu_presentation(false); post::drain();
        fake::expect_ack(3,source(b),true);
        check(fake::events().size()==3,"held source pressure minted or lost an ACK");
        set_scheduled_presentation(false);
        finish_motion_output();
        std::printf("held source runway: %s and exact B PASS\n",room ? "two interiors" : "declined warm follow-up");
        return;
    }
    if (test==HeldPreparation::short_runway || test==HeldPreparation::producer_pressure ||
        test==HeldPreparation::native_pressure) {
        advance(middle-(test==HeldPreparation::short_runway ? 7ms : 9ms));
        if (test==HeldPreparation::native_pressure) fake::world_pending_draws=512;
        const auto submits=fake::submissions, acquires=fake::acquisitions;
        service_midpoint_before_native(nullptr);
        check(!motion::early_slot.ordinal && !fake::midpoint_draws && fake::submissions==submits &&
              fake::acquisitions==acquires,"a mandatory constraint still recorded optional motion");
        fake::world_pending_draws=0;
        advance(middle+hp::motion_grid(360));
        service_gpu_presentation(false); post::drain();
        fake::expect_ack(2,source(h),true);
        check(ui::presented(h,revision,owner,ui::Layer::hud) && scheduled_source_deadline()==first+2*period,
              "declining early preparation lost exact H or delayed B");
        advance(first+2*period);
        service_gpu_presentation(false); post::drain();
        fake::expect_ack(3,source(b),true);
        set_scheduled_presentation(false);
        if (test==HeldPreparation::short_runway) std::puts("held prequeue: short runway preserves both originals PASS");
        else {
            finish_motion_output();
            std::puts("held pressure: source priorities and both exact originals PASS");
        }
        return;
    }
    if (prequeue) {
        const auto wait_for=[&](const unsigned &value,unsigned count=1) {
            std::unique_lock lock(finish.mutex);
            check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return value>=count;}),
                  "prequeued held slot did not reach the finish worker");
        };
        const auto submits=fake::submissions, acquires=fake::acquisitions;
        const auto source_due=scheduled_source_deadline();
        fake::motion_record_wall_ns=duration_cast<nanoseconds>(5500us).count();
        advance(middle-9ms);
        service_midpoint_before_native(nullptr);
        wait_for(finish.entered);
        check(motion::early_slot.ordinal==slot.ordinal && fake::midpoint_draws==1 && fake::submissions==submits,
              "earliest safe held slot did not begin recording on the existing CPU owner");
        const bool native_owner=test==HeldPreparation::native_owner;
        auto &native=fake::native_finish;
        if (native_owner) {
            auto &job=post::slot();
            job.enc=at1HalBeginEncoding(g_device,nullptr);
            job.trace_route="fixture-canonical-post";
            job.trace_frame=h;
            {
                std::lock_guard lock(native.mutex);
                native.encoder=job.enc;
            }
            post::go();
            std::unique_lock lock(native.mutex);
            check(native.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return native.entered;}),
                  "mandatory native owner did not enter Finish");
        }
        advance(middle-2ms); // 5.5 ms recording and 1.5 ms worker Finish
        {
            std::lock_guard lock(finish.mutex);
            finish.allowed=true;
            finish.cv.notify_all();
        }
        wait_for(finish.wakes);
        service_midpoint_before_native(nullptr);
        if (native_owner) {
            check(!post::try_idle() && fake::submissions==submits && fake::acquisitions==acquires,
                  "ready pose entered the queue ahead of the mandatory native owner");
            service_midpoint_before_native(nullptr); // duplicate observation coalesces
            {
                std::lock_guard lock(native.mutex);
                native.released=true;
                native.cv.notify_all();
            }
            wait_for(finish.wakes,2);
            check(post::try_idle() && fake::submissions==submits+1,"mandatory release did not wake the waiting render owner");
            // An idle owner observed during registration must also notify.
            post::request_idle_wake();
            wait_for(finish.wakes,3);
            service_midpoint_before_native(nullptr);
        }
        const auto expected_submits=submits+1+int(native_owner);
        check(fake::submissions==expected_submits && fake::acquisitions==acquires && fake::events().size()==1 &&
              scheduled_source_deadline()==source_due,"prepared held draw did not enter spare GPU credit before its slot");
        service_midpoint_before_native(nullptr);
        check(fake::submissions==expected_submits && fake::midpoint_draws==1,"preparation exceeded one outstanding held draw");
        service_gpu_presentation(false);
        check(fake::acquisitions==acquires && fake::events().size()==1,"prepared held draw appeared early");
    } else {
        advance(middle-1ms);
        check(present_scheduled_picture(false,false,&slot)==PictureAdmission::deferred,"H pose did not record");
    }
    advance(middle);
    check(present_scheduled_picture(false,false,&slot)==PictureAdmission::completed,"H did not display its pose");
    fake::expect_ack(2,source(h),false);
    check(ui::presented(h,revision,owner,ui::Layer::hud) &&
          fake::encoded_draws.size()==2 && fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(85) &&
          pending_original_frame()==b && scheduled_source_deadline()==first+2*period,
          "composite misidentified the HUD or moved B's original turn");
    advance(first+2*period);
    service_gpu_presentation(false); post::drain();
    fake::expect_ack(3,source(b),true);
    const auto next=scheduled_motion_pair();
    check(next.before==b && next.after==c,"original B did not open the staged B–C pair");
    set_scheduled_presentation(false);
    if (prequeue) {
        finish_motion_output();
        if (test==HeldPreparation::native_owner)
            std::puts("held prequeue: native owner releases before exact ready wake and submit PASS");
        else std::puts("held prequeue: long record, early spare submit and exact composite PASS");
    }
    std::puts("held transport: exact HUD, ordered original ACKs and future-pair isolation PASS");
}

void verify_held_chain(const ps2::renderer::gpu::DisplaySource &src,unsigned hz,bool broken,bool prequeue) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    namespace ui=at1::window_ui;
    constexpr std::uint64_t a=3001,b=a+3,revision=9,owner=7;
    constexpr auto period=16'666'667ns;
    const auto first=PresentationClock::time_point(20s),origin=first-3*period;
    const auto advance=[](PresentationClock::time_point t) {
        const auto value=duration_cast<nanoseconds>(t.time_since_epoch()).count();
        check(value>=fake::time_ns.load(),"held chain rewound the host clock");fake::time_ns=value;
    };
    const auto source=[](std::uint64_t frame){return ps2::native_pointer_source(7,frame);};
    fake::slow_fixture=true;fake::held_transport=a+1;fake::held_transport_last=a+2;
    auto &finish=fake::optional_finish;
    g_shader_backend=prequeue ? "dx12" : "vulkan";
    if(prequeue)finish.render_owner=std::this_thread::get_id();
    hp::set_interpolation_hz(hz);hp::source_edge.configure_motion(hz,3);hp::boundary.configure(0);
    ui::publish_display({1280,720,1280,720,revision});
    set_scheduled_presentation(true,prequeue ? +[] {
        auto &gate=fake::optional_finish;std::lock_guard lock(gate.mutex);
        ++gate.wakes;gate.cv.notify_all();
    } : nullptr);
    set_scheduled_surface_visible(true);
    g_window_pipeline=reinterpret_cast<At1HalRenderPipeline>(82);g_live_submissions.bind_queue();
    for(std::uint64_t frame=a;frame<=b;++frame) {
        const auto natural=origin+period*(frame-a);advance(natural);
        hp::source_edge.time_motion_source(hp::source_edge.motion_epoch(),frame,natural,period,hp::Clock::now());
        if(frame>a && frame<b) {
            auto layer=std::make_shared<WindowLayer>();
            layer->packet.space=ui::space();layer->packet.frame=frame;layer->packet.owner_epoch=owner;
            layer->packet.layer=ui::Layer::hud;layer->packet.draws.resize(1);
            auto payload=std::make_shared<WindowLayer::Payload>();
            payload->group=reinterpret_cast<At1HalBindGroup>(std::uintptr_t(84+frame-a));
            layer->gpu=std::move(payload);check(g_window_pictures.stage(layer),"held chain HUD not staged");
        }
        fake::scene_x=frame==b ? 48 : 20;
        check(present(src,published_frame(source(frame),std::int64_t(frame-a)*period.count()),0),"held chain source not sealed");
        post::drain();
        if(broken && frame==a+2) {
            if(g_picture.frame==frame)g_picture.held_world_of=0;
            for(auto &retained:g_delayed_sources)
                if(retained.picture.frame==frame)retained.picture.held_world_of=0;
            check(find_retained_source(frame) && !find_retained_source(frame)->held_world_of,
                  "unconfirmed-chain control did not remove the actual receipt");
        }
        check(fake::events().empty(),"held chain lookahead acknowledged a source");
    }
    service_gpu_presentation(false);post::drain();fake::expect_ack(1,source(a),true);
    const auto pair=scheduled_motion_pair();
    if(broken) {
        check(!pair,"an unconfirmed intermediate tick formed a moving pair");
        for(std::uint64_t frame=a+1;frame<=b;++frame) {
            advance(first+period*(frame-a));service_gpu_presentation(false);post::drain();
            fake::expect_ack(unsigned(frame-a+1),source(frame),true);
        }
    } else {
        check(pair.before==a && pair.after==b && pair.held_deadlines[0]==first+period &&
              pair.held_deadlines[1]==first+2*period,"two confirmed ticks lost the bounded pair");
        unsigned consumed=0;
        for(unsigned held=1;held<=2;++held) {
            hp::MotionWindow window;
            do {
                window=hp::motion_window(hz,first,pair.after_deadline,pair.shown,PresentationClock::now(),consumed,pair.held_deadlines);
                check(window.ordinal!=0,"held chain has no live HUD turn");consumed=window.ordinal;
            } while(window.deadline<first+period*held);
            const ScheduledMotionSlot slot{a,b,window.deadline,window.expires,hz,window.ordinal};
            advance(window.deadline-(prequeue ? 10ms : 1ms));
            if(prequeue) {
                prepare_nominal_motion(slot);
                check(motion::early_slot.ordinal==slot.ordinal,"non-360 held turn was not prepared");
                std::unique_lock lock(finish.mutex);
                check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return finish.entered>=held;}),"held chain finish did not start");
                finish.allowed=true;finish.cv.notify_all();
                check(finish.cv.wait_until(lock,system_clock::now()+seconds(2),[&]{return finish.wakes>=held;}),"held chain finish did not publish");
                lock.unlock();prepare_nominal_motion(slot);
            } else check(present_scheduled_picture(false,false,&slot)==PictureAdmission::deferred,"held chain pose did not record");
            advance(window.deadline);
            check(present_scheduled_picture(false,false,&slot)==PictureAdmission::completed,"held chain pose did not present");
            fake::expect_ack(held+1,source(a+held),false);
            check(ui::presented(a+held,revision,owner,ui::Layer::hud) && pending_original_frame()==a+held+1,
                  "held HUD receipt skipped, rewound or acknowledged the wrong tick");
        }
        advance(pair.after_deadline);service_gpu_presentation(false);post::drain();
        fake::expect_ack(4,source(b),true);
    }
    set_scheduled_presentation(false);finish_motion_output();
    std::printf("held chain hz=%u broken=%u prequeue=%u: ordered HUDs, exact B and bounded horizon PASS\n",hz,unsigned(broken),unsigned(prequeue));
}

void verify_runtime_motion(const ps2::renderer::gpu::DisplaySource &src, std::string_view scenario) {
    using namespace std::chrono;
    using namespace ps2::renderer::gpu;
    using fake::check;
    namespace hp=host_presentation;
    auto &edge=hp::source_edge;
    fake::slow_fixture=true;
    g_shader_backend="vulkan";
    const bool scheduled_rate=scenario.starts_with("hz");
    const bool phase_offset=scenario=="hz360-phase-offset";
    const bool vulkan_fifo=scenario=="hz240-vulkan-fifo";
    const bool cross_source=scenario=="acquire-cross-source";
    const bool cross_capped=scenario=="acquire-cross-capped";
    const auto hz=scheduled_rate ? std::atoi(scenario.data()+2) : 240;
    hp::set_interpolation_hz(hz);
    at1::window_ui::publish_display({1280,720,1280,720,1});
    static std::atomic<unsigned> acquire_wakes{};
    if (vulkan_fifo) {
        g_present_mode=At1HalPresentMode_Fifo;
        g_surface_target.kind=SurfaceTarget::Win32;
    }
    set_scheduled_presentation(true,vulkan_fifo ? +[] { ++acquire_wakes; } : nullptr);
    set_scheduled_surface_visible(true);
    hp::boundary.configure(hz);
    edge.configure_motion(hp::boundary.effective_motion_rate(hz));
    g_live_submissions.bind_queue();
    const auto time=[](nanoseconds t) { return PresentationClock::time_point(t); };
    const auto advance=[&](PresentationClock::time_point t) {
        const auto value=duration_cast<nanoseconds>(t.time_since_epoch()).count();
        check(value>=fake::time_ns.load(),"runtime fixture rewound monotonic time");
        fake::time_ns=value;
    };
    constexpr std::uint64_t left_frame=1001, right_frame=1002;
    const auto origin=time(10s), first=origin+3ms;
    const auto grid=hp::motion_grid(hz);
    const auto scheduled_interval = hz==360 ? 16'666'667ns : 16'700us;
    const auto last=first+(scheduled_rate ? scheduled_interval : grid*4);
    constexpr std::int64_t ee_a=923'814'650, ee_span=16'000'000;
    const unsigned right_epoch=scenario=="epoch-cut" ? 8 : 7;
    const auto submit=[&](std::uint64_t frame,PresentationClock::time_point produced,
                          PresentationClock::time_point deadline,unsigned x,unsigned epoch,std::int64_t authored_ns) {
        advance(produced);
        fake::latest_ee_frame=frame; fake::scene_x=x;
        edge.defer(frame);
        edge.time_motion_source(edge.motion_epoch(),frame,deadline-16ms,16ms);
        const auto ack_count=fake::events().size();
        check(present(src,published_frame(ps2::native_pointer_source(epoch,frame),authored_ns),0),"native source was not ingested");
        post::drain();
        check(fake::events().size()==ack_count && !edge.eligible(frame),"source encoding minted an ACK or EE credit");
        check(edge.release(frame),"source present consumed simulation ownership");
    };
    submit(left_frame,origin,first,20,7,ee_a);
    service_gpu_presentation(false,nullptr,true); post::drain();
    advance(first+(phase_offset ? 400us : 0us)); service_gpu_presentation(false,nullptr,true); post::drain();
    fake::expect_ack(1,ps2::native_pointer_source(7,left_frame),true);
    if (scenario=="source-fence") fake::queue_empty=false;
    if (scenario=="cut") ++fake::scene_lifetime;
    if (cross_source || cross_capped) fake::scene_group=82;
    submit(right_frame,first+1ms,last,52,right_epoch,ee_a+ee_span);
    auto successor_geometry=std::make_shared<desktop_input::PresentedGeometry>();
    successor_geometry->identity={right_frame,right_epoch,1,right_frame,3};
    if (cross_source || cross_capped) g_picture.pointer_geometry=successor_geometry;
    const auto pair=scheduled_motion_pair();
    const auto pending=ps2::native_pointer_source(right_epoch,right_frame);
    const auto source_fence=g_live_submissions.seal_index;
    check(g_pending_present_source==pending,"native successor lost its pending source receipt");
    ScheduledMotionSlot request{};
    request.before=left_frame; request.after=right_frame; request.hz=240; request.ordinal=1;
    request.deadline=first+grid; request.expires=first+grid*2;
    const auto attempt=[&] { return present_scheduled_picture(false,false,&request); };
    const auto untouched=[&] {
        check(fake::events().size()==1 && g_pending_present_source==pending,
              "optional motion consumed or fabricated a source ACK");
        check(scheduled_source_deadline()==last,"optional motion changed the source deadline");
    };
    if (scenario=="cut" || scenario=="epoch-cut") {
        check(!pair,"object lifetime or simulation epoch cut admitted an interpolation pair");
        check(attempt()==PictureAdmission::no_work && !fake::midpoint_draws,"cut generated an interior pose");
    } else if (scheduled_rate) {
        // Exercise the real window owner, lead, GPU receipt and surface admission.
        const auto shown=fake::presents;
        const unsigned count=hz==360 ? 5 : 1;
        for (unsigned i=1;i<=count;++i) {
            const auto offset=hp::motion_grid(hz,i);
            const auto due=first+offset;
            advance(due-hp::motion_record_lead);
            service_gpu_presentation(false); post::drain();
            check(fake::midpoint_draws==i && fake::presents==shown+int(i)-1,"scheduled lead did not record without presenting");
            // Positive cap phase skew does not waste a prefinished draw.
            // Poll jitter must still use this exact scheduled visual sample.
            advance(std::max(due+100ns,hp::boundary.deadline()));
            service_gpu_presentation(false); post::drain();
            check(fake::presents==shown+int(i) && motion::shown==i,"scheduled rate did not display its unique interior");
            const auto sample=fake::sampled_times.back();
            const auto expected=std::llround(double(ee_span)*duration<double>(offset)/duration<double>(last-first));
            check(sample.span_ns==ee_span && sample.offset_ns==expected,"scheduled sampling used transport rather than authored time");
            untouched();
        }
    } else {
        check(pair && pair.before==left_frame && pair.after==right_frame &&
              pair.midpoint==PresentationClock::time_point{} && pair.after_deadline==last,
              "fixture did not retain two exact nominal endpoints");
        if (scenario=="expired") {
            const auto acquires=fake::acquisitions, submissions=fake::submissions;
            advance(request.expires);
            check(attempt()==PictureAdmission::no_work,"expired slot entered the GPU queue");
            check(fake::acquisitions==acquires && fake::submissions==submissions && !fake::midpoint_draws,
                  "expired slot acquired or encoded work");
        } else {
            advance(request.deadline-1ms);
            const auto initial_acquires=fake::acquisitions;
            if (scenario=="source-fence") {
                const auto submitted=fake::submissions;
                check(attempt()==PictureAdmission::deferred,"unfinished source admitted an interior pose");
                check(fake::submissions==submitted && !fake::midpoint_draws && fake::acquisitions==initial_acquires,
                      "source fence was replaced by CPU handoff completion");
                fake::poll_completed_index=source_fence;
            }
            if (scenario=="draw-fence" || scenario=="completion-poll" || cross_source) fake::queue_empty=false;
            check(attempt()==PictureAdmission::deferred && fake::midpoint_draws==1,
                  "native pose was not recorded before its visual deadline");
            check(fake::acquisitions==initial_acquires,"motion recording acquired a drawable before its deadline");
            const auto draw_fence=g_live_submissions.last;
            advance(request.deadline);
            if (scenario=="source-fence") fake::poll_completed_index=draw_fence;
            if (scenario=="draw-fence" || cross_source) {
                fake::complete_work(source_fence);
                check(g_live_submissions.last==draw_fence && draw_fence>source_fence,
                      "fixture did not retain the exact unfinished motion draw");
            }
            if (scenario=="reset") {
                const auto shown=fake::presents;
                reset_presentation();
                fake::expect_ack(2,pending,false);
                check(!scheduled_motion_pair() && attempt()==PictureAdmission::no_work,
                      "reset accepted a stale scene pair or bank");
                check(fake::presents==shown && fake::acquisitions==initial_acquires,
                      "reset displayed an abandoned motion bank");
                finish_motion_output();
                std::printf("native runtime motion %.*s: PASS\n",int(scenario.size()),scenario.data());
                return;
            }
            if (scenario=="acquire-failure") fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;
            if (scenario=="acquire-expiry") fake::after_acquire=[&] { advance(request.expires); };
            if (cross_source || cross_capped) fake::after_acquire=[&] {
                if (cross_capped) {
                    advance(last-1ms);
                    check(hp::boundary.begin(last-1ms) && hp::boundary.deadline()>last,
                          "fixture did not leave the original gated by the display cap");
                }
                advance(last);
            };
            if (scenario=="acquire-resize") fake::after_acquire=[] {
                at1::window_ui::publish_display({1280,720,1280,720,2});
            };
            const auto shown=fake::presents;
            const auto unique=motion::shown;
            const auto original_group=motion::left.binding();
            const auto acquisitions=fake::acquisitions, submissions=fake::submissions;
            const auto texture_releases=fake::texture_releases, view_releases=fake::view_releases;
            const auto configurations=fake::surface_configures;
            const auto waits=fake::waited.size();
            if (scenario=="completion-poll") {
                // The recorded pose is complete, but its new presentation
                // reader will be delivered only by the post-release poll.
                // Returning false from the poll must still collect that
                // exact callback instead of waiting for a whole empty queue.
                fake::complete_work(draw_fence);
                g_live_submissions.collect();
                fake::poll_completed_index=At1HalSubmissionIndex(fake::submissions+1);
                fake::trace_present_completion=true;
            }
            const auto result=attempt();
            if (cross_source) post::drain();
            if (scenario=="draw-fence" || cross_source) {
                check(g_live_submissions.completed==source_fence && g_live_submissions.last>draw_fence,
                      "same-queue blit did not follow the exact draw without pretending completion");
                fake::complete_work(g_live_submissions.last);
                g_live_submissions.collect();
            }
            if (scenario=="completion-poll") {
                fake::trace_present_completion=false;
                check(fake::present_completion_steps==std::vector<std::string_view>{"present","release","poll"},
                      "optional present did not poll after releasing its acquired image");
                check(!g_live_submissions.size && g_live_submissions.completed==g_live_submissions.last &&
                      !fake::poll_completed_index,
                      "optional present left its exact completed GPU reader outstanding");
            }
            if (scenario=="acquire-failure") {
                check(result==PictureAdmission::rejected && fake::presents==shown && motion::shown==unique,
                      "failed acquire became a successful motion present");
                fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
            } else if (cross_source) {
                check(result==PictureAdmission::pending || result==PictureAdmission::completed,
                      "due successor did not accept the acquired drawable");
                fake::expect_ack(2,pending,true);
                check(fake::events().back().geometry==successor_geometry,
                      "forwarded drawable did not carry the original pointer receipt");
                check(fake::acquisitions==acquisitions+1 && fake::submissions==submissions+1 &&
                      fake::presents==shown+1 && fake::texture_releases==texture_releases+1 &&
                      fake::view_releases==view_releases+1 && !fake::outstanding_image &&
                      fake::surface_configures==configurations && fake::waited.size()==waits &&
                      motion::shown==unique,
                      "forwarded drawable repeated work, lost ownership or counted motion");
                check(original_group!=g_scene_texture.group && fake::encoded_draws.size()==1 &&
                      fake::encoded_draws.front().group==g_scene_texture.group,
                      "due successor did not sample its native picture");
            } else if (scenario=="acquire-expiry" || scenario=="acquire-resize" || cross_capped) {
                check(result==PictureAdmission::completed && fake::presents==shown+1 && motion::shown==unique,
                      "invalidated drawable was abandoned or counted as motion");
                check(fake::encoded_draws.size()==1 && fake::encoded_draws.front().group==original_group,
                      "acquire invalidation displayed stale motion or the pending successor");
            } else {
                check(result==PictureAdmission::completed && fake::presents==shown+1 && motion::shown==unique+1,
                      "completed native motion did not produce one unique present");
                check(fake::sampled_alphas==std::vector<double>{0.25},"first 240 Hz slot has the wrong render time");
                const auto count=fake::presents;
                check(attempt()!=PictureAdmission::completed && fake::presents==count,
                      "one optional slot presented more than once");
                if (scenario=="slots") {
                    for (unsigned ordinal:{2u,3u}) {
                        request.ordinal=ordinal;
                        request.deadline=first+grid*ordinal; request.expires=first+grid*(ordinal+1);
                        advance(request.deadline-1ms);
                        check(attempt()==PictureAdmission::deferred,"later 240 Hz pose did not record");
                        advance(request.deadline);
                        check(attempt()==PictureAdmission::completed,"later 240 Hz pose did not present");
                        untouched();
                    }
                    check(fake::sampled_alphas==std::vector<double>({0.25,0.5,0.75}) && motion::shown==unique+3,
                          "240 Hz output repeated endpoints instead of three native interior samples");
                }
            }
        }
    }
    if (!cross_source && !cross_capped) untouched();
    fake::queue_empty=true;
    // Restore the display descriptor after testing an acquired image's stale epoch.
    if (scenario=="acquire-resize") at1::window_ui::publish_display({1280,720,1280,720,1});
    const auto acquisitions=fake::acquisitions, shows=fake::presents;
    advance(last); service_gpu_presentation(false,nullptr,true); post::drain();
    if (cross_source)
        check(fake::acquisitions==acquisitions && fake::presents==shows,
              "native service presented the forwarded successor twice");
    if (phase_offset || cross_capped) {
        check(fake::events().size()==1 && hp::boundary.deadline()>last,"source bypassed the live cap");
        advance(hp::boundary.deadline());
        service_gpu_presentation(false,nullptr,true); post::drain();
    }
    fake::expect_ack(2,pending,true);
    check(!g_pending_present_source && !fake::outstanding_image,"canonical source or drawable remained owned");
    if (vulkan_fifo) {
        check(acquire_wakes==0 && fake::presents==3 && fake::acquisitions==3 && motion::shown==1,
              "motion endpoints and the interior lost their surface turns");
        const auto untracked_frame=right_frame+1;
        fake::no_motion_source=untracked_frame;
        const auto next=last+scheduled_interval;
        submit(untracked_frame,last+1ms,next,60,right_epoch,ee_a+2*ee_span);
        advance(next);
        check(present_scheduled_picture(false,false)==PictureAdmission::pending,
              "source without a motion certificate did not use independent acquire");
        const auto until=std::chrono::high_resolution_clock::now()+3s;
        while ((!acquire_wakes.load() || !scheduled_picture_available()) &&
               std::chrono::high_resolution_clock::now()<until) std::this_thread::yield();
        check(acquire_wakes==1 && present_scheduled_picture(false,false)==PictureAdmission::completed,
              "independent acquire did not release its own source turn");
        fake::expect_ack(3,ps2::native_pointer_source(right_epoch,untracked_frame),true);
        check(fake::presents==4 && fake::acquisitions==4 && fake::texture_releases==4 && !fake::outstanding_image,
              "independent acquire consumed an extra drawable");
        set_scheduled_presentation(false);
    }
    finish_motion_output();
    std::printf("native runtime motion %.*s: PASS\n",int(scenario.size()),scenario.data());
}
