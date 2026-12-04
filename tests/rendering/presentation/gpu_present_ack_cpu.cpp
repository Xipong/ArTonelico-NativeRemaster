// Production one-scene output and source worker with a controlled native GPU.
#include "hwdraw.hpp"
#include <map>
#include <functional>
#include <stdexcept>
namespace fake {
struct Texture { At1HalTextureDescriptor descriptor; unsigned references; };
// Native resources outlive production global owners during process teardown.
std::map<At1HalTexture,Texture> textures;
std::map<At1HalTextureView,At1HalTexture> views;
std::map<At1HalTexture,At1HalSubmissionIndex> last_use;
void stage_scene(std::uint64_t);
}
#include "gpu_present_scopes.cpp"

namespace fake {
std::atomic<int> checks{};
void check(bool ok,const char *why) { ++checks;if(!ok)throw std::runtime_error(why); }
struct Ack {std::uint64_t frame;bool success,source_viewport_matches;desktop_input::GeometryReceipt geometry;};
std::mutex mutex;
std::vector<Ack> acks;
std::uint64_t ui_frame{};
unsigned overlay_allocated{},overlay_released{};
bool fail_overlay_group{},fail_overlay_pipeline{};
template<class Handle> Handle overlay_resource() {
    return reinterpret_cast<Handle>(std::uintptr_t(1000+ ++overlay_allocated));
}
template<class Handle> void release_overlay(Handle handle) {
    check(reinterpret_cast<std::uintptr_t>(handle)>1000,"released invalid resource");++overlay_released;
}
bool inside_present{};
int presents{},texture_releases{},view_releases{},acquisitions{},submissions{};
unsigned surface_configures{},surface_creates{},surface_releases{},discarded_images{};
std::thread::id surface_owner,last_surface_configure_thread;
At1HalTextureFormat offered_surface_format=At1HalTextureFormat_BGRA8Unorm;
std::vector<At1HalCommandBuffer> submitted_commands;
std::uintptr_t encoder_id=20000;
bool queue_empty=true;
At1HalSubmissionIndex poll_completed_index{},completed_index{};
std::vector<At1HalSubmissionIndex> waited;
struct WorkDone {At1HalSubmissionIndex index;At1HalQueueWorkDoneCallbackInfo callback;};
std::vector<WorkDone> completion;
void complete_work(At1HalSubmissionIndex through) {
    completed_index=std::max(completed_index,through);
    while(!completion.empty() && completion.front().index<=through) {
        const auto callback=completion.front().callback;completion.erase(completion.begin());
        callback.callback(At1HalQueueWorkDoneStatus_Success,{},callback.userdata1);
    }
}
bool outstanding_image{},missing_texture{},missing_view{};
At1HalSurfaceGetCurrentTextureStatus acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
At1HalStatus present_status=At1HalStatus_Success;
std::function<void()> after_acquire;
bool lose_on_submit{},lose_on_present{},lose_on_acquire{},lose_on_view{},lose_on_oldest_fence{};
struct Draw {At1HalBindGroup group{};std::array<unsigned,4> viewport{},scissor{};unsigned vertices{},instances{},first_instance{};};
Draw current_draw;
std::vector<Draw> encoded_draws;
std::uint64_t latest_ee_frame{};
At1HalTexture texture=reinterpret_cast<At1HalTexture>(2),recorded_target{};
At1HalTextureView target=reinterpret_cast<At1HalTextureView>(3);
std::vector<Ack> events() {std::lock_guard lock(mutex);return acks;}
void expect_ack(std::size_t count,std::uint64_t source,bool success) {
    const auto values=events();
    check(values.size()==count,"expected exactly one receipt per source attempt");
    check(values.back().frame==source && values.back().success==success,"wrong exact source or presentation status");
}
std::atomic<std::int64_t> time_ns{10'000'000'000};
}
using TestClock=std::chrono::steady_clock;
TestClock::time_point wrapped_now() noexcept asm("__wrap__ZNSt6chrono3_V212steady_clock3nowEv");
TestClock::time_point wrapped_now() noexcept {return TestClock::time_point(std::chrono::nanoseconds(fake::time_ns.load()));}

namespace ps2 {
Options g_options;
std::uint32_t video_options() {return 0;}
std::uint64_t frame_count() {return fake::latest_ee_frame;}
void native_pointer_presented(std::uint64_t frame,bool success) {native_pointer_presented(frame,success,true,{},{});}
void native_pointer_presented(std::uint64_t frame,bool success,bool viewport) {native_pointer_presented(frame,success,viewport,{},{});}
void native_pointer_presented(std::uint64_t frame,bool success,bool viewport,const ::at1::dialogue_scene::Receipt &side) {
    native_pointer_presented(frame,success,viewport,side,{});
}
void native_pointer_presented(std::uint64_t frame,bool success,bool viewport,
    const ::at1::dialogue_scene::Receipt &side,desktop_input::GeometryReceipt geometry) {
    fake::check(!side && !fake::inside_present,"source receipt preceded native presentation completion");
    if(native_pointer_source_frame(frame)==fake::ui_frame)
        fake::check(at1::window_ui::presented(fake::ui_frame,17,77)==success,
                    "native source acknowledgement preceded its window UI receipt");
    std::lock_guard lock(fake::mutex);
    fake::acks.push_back({frame,success,viewport,std::move(geometry)});
    if(fake::lose_on_submit || fake::lose_on_present || fake::lose_on_acquire || fake::lose_on_view ||
       fake::lose_on_oldest_fence || fake::present_status==At1HalStatus_Error)
        std::fprintf(stderr,"terminal source ACK %llu %d\n",static_cast<unsigned long long>(native_pointer_source_frame(frame)),int(success));
}
}
namespace ps2::renderer {std::uint64_t input_source_frame() noexcept {return 1;}}
namespace ps2::renderer::gpu::hw {
bool g_memlog=false;
std::size_t pending_world_draws() {return 0;}
bool scene_pending() {return false;}
void scene_reset(bool) {}
void scene_dialogue_retire() {}
void scene_visual_reset() noexcept {}
std::uint64_t scene_encounter_field(std::uint64_t) {return 0;}
void scene_submitted() {std::abort();}
void memlog_report(void *,void *,std::uint64_t) {std::abort();}
}

extern "C" {
void at1HalSurfaceGetCurrentTexture(At1HalSurface, At1HalBool, At1HalSurfaceTexture *out) {
    fake::check(!fake::outstanding_image, "next acquire while previous image is outstanding");
    ++fake::acquisitions;
    out->status = fake::acquire;
    out->texture = fake::missing_texture ? nullptr : fake::texture;
    fake::outstanding_image = out->texture && (out->status == At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                                               out->status == At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal);
    if (fake::lose_on_acquire)
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
    if (auto callback=std::exchange(fake::after_acquire,{})) callback();
}
At1HalTextureView at1HalTextureCreateView(At1HalTexture texture, const At1HalTextureViewDescriptor *) {
    fake::check(!fake::lose_on_acquire, "texture-view creation after terminal acquire callback");
    fake::check(texture != nullptr, "creating a view without an acquired texture");
    if (fake::lose_on_view) {
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
        return nullptr;
    }
    if (texture!=fake::texture) {
        const auto view=fake::overlay_resource<At1HalTextureView>();
        fake::views.emplace(view,texture);
        return view;
    }
    return fake::missing_view ? nullptr : fake::target;
}
At1HalStatus at1HalSurfacePresent(At1HalSurface) {
    fake::inside_present=true;
    fake::check(fake::outstanding_image, "present without an admitted acquired image");
    fake::outstanding_image = false;
    ++fake::presents;

    fake::inside_present = false;
    if (fake::lose_on_present)
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
    return fake::present_status;
}
At1HalSurface at1HalCreateSurface(At1HalContext,const At1HalSurfaceDescriptor *) {
    ++fake::surface_creates;
    return reinterpret_cast<At1HalSurface>(500+fake::surface_creates);
}
void at1HalSurfaceRelease(At1HalSurface) { ++fake::surface_releases; }
At1HalStatus at1HalSurfaceGetCapabilities(At1HalSurface,At1HalAdapter,At1HalSurfaceCapabilities *caps) {
    static At1HalPresentMode modes[]{At1HalPresentMode_Fifo,At1HalPresentMode_Mailbox};
    *caps=AT1_HAL_SURFACE_CAPABILITIES_INIT;
    caps->formats=&fake::offered_surface_format;caps->formatCount=1;
    caps->presentModes=modes;caps->presentModeCount=2;
    caps->usages=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc;
    return At1HalStatus_Success;
}
void at1HalSurfaceCapabilitiesFreeMembers(At1HalSurfaceCapabilities) {}
void at1HalSurfaceConfigure(At1HalSurface, const At1HalSurfaceConfiguration *) {
    fake::check(!fake::outstanding_image,"reconfigured before retiring an acquired texture");
    fake::last_surface_configure_thread=std::this_thread::get_id();
    fake::check(fake::surface_owner==std::thread::id{} || fake::surface_owner==fake::last_surface_configure_thread,
                "surface recovery ran outside its render owner");
    ++fake::surface_configures;
}
void at1HalTextureViewRelease(At1HalTextureView view) {
    if(fake::views.erase(view)) {fake::release_overlay(view);return;}
    ++fake::view_releases;
}
void at1HalBindGroupAddRef(At1HalBindGroup) {}
void at1HalBindGroupRelease(At1HalBindGroup handle) { if (reinterpret_cast<std::uintptr_t>(handle)>1000) fake::release_overlay(handle); }
void at1HalBindGroupLayoutRelease(At1HalBindGroupLayout handle) { fake::release_overlay(handle); }
void at1HalComputePipelineRelease(At1HalComputePipeline) { std::abort(); }
void at1HalRenderPipelineRelease(At1HalRenderPipeline handle) { fake::release_overlay(handle); }
void at1HalDeviceAddRef(At1HalDevice) {}
void at1HalDeviceRelease(At1HalDevice) {}
void at1HalTextureRelease(At1HalTexture texture) {
    if (auto found=fake::textures.find(texture);found!=fake::textures.end()) {
        fake::check(found->second.references>0,"texture released twice");
        if (--found->second.references==0) {
            fake::check(fake::last_use[texture]<=fake::completed_index,"destroyed an in-flight visual target");
            fake::textures.erase(found);
        }
        return;
    }
    fake::check(!fake::lose_on_view && fake::present_status!=At1HalStatus_Error, "invalid post-error discard crossed the C ABI");
    // Native Vulkan can release an acquired image without queueing a present.
    // Keep that event visible independently of successful surface presents.
    fake::discarded_images += unsigned(fake::outstanding_image);
    fake::outstanding_image = false;
    ++fake::texture_releases;

}
void at1HalQueueWriteBuffer(At1HalQueue, At1HalBuffer, std::uint64_t, const void *, std::size_t) {}
At1HalEncoder at1HalBeginEncoding(At1HalDevice, const At1HalCommandEncoderDescriptor *) {
    return reinterpret_cast<At1HalEncoder>(++fake::encoder_id);
}
At1HalCommandBuffer at1HalEncoderFinish(At1HalEncoder enc, const At1HalCommandBufferDescriptor *) {
    (void)enc;
    return reinterpret_cast<At1HalCommandBuffer>(12);
}
At1HalRenderPass at1HalEncoderBeginRenderPass(At1HalEncoder,const At1HalRenderPassDescriptor *) {
    using namespace fake;
    current_draw={};encoded_draws.clear();
    current_draw.scissor={0,0,ps2::renderer::gpu::g_surface_width,ps2::renderer::gpu::g_surface_height};
    return reinterpret_cast<At1HalRenderPass>(13);
}
void at1HalRenderPassSetViewport(At1HalRenderPass,float x,float y,float w,float h,float,float) {
    fake::current_draw.viewport={unsigned(x),unsigned(y),unsigned(w),unsigned(h)};
}
void at1HalRenderPassSetScissorRect(At1HalRenderPass,std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
    fake::current_draw.scissor={x,y,w,h};
}
void at1HalRenderPassSetPipeline(At1HalRenderPass,At1HalRenderPipeline) {}
void at1HalRenderPassSetBindGroup(At1HalRenderPass,std::uint32_t,At1HalBindGroup group,std::size_t,const std::uint32_t *) {
    fake::current_draw.group=group;
}
void at1HalRenderPassDraw(At1HalRenderPass,std::uint32_t n,std::uint32_t count,std::uint32_t,std::uint32_t first_instance) {
    auto &draw=fake::current_draw;draw.vertices=n;draw.instances=count;draw.first_instance=first_instance;
    fake::encoded_draws.push_back(draw);
}
void at1HalRenderPassEnd(At1HalRenderPass) {}
void at1HalRenderPassRelease(At1HalRenderPass) {}

void at1HalEncoderCopyTextureToBuffer(At1HalEncoder,const At1HalTexelCopyTextureInfo *,
                                           const At1HalTexelCopyBufferInfo *,const At1HalExtent3D *) { std::abort(); }
At1HalSubmissionIndex at1HalSubmit(At1HalQueue, std::size_t count, const At1HalCommandBuffer *commands) {

    ++fake::submissions;
    if (const auto target=std::exchange(fake::recorded_target,nullptr))
        fake::last_use[target]=At1HalSubmissionIndex(fake::submissions);
    fake::submitted_commands.insert(fake::submitted_commands.end(), commands, commands + count);
    if (fake::lose_on_submit)
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
    return At1HalSubmissionIndex(fake::submissions);
}
void at1HalCommandBufferRelease(At1HalCommandBuffer) {}
void at1HalEncoderRelease(At1HalEncoder) {}
void at1HalQueueOnSubmittedWorkDone(At1HalQueue, At1HalQueueWorkDoneCallbackInfo callback) {
    fake::completion.push_back({At1HalSubmissionIndex(fake::submissions),callback});
}
void at1HalFinishQueueTiming(At1HalDevice) {}
At1HalSubmissionIndex at1HalDeviceGetCompletedSubmissionIndex(At1HalDevice) { return fake::completed_index; }
At1HalBool at1HalDevicePoll(At1HalDevice, At1HalBool sync, const At1HalSubmissionIndex *index) {
    if (sync && index) fake::waited.push_back(*index);
    if (sync && index && fake::lose_on_oldest_fence) {

        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
        return false;
    }
    // The recording stand-in never emits a dependent prefix under acquire.
    // A routine completion poll is not required to make a real surface ACK.
    fake::check(!fake::outstanding_image || sync, "opportunistic poll before acquired image presented");
    if (fake::queue_empty || (sync && !index)) fake::complete_work(fake::submissions);
    else if (sync && index) fake::complete_work(*index);
    else if (fake::poll_completed_index) fake::complete_work(std::exchange(fake::poll_completed_index,0));
    return fake::queue_empty;
}
void at1HalBufferMapAsync(At1HalBuffer, At1HalMapMode, std::size_t, std::size_t, At1HalBufferMapCallbackInfo) { std::abort(); }
const void *at1HalBufferGetConstMappedRange(At1HalBuffer, std::size_t, std::size_t) { std::abort(); }
void at1HalBufferUnmap(At1HalBuffer) { std::abort(); }
// Native resource destructors stay linked with the production display owner.
void at1HalBufferRelease(At1HalBuffer handle) { fake::release_overlay(handle); }
// GCC sanitizer metadata may retain the unused mip compiler worker thunk.
At1HalComputePipeline at1HalDeviceCreateComputePipeline(At1HalDevice, const At1HalComputePipelineDescriptor *) { std::abort(); }
void at1HalShaderModuleRelease(At1HalShaderModule handle) { fake::release_overlay(handle); }
At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice,const At1HalBufferDescriptor *) { return fake::overlay_resource<At1HalBuffer>(); }
At1HalShaderModule at1HalCompileShader(At1HalDevice,const At1HalShaderModuleDescriptor *) { return fake::overlay_resource<At1HalShaderModule>(); }
At1HalRenderPipeline at1HalDeviceCreateRenderPipeline(At1HalDevice,const At1HalRenderPipelineDescriptor *) {
    if (std::exchange(fake::fail_overlay_pipeline, false)) return nullptr;
    return fake::overlay_resource<At1HalRenderPipeline>();
}
At1HalBindGroupLayout at1HalDeviceCreateBindGroupLayout(At1HalDevice,const At1HalBindGroupLayoutDescriptor *) { return fake::overlay_resource<At1HalBindGroupLayout>(); }
At1HalPipelineLayout at1HalDeviceCreatePipelineLayout(At1HalDevice,const At1HalPipelineLayoutDescriptor *) { return fake::overlay_resource<At1HalPipelineLayout>(); }
void at1HalPipelineLayoutRelease(At1HalPipelineLayout handle) { fake::release_overlay(handle); }
At1HalBindGroup at1HalDeviceCreateBindGroup(At1HalDevice,const At1HalBindGroupDescriptor *) {
    return fake::fail_overlay_group ? nullptr : fake::overlay_resource<At1HalBindGroup>();
}
void at1HalDeviceDestroy(At1HalDevice) { std::abort(); }

}

