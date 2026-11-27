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
    auto submit=[&](nanoseconds stamp,unsigned x) {
        advance(stamp);
        fake::latest_ee_frame=++token;
        fake::scene_x=x;
        edge.defer(token);
        edge.time_motion_source(edge.motion_epoch(),token,time(stamp-20ms),16ms);
        const auto count=fake::events().size();
        check(present(src,ps2::native_pointer_source(7,token),0),"source production unhandled");
        post::drain();
        check(g_live_submissions.seal_frame==token && g_live_submissions.seal_produced==time(stamp),"wrong timed indexed seal");
        check(!edge.eligible(token) && fake::events().size()==count,"source handoff consumed a display/pointer ACK");
        check(edge.release(token),"adaptive delay touched the EE gate");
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
    set_scheduled_presentation(false);
    motion::output.reset();
    std::puts("40/60/80 ms: idle, stationary, midpoint, recovery, cut and stall PASS");
}
