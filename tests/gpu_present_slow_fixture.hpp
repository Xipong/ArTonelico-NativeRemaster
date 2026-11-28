// Included after the fake C ABI. GPU Present, indexed handoff, render-only
// pacing and MotionPresenter are production code; scene raster and drawable
// come from controlled APIs here (the WGPU renderer has separate pixel tests).
#include <map>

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
ScenePlayback::ScenePlayback(WGPUDevice device,std::int64_t delay) : device_(device),delay_ns_(delay) {}
ScenePlayback::~ScenePlayback() = default;
void ScenePlayback::reset() noexcept {}
ScenePlayback::SourceTicket ScenePlayback::publish_authored(const EffectRenderer &,const AuthoredPose &,
    const effect_author::Group &,EffectTarget,hse_source::Opacity,bool) { std::abort(); }
bool ScenePlayback::record_authored_sample(const EffectRenderer &,WGPUCommandEncoder,PoseTarget,EffectTarget,
    scene_motion::Sample) const { std::abort(); }
}
namespace ps2::gs::gpu::hw {
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept {
    static ::at1::wgpu_scene::EffectRenderer renderer;
    return renderer;
}
}

namespace fake {
using namespace ps2::gs::gpu;
namespace scene=at1::wgpu_scene;
std::map<WGPUTexture,WGPUTextureDescriptor> textures;
std::uintptr_t next_texture=100;
bool slow_fixture=false;
unsigned scene_x=0,scene_lifetime=1,midpoint_draws=0,scene_work=500;
std::optional<double> last_midpoint;
class Quad final : public scene::MotionReplay {
public:
    Quad(unsigned x,unsigned lifetime):x_(x),lifetime_(lifetime),work_(scene_work) {}
    std::size_t work_units() const noexcept override { return work_; }
    bool moves_to(const MotionReplay &right) const noexcept override {
        const auto *r=dynamic_cast<const Quad *>(&right);
        return r && lifetime_==r->lifetime_ && x_!=r->x_;
    }
    bool record_to(const MotionReplay &right,at1::scene_motion::Sample sample,
                   WGPUCommandEncoder encoder,const scene::HeldSceneTarget &) const override {
        check(moves_to(right) && sample.alpha()==0.5,"stationary, cut or nonmidpoint pose reached encoding");
        auto &finish=optional_finish;
        if (finish.render_owner!=std::thread::id{}) {
            std::lock_guard lock(finish.mutex);
            check(!finish.encoder || finish.released==finish.entered,"new optional work replaced an outstanding finish");
            finish.encoder=encoder;
            finish.allowed=false;
        }
        ++midpoint_draws;
        last_midpoint=std::lerp(double(x_),double(static_cast<const Quad &>(right).x_),sample.alpha());
        return true;
    }
private:
    unsigned x_,lifetime_,work_;
};
std::optional<hw::SceneMotionFrame> scene_seal;
bool stage_scene(std::uint64_t source) {
    if (!slow_fixture) return false;
    auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size={127,73,1}; desc.dimension=WGPUTextureDimension_2D;
    desc.mipLevelCount=desc.sampleCount=1;
    desc.usage=WGPUTextureUsage_RenderAttachment;
    desc.format=scene::Painter::color_format;
    const auto color=wgpuDeviceCreateTexture(g_device,&desc);
    desc.format=scene::Painter::depth_format;
    const auto depth=wgpuDeviceCreateTexture(g_device,&desc);
    const auto layout=ps2::gs::authored_scene::layout.load();
    const auto target=scene::HeldSceneTarget::retain({layout,127,73},source,color,depth,999);
    check(bool(target),"could not seal exact color and depth");
    scene_seal=hw::SceneMotionFrame{source,layout,scene_lifetime,target,{},{},std::make_shared<Quad>(scene_x,scene_lifetime)};
    retire_scene_texture();
    g_scene_texture.texture.color=color;
    g_scene_texture.texture.motion_candidate=source;
    g_scene_texture.group=reinterpret_cast<WGPUBindGroup>(81);
    g_picture.texture_scene=true;
    return true;
}
hw::SceneMotionFrame take_scene(std::uint64_t source,std::uint64_t layout) {
    check(scene_seal && scene_seal->picture==source && scene_seal->layout==layout,"wrong scene consumed at submit");
    return *std::exchange(scene_seal,std::nullopt);
}
} // namespace fake