extern "C" {
void at1HalTextureAddRef(At1HalTexture texture) { ++fake::textures.at(texture).references; }
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice,const At1HalTextureDescriptor *descriptor) {
    const auto texture=fake::overlay_resource<At1HalTexture>();
    fake::textures.emplace(texture,fake::Texture{*descriptor,1});
    return texture;
}
std::uint32_t at1HalTextureGetWidth(At1HalTexture t) {return fake::textures.at(t).descriptor.size.width;}
std::uint32_t at1HalTextureGetHeight(At1HalTexture t) {return fake::textures.at(t).descriptor.size.height;}
std::uint32_t at1HalTextureGetDepthOrArrayLayers(At1HalTexture t) {return fake::textures.at(t).descriptor.size.depthOrArrayLayers;}
std::uint32_t at1HalTextureGetMipLevelCount(At1HalTexture t) {return fake::textures.at(t).descriptor.mipLevelCount;}
std::uint32_t at1HalTextureGetSampleCount(At1HalTexture t) {return fake::textures.at(t).descriptor.sampleCount;}
At1HalTextureFormat at1HalTextureGetFormat(At1HalTexture t) {return fake::textures.at(t).descriptor.format;}
At1HalTextureUsage at1HalTextureGetUsage(At1HalTexture t) {return fake::textures.at(t).descriptor.usage;}
}

