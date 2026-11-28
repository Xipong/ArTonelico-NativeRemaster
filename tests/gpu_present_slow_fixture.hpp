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
    auto submit=[&](nanoseconds stamp,unsigned x,nanoseconds natural_lead=-4ms) {
        advance(stamp);
        fake::latest_ee_frame=++token;
        fake::scene_x=x;
        edge.defer(token);
        constexpr auto nominal=16'666'667ns;
        edge.time_motion_source(edge.motion_epoch(),token,time(stamp+natural_lead-nominal),nominal);
        const auto count=fake::events().size();
        check(present(src,ps2::native_pointer_source(7,token),0),"source production unhandled");
        post::drain();
        check(g_live_submissions.seal_frame==token && g_live_submissions.seal_produced==time(stamp),"wrong timed indexed seal");
        check(!edge.eligible(token) && fake::events().size()==count,"source handoff consumed a display/pointer ACK");
        check(edge.release(token),"adaptive delay touched the EE gate");
        return count;
    };
    auto ack=[&](std::size_t count,std::uint64_t f) {
        if (fake::events().size()!=count)
            std::fprintf(stderr,"source %llu at %lld: ACK count %zu != %zu\n",(unsigned long long)f,
                         (long long)fake::time_ns.load(),fake::events().size(),count);
        fake::expect_ack(count,ps2::native_pointer_source(7,f),true);
    };
    auto reset=[&](int cap_hz=60) {
        set_scheduled_presentation(false);
        set_scheduled_presentation(true);
        set_scheduled_surface_visible(true);
        edge.configure_motion(0);
        cap.configure(0);
        cap.configure(cap_hz);
        edge.configure_motion(cap.effective_motion_rate(240));
        ++origin;
    };
    // First viable pair, freshly retained endpoint textures and a deliberately
    // late A ACK. There is no earlier adaptive pair to prime B. Simulate a
    // continuously ready native job and a draw fence still pending at due.
    // The same-queue blit may enqueue after the exact draw without claiming
    // CPU completion. No SDL event feeds the turn.
    for (const auto gap:{16500us,20000us,24000us,28000us,40000us,60000us,80000us}) {
        const auto hz=gap<32ms ? 240 : 60;
        reset(hz);
        auto stamp=duration_cast<nanoseconds>(origin);
        const auto drew=fake::midpoint_draws;
        auto count=submit(stamp,30);
        const auto left=token;
        pump(stamp+2ms,true);ack(count+1,left);
        check(!scheduled_motion_pair(),"first source was used as its own predecessor");
        stamp+=gap;
        count=submit(stamp,50);
        const auto right=token;
        const auto receipt=stamp+(gap<=20ms ? 17ms : gap<=28ms ? 20ms : 0ms);
        advance(receipt);
        const auto pair=scheduled_motion_pair();
        check(pair.before==left && pair.after==right && pair.midpoint>time(stamp) &&
              pair.shown==time(stamp-gap+2ms),"first shown+held moving pair did not arm");
        check(edge.motion_deadline(right)==time(stamp-4ms),"midpoint rewrote the canonical source edge");
        const auto submits=fake::submissions,presents=fake::presents;
        const auto waits=fake::waited.size();
        const auto tick=[&](TestClock::time_point t) {
            advance(duration_cast<nanoseconds>(t.time_since_epoch()));
            const auto owns=service_midpoint_before_native(nullptr);
            post::drain();
            return owns;
        };
        check(tick(time(receipt)),"early recording did not claim a bounded host turn");
        check(fake::submissions==submits+1 && fake::midpoint_draws==drew+1 && fake::last_midpoint==40.0 &&
              fake::events().size()==count,"midpoint preparation did not submit exactly one unshown indexed replay");
        fake::queue_empty=false;
        const auto completed=g_live_submissions.completed;
        check(!tick(pair.midpoint) && fake::presents==presents+1 && fake::submissions==submits+2 &&
              fake::events().size()==count && fake::waited.size()==waits && g_live_submissions.completed==completed &&
              g_live_submissions.size==2,"exact pending draw and ordered blit did not preserve fence or original-ACK ownership");
        fake::queue_empty=true;
        check(!tick(pair.midpoint+1500us) && fake::presents==presents+1,"pair replayed a visible midpoint");
        pump(duration_cast<nanoseconds>(pair.after_deadline.time_since_epoch()),true);ack(count+1,right);
        ++fake::scene_lifetime;
        stamp=duration_cast<nanoseconds>(pair.after_deadline.time_since_epoch())+15ms;
        const auto cut=submit(stamp,80);pump(stamp+25ms,true);ack(cut+1,token);
        check(!motion::midpoint.plan && fake::midpoint_draws==drew+1,"cut fabricated motion");
    }
    // Do not wait through a GPU stall. At expiry release B without presenting
    // (or claiming) the missed indexed draw, even if it completes afterwards.
    reset(240);
    auto t=duration_cast<nanoseconds>(origin);
    auto motion_count=submit(t,10);pump(t,true);ack(motion_count+1,token);
    t+=24ms;
    motion_count=submit(t,20);
    const auto late=scheduled_motion_pair();
    check(late.midpoint!=TestClock::time_point{} && service_midpoint_before_native(nullptr),"stall fixture did not submit");
    const auto shown_before=fake::presents;
    fake::queue_empty=false;
    advance(duration_cast<nanoseconds>(late.midpoint_expires.time_since_epoch()));
    check(!service_midpoint_before_native(nullptr) && fake::presents==shown_before,
          "an expired fence still owned a native or surface turn");
    fake::queue_empty=true;
    pump(duration_cast<nanoseconds>(late.midpoint_expires.time_since_epoch()),true);ack(motion_count+1,token);
    check(fake::presents==shown_before+1,"missed midpoint hid the canonical successor");
    const auto stall=submit(t+150ms,30);pump(t+150ms,true);ack(stall+1,token);
    check(!motion::midpoint.plan,"long source stall stretched an adjacent pair");

    // The same 16.5 ms production and 17 ms publication lag above cannot
    // finance an extra frame when the output grid is also 60 Hz.
    reset(60);
    auto saturated=duration_cast<nanoseconds>(origin);
    auto canonical=submit(saturated,10);pump(saturated,true);ack(canonical+1,token);
    saturated+=16500us;
    canonical=submit(saturated,50);
    const auto saturated_submissions=fake::submissions;
    advance(saturated+17ms);
    check(!pending_midpoint_turn() && !motion::midpoint.plan,"16.5 ms source manufactured a 60 Hz midpoint");
    pump(saturated+17ms,true);ack(canonical+1,token);
    check(fake::submissions==saturated_submissions+1,"60 Hz saturation spent an optional submission");
    struct Unextended { int hz; nanoseconds gap,lead; bool moves; };
    for (const auto [hz,gap,lead,moves]:{Unextended{240,16'666'667ns,12ms,true},
          Unextended{240,20ms,12ms,true}, Unextended{240,24ms,-2ms,false},
          Unextended{60,16'666'667ns,-2ms,true}}) {
        reset(hz);
        const auto drew=fake::midpoint_draws;
        auto stamp=duration_cast<nanoseconds>(origin);
        for (unsigned i=0;i<4;++i) {
            const auto count=submit(stamp,moves ? 10+10*i : 10,lead);
            if (lead>0ms) {
                pump(stamp,true); // observe the exact receipt while the natural window is still open
                check(!motion::midpoint.plan && fake::events().size()==count,"on-time source changed its planned deadline");
            }
            pump(stamp+std::max(lead,0ns),true);ack(count+1,token);
            check(!motion::midpoint.plan,"delay added to on-time, stationary or capped originals");
            stamp+=gap;
        }
        check(fake::midpoint_draws==drew,"unfunded optional shader work");
    }
    // A genuinely paired, early right source with a nominal slot but no
    // second 60 Hz cap turn: repeated polls must not encode or inflate stats.
    reset();
    const auto stamp=duration_cast<nanoseconds>(origin);
    auto count=submit(stamp,10,0ms);pump(stamp);ack(count+1,token);
    count=submit(stamp+13ms,30,15ms);
    const auto cap_before=motion::totals.turns[motion::ReceiptTotals::cap_blocked];
    const auto submits=fake::submissions;
    pump(stamp+16ms);pump(stamp+17ms);
    check(scheduled_motion_pair() && motion::totals.turns[motion::ReceiptTotals::cap_blocked]==cap_before+1 &&
          fake::submissions==submits && fake::events().size()==count,"capped nominal pair spent shader work or overcounted polling");
    pump(stamp+28ms);ack(count+1,token);

    // At a 60 cap the measured 25 ms lane earns less than one spare turn per
    // source. Carry those fractions, use only funded turns, and ACK every
    // original at its first lawful cap edge, before the next producer stamp.
    reset(60);
    auto capped_stamp=duration_cast<nanoseconds>(origin);
    unsigned funded_midpoints=0;
    for (unsigned i=0;i<9;++i,capped_stamp+=25ms) {
        const auto receipt=submit(capped_stamp,10*i);
        const auto pair=scheduled_motion_pair();
        if (pair.midpoint!=TestClock::time_point{}) {
            check(i>=2 && service_midpoint_before_native(nullptr),"25 ms lane manufactured early spare credit");
            const auto n=fake::presents;
            pump(duration_cast<nanoseconds>(pair.midpoint.time_since_epoch()),true);
            check(fake::presents==n+1 && fake::events().size()==receipt,"funded cap60 turn missed the real midpoint or invented ACK");
            ++funded_midpoints;
            const auto first_legal=cap.deadline();
            check(scheduled_source_deadline()==first_legal && first_legal<pair.after_deadline && first_legal<time(capped_stamp+25ms),
                  "cap60 consumed a second optional delay before original B");
            pump(duration_cast<nanoseconds>(first_legal.time_since_epoch()),true);
        } else {
            pump(std::max(capped_stamp,duration_cast<nanoseconds>(cap.deadline().time_since_epoch())),true);
        }
        ack(receipt+1,token);
    }
    check(funded_midpoints>0 && funded_midpoints<=4,"25 ms at cap60 did not use only measured surplus turns");
    set_scheduled_presentation(false);
    motion::output.reset();
    const auto &n=motion::totals;
    check(n.certified==motion::admitted && n.paired>6 && n.published_late && n.missed_natural>n.extended &&
          n.record_attempted==8+funded_midpoints && n.draw_submitted==8+funded_midpoints &&
          n.blit_submitted==7+funded_midpoints && motion::shown==7+funded_midpoints,
          "bounded receipt totals did not distinguish late sources from actual motion work and presents");
    std::puts("40/60/80 ms: idle, stationary, midpoint, recovery, cut and stall PASS");
    std::puts("240 Hz 20/24/28 ms: late, on-time, stationary, cut and saturated 60 cap PASS");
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
    const auto submit=[&](TestClock::time_point stamp,unsigned x) {
        set_time(stamp);
        fake::scene_x=x;
        fake::latest_ee_frame=++token;
        edge.defer(token);
        constexpr auto nominal=16'666'667ns;
        edge.time_motion_source(edge.motion_epoch(),token,stamp-4ms-nominal,nominal);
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
    submit(origin,10);pump(origin);ack(1);
    submit(origin+24ms,20);
    const auto first=scheduled_motion_pair();
    check(first.midpoint!=TestClock::time_point{},"moving pair did not arm");
    check(service_midpoint_before_native(nullptr),"optional finish did not launch in the bounded source hold");
    wait_count(gate.entered,1,"optional finish did not reach the controlled API");
    const auto before=fake::submissions;
    pump(first.midpoint_expires);ack(2);
    check(fake::submissions==before+1 && fake::midpoint_draws==1,"expired finish blocked the canonical successor or escaped to the queue");
    // A still-blocked finish must not arm another adaptive hold or queue
    // another optional encoder, despite a new otherwise moving pair.
    submit(origin+48ms,30);
    check(!pending_midpoint_turn(),"a second adaptive turn was armed while optional finish still occupied its single slot");
    pump(origin+48ms);ack(3);
    check(fake::midpoint_draws==1,"more than one optional encoder was outstanding");
    permit_finish();
    wait_count(gate.released,1,"overdue command buffer was not retired");
    check(gate.queued==0,"late optional work appeared on the canonical queue");
    wait_idle();

    submit(origin+72ms,40);
    const auto second=scheduled_motion_pair();
    check(second.midpoint!=TestClock::time_point{} && service_midpoint_before_native(nullptr),"one late finish disabled recovery");
    wait_count(gate.entered,2,"second optional finish did not reach the controlled API");
    pump(second.midpoint_expires);ack(4);
    set_time(origin+100ms);
    permit_finish();
    wait_count(gate.released,2,"second overdue command buffer was not retired");
    wait_idle();
    // This time the worker is genuinely idle, but two slow finishes have
    // used up dense-scene attempts temporarily. Originals keep their turns.
    const auto retry_work=fake::midpoint_draws;
    submit(origin+110ms,50);
    check(!pending_midpoint_turn(),"overrun backoff armed another same-cost optional turn");
    pump(origin+110ms);ack(5);
    fake::scene_work=120;
    submit(origin+132ms,60);
    check(!pending_midpoint_turn(),"a cheap right endpoint replaced the expensive left recording cost");
    pump(origin+132ms);ack(6);
    check(fake::midpoint_draws==retry_work,"backoff still allocated optional replay work");

    // A genuinely cheaper left tape can recover before that cooldown ends.
    // Use real time only as a test bound; the production deadlines stay fake.
    const auto show_midpoint=[&](unsigned attempt,unsigned shown) {
        const auto next=scheduled_motion_pair();
        const auto count=fake::events().size();
        check(next.midpoint!=TestClock::time_point{} && service_midpoint_before_native(nullptr),"fresh optional finish did not launch");
        wait_count(gate.entered,attempt,"fresh optional finish did not reach the controlled API");
        permit_finish();
        wait_count(gate.finished,attempt,"fresh optional finish did not complete");
        const ScheduledMotionSlot slot{next.before,next.after,next.midpoint,next.midpoint_expires,240,1};
        const auto bound=real_now()+seconds(2);
        const auto previous=fake::submissions;
        do {
            present_scheduled_picture(false,false,&slot);
            std::this_thread::yield();
        } while (fake::submissions==previous && real_now()<bound);
        check(fake::submissions==previous+1 && gate.queued==shown && fake::events().size()==count,
              "a fresh command was not queued by the render owner or consumed a source ACK");
        const auto prior_presents=fake::presents;
        pump(next.midpoint);
        check(fake::presents==prior_presents+1 && fake::events().size()==count,"fresh optional command did not present once without a source ACK");
    };
    submit(origin+154ms,70);
    show_midpoint(3,1);
    const auto original_turn=hp::boundary.deadline();
    set_time(original_turn);
    // The next GS marker is at the head exactly when B first becomes due,
    // but its EE edge already opened. Keep that marker for the normal host
    // pump so C's seal can observe B's actual native ACK.
    hp::SourceTurn source_turn;
    check(edge.eligible(token+1) && pending_source_precedes(token+1) && source_turn.yield(token+1,60,original_turn),
          "eligible next source overtook the visible midpoint's due original");
    pump(original_turn);ack(7);
    check(!pending_source_precedes(token+1),"the next source remained blocked after the original ACK");

    submit(origin+178ms,80);
    show_midpoint(4,2);
    pump(hp::boundary.deadline());ack(8);
    submit(origin+202ms,90);
    check(service_midpoint_before_native(nullptr),"reset control did not launch a distinct optional finish");
    wait_count(gate.entered,5,"reset control did not reach the controlled API");
    set_scheduled_presentation(false);
    fake::expect_ack(9,ps2::native_pointer_source(7,token),false);
    permit_finish();
    wait_count(gate.released,5,"a reset left optional work unretired");
    check(gate.queued==2,"a canceled renderer generation submitted optional work");
    const auto &receipt=motion::totals;
    auto accounted=receipt.extended;
    for (const auto denied:receipt.denied) accounted+=denied;
    check(accounted==receipt.missed_natural && receipt.denied[motion::ReceiptTotals::finish_reserve]>=3,
          "adaptive denials did not account for busy and backing-off originals");
    std::puts("DX12 optional finish: late disposal, canonical progress, exact in-window queue and ACK PASS");
}