extern "C" {
void wgpuTextureAddRef(WGPUTexture) {}
WGPUTexture wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *desc) {
    auto tex=reinterpret_cast<WGPUTexture>(++fake::next_texture);
    fake::textures.emplace(tex,*desc);
    return tex;
}
bool scene_texture_fixture(WGPUTexture t) { return fake::textures.contains(t); }
std::uint32_t wgpuTextureGetWidth(WGPUTexture t) { return fake::textures.at(t).size.width; }
std::uint32_t wgpuTextureGetHeight(WGPUTexture t) { return fake::textures.at(t).size.height; }
std::uint32_t wgpuTextureGetDepthOrArrayLayers(WGPUTexture t) { return fake::textures.at(t).size.depthOrArrayLayers; }
std::uint32_t wgpuTextureGetMipLevelCount(WGPUTexture t) { return fake::textures.at(t).mipLevelCount; }
std::uint32_t wgpuTextureGetSampleCount(WGPUTexture t) { return fake::textures.at(t).sampleCount; }
WGPUTextureDimension wgpuTextureGetDimension(WGPUTexture t) { return fake::textures.at(t).dimension; }
WGPUTextureFormat wgpuTextureGetFormat(WGPUTexture t) { return fake::textures.at(t).format; }
WGPUTextureUsage wgpuTextureGetUsage(WGPUTexture t) { return fake::textures.at(t).usage; }
}

bool g_scheduled_gpu=true, g_menu_redraw=false, g_window=true;
constexpr unsigned SDL_WINDOW_MINIMIZED=1, SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool) { return 0; }
namespace ps2 { std::uint32_t picture_frame() { return std::uint32_t(fake::latest_ee_frame); } }
#include "gpu_present_window.hpp"

void verify_slow_schedule(const ps2::gs::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::gs::gpu;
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
    auto submit=[&](nanoseconds stamp,unsigned x,nanoseconds lead=-4ms) {
        advance(stamp);
        fake::latest_ee_frame=++token;
        fake::scene_x=x;
        edge.defer(token);
        edge.time_motion_source(edge.motion_epoch(),token,time(stamp+lead-16ms),16ms);
        const auto count=fake::events().size();
        check(present(src,ps2::native_pointer_source(7,token),0),"source production unhandled");
        post::drain();
        check(g_live_submissions.seal_frame==token && g_live_submissions.seal_produced==time(stamp),"wrong timed indexed seal");
        check(!edge.eligible(token) && fake::events().size()==count,"source handoff consumed a display/pointer ACK");
        check(edge.release(token),"presentation touched the EE gate");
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
    auto count=submit(stamp,30,3ms);
    pump(stamp,true); // capture exact A endpoint before its natural deadline
    pump(stamp+3ms,true);ack(count+1,token);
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
    set_scheduled_presentation(false);
    motion::output.reset();
    std::puts("40/60/80 ms: no late midpoint hold; source ACK, recovery and cut PASS");
}

void verify_optional_finish(const ps2::gs::gpu::DisplaySource &src) {
    using namespace std::chrono;
    using namespace ps2::gs::gpu;
    using fake::check;
    namespace hp=host_presentation;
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
        check(present(src,ps2::native_pointer_source(7,token),0),"source production unhandled");
        post::drain();
        check(edge.release(token),"optional finish affected the EE gate");
    };
    const auto pump=[&](TestClock::time_point stamp) { set_time(stamp); service_gpu_presentation(false,nullptr,true); post::drain(); };
    const auto ack=[&](unsigned count) { fake::expect_ack(count,ps2::native_pointer_source(7,token),true); };
    const auto wait_count=[&](const unsigned &count,unsigned want,const char *why) {
        std::unique_lock lock(gate.mutex);
        check(gate.cv.wait_for(lock,seconds(2),[&] { return count>=want; }),why);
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

    submit(origin+160ms,50,20ms);
    service_midpoint_before_native(nullptr);
    wait_count(gate.entered,3,"reset control did not reach the controlled API");
    set_scheduled_presentation(false);
    fake::expect_ack(5,ps2::native_pointer_source(7,token),false);
    permit_finish();
    wait_count(gate.released,3,"a reset left optional work unretired");
    check(gate.queued==1,"a canceled renderer generation submitted optional work");
    std::puts("DX12 optional finish: late disposal, canonical progress, exact in-window queue and ACK PASS");
}