namespace fake {
using namespace ps2::renderer::gpu;
namespace scene=::at1::wgpu_scene;
constexpr std::int64_t second=1'000'000'000,period=second/60,origin=10*second,game_origin=second;
struct Evaluation {std::int64_t time;std::uint64_t generation;At1HalTexture target;};
std::vector<Evaluation> evaluations;
unsigned scene_builds{},scene_destroyed{};
std::uint64_t generation=1;
std::uint64_t certified_content{};
class World final : public scene::VisualScene {
public:
    explicit World(std::uint64_t generation):generation_(generation) {++scene_builds;}
    ~World() override {++scene_destroyed;}
    std::uint64_t content_key() const noexcept override {return certified_content;}
    bool record_at(std::int64_t time,At1HalEncoder encoder,const scene::VisualTarget &target) const override {
        check(encoder && time>=0,"visual owner received an invalid evaluation");
        check(last_use[target.color()]<=completed_index,"overwrote a target before its last queue consumer completed");
        check(!recorded_target,"multiple visual images recorded for one output");
        recorded_target=target.color();
        evaluations.push_back({time,generation_,target.color()});
        return true;
    }
    std::optional<scene::VisualCamera> camera_at(std::int64_t time) const noexcept override {
        scene::VisualCamera camera{0x4200000001ull,generation_,generation_};
        camera.world_to_screen[0]=camera.world_to_screen[5]=camera.world_to_screen[10]=camera.world_to_screen[15]=1;
        camera.world_to_screen[12]=float(double(time)/double(second)*10.0);
        return camera;
    }
private:
    std::uint64_t generation_;
};
scene::VisualTarget::Lease source_target;
std::shared_ptr<const World> world;
std::optional<hw::VisualPublication> staged;
enum class VisualSource { world, discrete, missing_world };
VisualSource source_kind=VisualSource::world;
void stage_scene(std::uint64_t picture) {
    if (!world) world=std::make_shared<World>(generation);
    const auto layout=ps2::renderer::authored_scene::layout.load();
    if (!source_target || source_target->layout().generation!=layout) {
        auto descriptor=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        descriptor.size={127,73,1};descriptor.mipLevelCount=descriptor.sampleCount=1;
        descriptor.format=scene::Painter::color_format;
        descriptor.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding;
        const auto texture=at1HalDeviceCreateTexture(g_device,&descriptor);
        source_target=scene::VisualTarget::retain_source({layout,127,73},generation,texture,999);
        at1HalTextureRelease(texture);
        check(bool(source_target),"could not lease source target");
    }
    g_scene_texture.texture.color=source_target->color();
    g_scene_texture.texture.generation=source_target->generation();
    g_scene_texture.texture.requires_visual_scene=source_kind!=VisualSource::discrete;
    if(source_kind==VisualSource::world) staged=hw::VisualPublication{picture,layout,generation,source_target,world};
    else staged.reset();
}
}
namespace ps2::renderer::gpu::hw {
std::optional<VisualPublication> take_visual_scene(std::uint64_t picture,std::uint64_t layout,std::int64_t game_time_ns) {
    if (game_time_ns!=g_picture.publication.time_ns) std::abort();
    if (fake::staged && (fake::staged->picture!=picture || fake::staged->layout!=layout)) std::abort();
    return std::exchange(fake::staged,std::nullopt);
}
}

