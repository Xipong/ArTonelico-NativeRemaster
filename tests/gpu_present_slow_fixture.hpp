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
unsigned scene_x=0,scene_lifetime=1,midpoint_draws=0;
std::optional<double> last_midpoint;
class Quad final : public scene::MotionReplay {
public:
    Quad(unsigned x,unsigned lifetime):x_(x),lifetime_(lifetime) {}
    bool moves_to(const MotionReplay &right) const noexcept override {
        const auto *r=dynamic_cast<const Quad *>(&right);
        return r && lifetime_==r->lifetime_ && x_!=r->x_;
    }
    bool record_to(const MotionReplay &right,at1::scene_motion::Sample sample,
                   WGPUCommandEncoder,const scene::HeldSceneTarget &) const override {
        check(moves_to(right) && sample.alpha()==0.5,"stationary, cut or nonmidpoint pose reached encoding");
        ++midpoint_draws;
        last_midpoint=std::lerp(double(x_),double(static_cast<const Quad &>(right).x_),sample.alpha());
        return true;
    }
private:
    unsigned x_,lifetime_;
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
    for (const auto gap:{40ms,60ms,80ms}) {
        reset();
        auto stamp=duration_cast<nanoseconds>(origin);
        const auto drew=fake::midpoint_draws;
        for (unsigned i=0;i<4;++i,stamp+=gap) {
            const auto count=submit(stamp,100);pump(stamp,true);
            ack(count+1,token);
            check(!g_picture.adaptive_motion && !scheduled_motion_pair(),"stationary source held or invented motion");
        }
        check(fake::midpoint_draws==drew,"stationary interval spent an optional submission");
        reset();
        stamp=origin;
        for (unsigned i=0;i<2;++i,stamp+=gap) {
            const auto count=submit(stamp,10+10*i);pump(stamp);
            ack(count+1,token); // one slow gap is not sustained evidence
        }
        const auto left_count=submit(stamp,30);
        const auto left=token;
        pump(stamp);
        const auto delay=gap/2+8ms;
        check(g_picture.adaptive_motion && g_picture.motion_deadline==time(stamp+delay),"bounded lookahead was not applied");
        check(fake::events().size()==left_count,"lookahead treated a queued source as shown");
        pump(stamp+delay);ack(left_count+1,left);
        advance(stamp+gap-1ms);
        const auto presents=fake::presents;
        service_gpu_presentation(true);post::drain();
        check(fake::presents==presents,"idle duplicate competed with the slow midpoint");
        stamp+=gap;
        const auto count=submit(stamp,50);
        const auto right=token;
        const auto pair=scheduled_motion_pair();
        check(pair.before==left && pair.after==right && pair.slow_produced==time(stamp),"actual shown+held pair unavailable");
        const auto submits=fake::submissions;
        pump(stamp+1ms);
        check(fake::submissions==submits,"recorded before the 6-ms lead");
        pump(stamp+3ms,true);
        check(fake::midpoint_draws==drew+1 && fake::last_midpoint==40.0 && fake::submissions==submits+1 &&
              fake::presents==presents,"missing early midpoint draw/index or blit before deadline");
        pump(stamp+8ms);
        check(fake::presents==presents+1 && fake::submissions==submits+2 && fake::events().size()==count,
              "one completed midpoint must blit without minting a source ACK");
        pump(stamp+13ms);
        check(fake::presents==presents+1 && fake::submissions==submits+2,"slow interval replayed an ordinal");

        const auto recovery=submit(stamp+16ms,60);pump(stamp+16ms);
        check(g_older_picture.frame==right && !g_older_picture.adaptive_motion && !g_picture.adaptive_motion,
              "fast recovery delayed/purged a real original");
        pump(stamp+25ms);ack(recovery+1,right);
        pump(stamp+42ms);ack(recovery+2,token);
        check(fake::midpoint_draws==drew+1,"recovery fabricated an extra pose");
        const auto after=stamp+150ms;
        auto novel=submit(after,80);pump(after);ack(novel+1,token);
        check(!g_picture.adaptive_motion && fake::midpoint_draws==drew+1,"stall stretched or replayed motion");
        ++fake::scene_lifetime;
        novel=submit(after+gap,90);pump(after+gap);ack(novel+1,token);
        check(!g_picture.adaptive_motion && fake::midpoint_draws==drew+1,"cut produced a fake continuity");
    }
    // A late sealed COW successor at 240 Hz can miss every natural window
    // without being 32 ms behind its predecessor. Exercise the same Window
    // -> MotionSource -> indexed draw -> fresh surface present as above.
    for (const auto gap:{20ms,24ms,28ms}) {
        reset(240);
        auto stamp=duration_cast<nanoseconds>(origin);
        const auto drew=fake::midpoint_draws;
        for (unsigned i=0;i<2;++i,stamp+=gap) {
            const auto count=submit(stamp,10+10*i,-2ms);pump(stamp);
            ack(count+1,token);
        }
        const auto left_count=submit(stamp,30,-2ms);
        const auto left=token;
        pump(stamp);
        const auto delay=gap/2+8ms;
        check(g_picture.adaptive_motion && g_picture.motion_deadline==time(stamp+delay) &&
              fake::events().size()==left_count,"short late transport did not arm bounded lookahead");
        pump(stamp+delay);ack(left_count+1,left);
        stamp+=gap;
        const auto right_count=submit(stamp,50,-2ms);
        const auto submits=fake::submissions, presents=fake::presents;
        pump(stamp+1ms,true);
        check(fake::submissions==submits,"short interval recorded before lead");
        pump(stamp+3ms,true);
        check(fake::midpoint_draws==drew+1 && fake::last_midpoint==40.0 && fake::presents==presents &&
              fake::submissions==submits+1,"short interval failed indexed midpoint recording");
        pump(stamp+8ms);
        check(fake::submissions==submits+2 && fake::presents==presents+1 && fake::events().size()==right_count,
              "short interval failed midpoint present or minted a source ACK");
        pump(stamp+delay);ack(right_count+1,token);
        ++fake::scene_lifetime;
        stamp+=gap;
        const auto cut=submit(stamp,80,-2ms);pump(stamp+5ms);ack(cut+1,token);
        check(!g_picture.adaptive_motion && fake::midpoint_draws==drew+1,"short interval crossed a cut");
    }
    struct Unextended { int hz; nanoseconds gap,lead; bool moves; };
    for (const auto [hz,gap,lead,moves]:{Unextended{240,16'666'667ns,12ms,true},
          Unextended{240,20ms,12ms,true}, Unextended{240,24ms,-2ms,false},
          Unextended{60,16'666'667ns,-2ms,true}, Unextended{60,24ms,-2ms,true}}) {
        reset(hz);
        const auto drew=fake::midpoint_draws;
        auto stamp=duration_cast<nanoseconds>(origin);
        for (unsigned i=0;i<4;++i) {
            const auto count=submit(stamp,moves ? 10+10*i : 10,lead);
            if (lead>0ms) {
                pump(stamp,true); // observe the exact receipt while the natural window is still open
                check(!g_picture.adaptive_motion && fake::events().size()==count,"on-time source changed its planned deadline");
            }
            pump(stamp+std::max(lead,0ns),true);ack(count+1,token);
            check(!g_picture.adaptive_motion,"delay added to on-time, stationary or capped originals");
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
    set_scheduled_presentation(false);
    motion::output.reset();
    const auto &n=motion::totals;
    check(n.certified==motion::admitted && n.paired>6 && n.published_late && n.missed_natural>n.extended &&
          n.record_attempted==6 && n.draw_submitted==6 && n.blit_submitted==6 && motion::shown==6,
          "bounded receipt totals did not distinguish late sources from actual motion work and presents");
    std::puts("40/60/80 ms: idle, stationary, midpoint, recovery, cut and stall PASS");
    std::puts("240 Hz 20/24/28 ms: late, on-time, stationary, cut and saturated 60 cap PASS");
}