namespace fixture {
using namespace ps2::renderer::gpu;
using fake::check;
using fake::second;
using fake::period;
using fake::origin;
using fake::game_origin;
DisplaySource source{1,640,448,false};
std::uint64_t token(std::uint32_t frame,std::uint32_t epoch=1) {return ps2::native_pointer_source(epoch,frame);}
void publish(std::uint32_t frame,std::int64_t game=game_origin,std::uint32_t epoch=1,
             std::int64_t host=0) {
    const auto before=fake::presents;
    fake::latest_ee_frame=frame+1000; // the eventual receipt must use queued ownership
    check(present(source,{frame,epoch,game,host ? host : fake::time_ns.load(),period}),"source publication rejected");
    post::drain();
    check(fake::presents==before,"source ingest performed its own mandatory present");
}
PictureAdmission display() {
    post::drain();
    return present_scheduled_picture(false);
}
void initialize() {
    g_device=reinterpret_cast<At1HalDevice>(33);
    g_queue=reinterpret_cast<At1HalQueue>(34);
    g_instance=reinterpret_cast<At1HalContext>(31);
    g_adapter=reinterpret_cast<At1HalAdapter>(32);
    g_surface=reinterpret_cast<At1HalSurface>(1);
    g_surface_width=1280;g_surface_height=720;
    g_surface_target={SurfaceTarget::X11,reinterpret_cast<void *>(35),36,nullptr,1280,720};
    g_surface_format=At1HalTextureFormat_BGRA8Unorm;
    g_video_limits.maxTextureDimension2D=16384;
    g_video_limits.maxBufferSize=g_video_limits.maxStorageBufferBindingSize=1u<<28;
    fake::surface_owner=std::this_thread::get_id();
    host_presentation::boundary.configure(0);
    ps2::renderer::authored_scene::layout.store(1);
    at1::window_ui::publish_display({1280,720,1280,720,17});
    desktop_input::pointer_bridge().reset_scene_timeline(1);
    g_live_submissions.bind_queue();
    set_scheduled_presentation(true);
    set_scheduled_surface_visible(true);
}
void cleanup() {
    post::drain();fake::complete_work(fake::submissions);g_live_submissions.poll();
    reset_presentation();visual::output.reset();fake::staged.reset();fake::world.reset();fake::source_target.reset();
    check(fake::textures.empty() && fake::views.empty(),"visual target ownership leaked after completed reset");
    check(!fake::outstanding_image,"output left an acquired drawable outstanding");
}
void stage_window(std::uint64_t frame) {
    auto layer=std::make_shared<WindowLayer>();
    layer->packet.space=at1::window_ui::space();layer->packet.frame=frame;
    layer->packet.owner_epoch=77;layer->packet.layer=at1::window_ui::Layer::modal;
    layer->packet.draws.resize(1);
    auto payload=std::make_shared<WindowLayer::Payload>();
    payload->group=reinterpret_cast<At1HalBindGroup>(83);layer->gpu=std::move(payload);
    g_window_pipeline=fake::overlay_resource<At1HalRenderPipeline>();g_window_format=g_surface_format;
    check(g_window_pictures.stage(layer),"source window UI could not be staged");
    fake::ui_frame=frame;
}
void composite_content() {
    // A known stationary visual owner with separately authored window UI.
    // Exercise publication/reuse and the production final presentation pass.
    fake::certified_content=0x314159;
    g_mode=Mode::primary;
    g_window_pipeline=fake::overlay_resource<At1HalRenderPipeline>();g_window_format=g_surface_format;
    const auto show=[] {
        fake::time_ns+=2'000'000;
        check(display()==PictureAdmission::completed,"composite content was not presented");
    };
    publish(99);show();show();
    at1::window_ui::Canvas canvas;
    canvas.space=at1::window_ui::space();canvas.frame=100;canvas.owner_epoch=77;
    canvas.fills.push_back({{0,0,16,16},0xffffffffu});
    const auto stage=[&] {
        const char *reason{};
        check(draw_window_ui(canvas,&reason),reason ? reason : "window content staging failed");
        publish(unsigned(canvas.frame));show();
    };
    stage();
    ++canvas.frame;stage(); // New receipt, identical visible GPU data.
    ++canvas.frame;canvas.fills.front().rgba=0xff00ff00u;stage();
    const std::uint32_t pixels[]{0xff0000ffu,0xff0000ffu,0xff0000ffu,0xff0000ffu};
    set_overlay(pixels,2,2,0,0);show();
    set_overlay(pixels,2,2,0,0);show(); // A repeated upload is still identical content.
    set_overlay(nullptr,0,0,0,0);show();
    fake::certified_content=0;show(); // Window content cannot certify an unknown world.
    host_presentation::finish_visual_journal();
}
void ack() {
    stage_window(99);
    publish(99);
    check(fake::events().empty() && fake::evaluations.empty(),"upload acknowledged or evaluated a display image");
    fake::time_ns+=2'000'000;
    fake::after_acquire=[] {fake::time_ns+=7'000'000;};
    check(display()==PictureAdmission::completed,"single visual output did not complete");
    fake::expect_ack(1,token(99),true);
    check(fake::evaluations.size()==1 && fake::evaluations.back().time==game_origin-period+9'000'000,
          "visual time was sampled before drawable acquisition returned");
    check(g_inflight_visual_camera.matrix[12]==float(double(fake::evaluations.back().time)/double(second)*10.0),
          "presented pointer receipt did not contain the sampled camera");
    const auto first=fake::evaluations.back().time;
    fake::time_ns+=2'000'000;
    check(display()==PictureAdmission::completed,"same composition could not produce a new output");
    check(fake::evaluations.back().time>first,"repeat reused a source pose instead of evaluating game time");
    check(fake::events().size()==1,"display without a new source invented a source acknowledgement");
    check(fake::scene_builds==1,"one persistent world became per-frame completed scene snapshots");
    const auto stats=host_presentation::boundary.snapshot();
    check(stats.presents==2 && !stats.ee,"output advanced the EE counter");
    check(fake::texture_releases==2 && fake::view_releases==2,"successful drawables were not released exactly once");
}
void acquire_retry() {
    publish(99);
    fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;fake::missing_texture=true;
    check(display()==PictureAdmission::rejected,"timeout was reported as displayed");
    check(fake::events().empty() && fake::evaluations.empty(),"failed acquisition consumed a source receipt or world pose");
    fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;fake::missing_texture=false;fake::missing_view=true;
    check(display()==PictureAdmission::rejected,"missing view was reported as displayed");
    check(fake::events().empty() && fake::discarded_images==1,"missing view lost its retry token or acquired image");
    fake::missing_view=false;
    check(display()==PictureAdmission::completed,"source could not retry failed acquisition");
    fake::expect_ack(1,token(99),true);
    check(display()==PictureAdmission::completed && fake::events().size()==1,"repeat duplicated a completed source receipt");
}
void replace_unseen() {
    publish(99);
    publish(100,game_origin+period);
    fake::expect_ack(1,token(99),false);
    publish(100,game_origin+period);
    check(fake::events().size()==1,"duplicate publication retired itself");
    check(display()==PictureAdmission::completed,"replacement source was not displayed");
    fake::expect_ack(2,token(100),true);
    publish(101,game_origin+2*period);
    reset_presentation();
    fake::expect_ack(3,token(101),false);
    check(display()==PictureAdmission::no_work,"reset retained a drawable source");
    check(fake::events().size()==3,"reset fabricated an additional source receipt");
}
void recovery(At1HalStatus failure) {
    stage_window(99);
    publish(99);
    fake::present_status=failure;
    check(display()==PictureAdmission::rejected,"native present failure reported success");
    fake::expect_ack(1,token(99),false);
    check(fake::texture_releases==1 && fake::view_releases==1 && !fake::outstanding_image,
          "failed present did not release its consumed drawable");
    fake::present_status=At1HalStatus_Success;
    fake::time_ns+=4'000'000;
    check(display()==PictureAdmission::completed,"recoverable surface could not display current world");
    check(fake::events().size()==1,"successful retry revived a retired source token");
    check(fake::surface_configures==1 && fake::surface_creates==unsigned(failure==At1HalStatus_SurfaceLost),
          "Lost/Outdated used incorrect surface ownership");
    check(fake::evaluations.size()==2 && fake::evaluations[1].time>fake::evaluations[0].time,
          "surface recovery discarded continuous world time");
    check(at1::window_ui::presented(99,17,77),"successful recovery did not display the retained exact window UI");
}
void cadence(unsigned hz) {
    host_presentation::boundary.configure(int(hz));
    unsigned ticks=0;
    const auto before=host_presentation::boundary.snapshot();
    for (unsigned output=0;output<=2*hz;++output) {
        const auto elapsed=std::int64_t(output)*second/hz;
        fake::time_ns=origin+elapsed;
        // Independent source clock: presentation has no access to this loop.
        while(std::int64_t(ticks)*second/60<=elapsed) {
            const auto time=std::int64_t(ticks)*second/60;
            host_presentation::boundary.ee_vblank();
            publish(100+ticks,game_origin+time,1,origin+time);
            ++ticks;
        }
        check(display()==PictureAdmission::completed,"arbitrary-rate display slot was dropped");
        const auto expected=game_origin+elapsed-period;
        check(std::abs(fake::evaluations.back().time-expected)<=1,"display pose was quantized to source cadence");
        const auto draws=fake::evaluations.size();
        const auto acquires=fake::acquisitions;
        check(display()==PictureAdmission::deferred,"display cap admitted the same deadline twice");
        check(fake::evaluations.size()==draws && fake::acquisitions==acquires,"capped turn did native work");
    }
    const auto after=host_presentation::boundary.snapshot();
    check(ticks==121 && after.ee-before.ee==121,"display cadence accelerated or stalled 60 Hz simulation");
    check(after.presents-before.presents==2*hz+1 && fake::evaluations.size()==2*hz+1,
          "one output did not equal one visual evaluation and one presentation");
    check(fake::events().size()==121,"arbitrary output rate fabricated or lost source receipts");
    check(fake::scene_builds==1,"persistent composition was rebuilt for every display time");
}
void stall_pause() {
    publish(99);
    check(display()==PictureAdmission::completed,"initial output missing");
    fake::time_ns+=10*second;
    check(display()==PictureAdmission::completed && fake::evaluations.back().time==game_origin,
          "stalled producer extrapolated unobserved gameplay");
    publish(100,game_origin+period);
    fake::time_ns+=3'000'000;
    check(display()==PictureAdmission::completed,"resumed output missing");
    set_visual_running(false);
    const auto paused=fake::evaluations.back().time;
    fake::time_ns+=20*second;
    check(display()==PictureAdmission::completed && fake::evaluations.back().time==paused,
          "paused display advanced the visual world");
    set_visual_running(true);
    check(display()==PictureAdmission::completed && fake::evaluations.back().time==game_origin+period,
          "resume did not clamp to latest actual game state");
    check(fake::events().size()==2,"pause/repeat invented a native source acknowledgement");
}
void epoch_reset() {
    publish(99,5*second);
    check(display()==PictureAdmission::completed,"initial epoch output missing");
    std::weak_ptr<const fake::World> old=fake::world;
    fake::world.reset();++fake::generation;
    fake::time_ns+=period;
    publish(1,second,2);
    check(old.expired(),"new visual owner retained a finished old scene for matching");
    check(display()==PictureAdmission::completed,"new epoch output missing");
    fake::expect_ack(2,token(1,2),true);
    check(fake::evaluations.back().time==second-period && fake::evaluations.back().generation==2,
          "new world epoch inherited the previous time or owner");
    reset_presentation();
    check(display()==PictureAdmission::no_work,"reset rendered an old world");
    fake::time_ns+=period;
    publish(2,second+period,2);
    check(display()==PictureAdmission::completed,"reset world did not recover");
    fake::expect_ack(3,token(2,2),true);
}
void resize() {
    publish(99);check(display()==PictureAdmission::completed,"initial output missing");
    const auto old=fake::evaluations.back().time;
    fake::time_ns+=4'000'000;
    resize_surface(1920,1080);
    check(display()==PictureAdmission::completed,"resized surface lost the current world");
    check(fake::evaluations.back().time>old && fake::events().size()==1,"resize lost time or fabricated a source receipt");
    check(fake::surface_configures==1 && fake::encoded_draws.front().viewport==std::array<unsigned,4>{240,0,1440,1080},
          "resized output used stale source viewport dimensions");
}
void resources() {
    fake::queue_empty=false;
    publish(99);
    for(unsigned output=0;output<12;++output) {
        fake::time_ns+=1'000'000;
        check(display()==PictureAdmission::completed,"bounded target ring could not make progress");
    }
    check(!fake::waited.empty(),"saturated ordinary queue never waited for actual completion");
    check(fake::events().size()==1,"ordinary queue pressure fabricated source acknowledgements");
    const auto prior=fake::textures.size();
    ps2::renderer::authored_scene::layout.store(2);
    ++fake::generation;fake::world.reset();
    publish(100,game_origin+period);
    check(display()==PictureAdmission::completed,"layout replacement did not progress through ordinary queue fences");
    check(fake::textures.size()<=prior+2,"layout replacement retained an unbounded target history");
    fake::expect_ack(2,token(100),true);
    // Texture release checks in the fake HAL reject both in-flight destruction
    // and reuse before the final queue consumer completes.
}
void visual_ownership() {
    publish(99);check(display()==PictureAdmission::completed,"initial world missing");
    const auto source_color=g_scene_texture.texture.color;
    const auto evaluated=fake::evaluations.size();
    fake::source_kind=fake::VisualSource::discrete;
    publish(100,game_origin+period);
    check(g_scene_texture.texture.color==source_color,"fixture failed to reuse the native surface");
    check(display()==PictureAdmission::completed,"explicit discrete owner did not present");
    check(fake::evaluations.size()==evaluated,"discrete image retained the previous world scene");
    fake::source_kind=fake::VisualSource::world;
    publish(101,game_origin+2*period);
    check(display()==PictureAdmission::completed && fake::evaluations.size()==evaluated+1,
          "world publication did not replace the discrete owner");
    fake::source_kind=fake::VisualSource::missing_world;
    bool rejected=false;
    try {publish(102,game_origin+3*period);}
    catch(const std::runtime_error &error) {
        rejected=std::string_view(error.what())=="native world surface has no visual owner publication";
    }
    check(rejected,"missing required world publication silently retained a stale scene");
}
void terminal(std::string_view scenario) {
    publish(99);
    if(scenario=="lose-on-submit")fake::lose_on_submit=true;
    else if(scenario=="lose-on-present")fake::lose_on_present=true;
    else if(scenario=="lose-on-acquire")fake::lose_on_acquire=true;
    else if(scenario=="lose-on-view")fake::lose_on_view=true;
    else if(scenario=="surface-error")fake::present_status=At1HalStatus_Error;
    else if(scenario=="lose-on-oldest-fence") {
        fake::queue_empty=false;
        for(unsigned n=0;n<LiveSubmissions::limit();++n)
            g_live_submissions.submit(reinterpret_cast<At1HalCommandBuffer>(12));
        fake::lose_on_oldest_fence=true;
    } else throw std::runtime_error("unknown terminal case");
    (void)display();
    throw std::runtime_error("terminal presentation error returned to the game");
}
}

int main(int argc,char **argv) {
    const std::string_view scenario=argc>1 ? argv[1] : "ack";
    try {
        fixture::initialize();
        if(scenario=="ack")fixture::ack();
        else if(scenario=="acquire-retry")fixture::acquire_retry();
        else if(scenario=="replace-unseen")fixture::replace_unseen();
        else if(scenario=="surface-outdated")fixture::recovery(At1HalStatus_Outdated);
        else if(scenario=="surface-lost")fixture::recovery(At1HalStatus_SurfaceLost);
        else if(scenario=="hz70")fixture::cadence(70);
        else if(scenario=="hz170")fixture::cadence(170);
        else if(scenario=="stall-pause")fixture::stall_pause();
        else if(scenario=="epoch-reset")fixture::epoch_reset();
        else if(scenario=="resize")fixture::resize();
        else if(scenario=="resources")fixture::resources();
        else if(scenario=="visual-ownership")fixture::visual_ownership();
        else if(scenario=="composite-content")fixture::composite_content();
        else fixture::terminal(scenario);
        fixture::cleanup();
        std::printf("visual presentation %.*s: PASS (%d assertions)\n",int(scenario.size()),scenario.data(),int(fake::checks.load()));
        return 0;
    } catch(const std::exception &error) {
        std::fprintf(stderr,"visual presentation %.*s: FAIL: %s\n",int(scenario.size()),scenario.data(),error.what());
        // Avoid teardown through deliberately unfinished fake GPU work after a
        // failed assertion; report that assertion as the only test failure.
        std::_Exit(2);
    }
}
