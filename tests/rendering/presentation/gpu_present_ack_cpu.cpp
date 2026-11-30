// CPU fake C API; draw recording alone is stubbed by test_gpu_present_ack.py.
// Real present(), post job/worker/drain and async capture block are compiled.
#include "hwdraw.hpp"
namespace fake {
int display_calls = 0,drain_calls = 0;
bool scene_promoted=false,native_texture_without_motion=false;
std::uint64_t encounter_field{};
ps2::gs::gpu::hw::SceneColorTarget encounter_target{};
bool stage_scene(std::uint64_t);
ps2::gs::gpu::hw::SceneMotionFrame take_scene(std::uint64_t,std::uint64_t);
}
#include "gpu_present_scopes.cpp"
#include <functional>
#include <stdexcept>

namespace fake {
int checks = 0;
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
struct Ack {
    std::uint64_t frame;
    bool success;
    bool source_viewport_matches=true;
    desktop_input::GeometryReceipt geometry;
};
std::mutex mutex;
std::condition_variable cv;
std::vector<Ack> acks;
unsigned overlay_allocated=0, overlay_released=0;
bool fail_overlay_group=false, fail_overlay_validation=false;
template<class Handle> Handle overlay_resource() {
    return reinterpret_cast<Handle>(std::uintptr_t(1000+ ++overlay_allocated));
}
template<class Handle> void release_overlay(Handle handle) {
    check(reinterpret_cast<std::uintptr_t>(handle)>1000,"released an invalid overlay resource");
    ++overlay_released;
}
bool block = false, inside_present = false, release = false;
int presents = 0, texture_releases = 0, view_releases = 0, acquisitions = 0, submissions = 0;
// Hold only the optional command encoder handed to Finish. Canonical
// command buffers stay independent and their queue/ACKs remain observable.
struct OptionalFinish {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread::id render_owner;
    WGPUCommandEncoder encoder{};
    unsigned entered{}, finished{}, released{}, queued{}, wakes{};
    bool allowed{};
} optional_finish;
struct ParallelFinish {
    std::mutex mutex;
    std::condition_variable cv;
    std::array<WGPUCommandEncoder,3> encoders{};
    unsigned entered{}, allowed{}, finished{}, disposed{}, commands_disposed{}, fail{};
} parallel_finish;
struct NativeFinish {
    std::mutex mutex;
    std::condition_variable cv;
    WGPUCommandEncoder encoder{};
    bool entered{},released{};
} native_finish;
std::size_t world_pending_draws{};
std::uintptr_t encoder_id=20000;
bool queue_empty = true;
bool trace_present_completion=false;
std::vector<std::string_view> present_completion_steps;
WGPUSubmissionIndex poll_completed_index{};
std::vector<WGPUSubmissionIndex> waited;
struct WorkDone { WGPUSubmissionIndex index; WGPUQueueWorkDoneCallbackInfo callback; };
std::vector<WorkDone> completion;
void complete_work(WGPUSubmissionIndex through) {
    while (!completion.empty() && completion.front().index<=through) {
        const auto cb=completion.front().callback;
        completion.erase(completion.begin());
        cb.callback(WGPUQueueWorkDoneStatus_Success,{},cb.userdata1,cb.userdata2);
    }
}
bool outstanding_image = false;
WGPUSurfaceGetCurrentTextureStatus acquire = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
WGPUStatus present_status = WGPUStatus_Success;
bool missing_texture = false, missing_view = false;
std::function<void()> after_acquire;
bool lose_on_submit = false, lose_on_present = false;
bool lose_on_acquire = false, lose_on_view = false;
bool lose_on_oldest_fence = false;
std::uint64_t expected_window_frame=0;bool expected_window_receipt=false,window_ack_valid=true;
at1::window_ui::Layer expected_window_layer=at1::window_ui::Layer::modal;
struct Draw {
    WGPUBindGroup group{};
    std::array<unsigned,4> viewport{},scissor{};
    unsigned vertices{},instances{},first_instance{};
};
Draw current_draw;
std::vector<Draw> encoded_draws;
std::uint64_t latest_ee_frame = 0;
WGPUTexture texture = reinterpret_cast<WGPUTexture>(2);
WGPUTextureView target = reinterpret_cast<WGPUTextureView>(3);
std::vector<Ack> events() { std::lock_guard lock(mutex); return acks; }
void expect_ack(std::size_t count, std::uint64_t frame, bool success, bool source_viewport_matches=true) {
    auto values = events();
    check(values.size() == count, "expected exactly one acknowledgement per tracked present");
    check(values.back().frame == frame && values.back().success == success, "ack frame/status mismatch");
    check(values.back().source_viewport_matches==source_viewport_matches,"ack viewport mismatch");
}
}

namespace ps2 {
Options g_options;
std::uint32_t video_options() { return 0; }
std::uint64_t frame_count() { return fake::latest_ee_frame; }
}
namespace ps2::gs::gpu::hw {
bool g_memlog = false;
// Retained redraws query the hardware owner even with the PC scene off.
// The fixture only supplies sealed pictures; it queues no native scene work.
std::size_t pending_world_draws() {return fake::world_pending_draws;}
bool scene_pending() { return false; }
void scene_reset(bool) {} // no native scene state in this presentation-only fixture
// Hardware allocation is a controlled boundary here. Execute each requested
// create/bind callback and preserve its refusal instead of inventing success.
bool try_motion_allocation(const std::function<bool()> &allocate) { return allocate(); }
void scene_dialogue_retire() {}
void scene_motion_capture(bool) noexcept {}
void scene_motion_audit(std::uint64_t) noexcept {}
std::uint64_t scene_encounter_field(SceneColorTarget bank) {
    return bank==fake::encounter_target ? fake::encounter_field : 0;
}
void scene_submitted() { std::abort(); }
void memlog_report(void *, void *, std::uint64_t) { std::abort(); }
}
namespace ps2::gs { std::uint64_t input_source_frame() noexcept {return 1;} }
namespace ps2 {
void native_pointer_presented(std::uint64_t frame, bool success) {
    native_pointer_presented(frame,success,true);
}
void native_pointer_presented(std::uint64_t frame, bool success, bool source_viewport_matches) {
    native_pointer_presented(frame,success,source_viewport_matches,{},{});
}
void native_pointer_presented(std::uint64_t frame,bool success,bool source_viewport_matches,
                              const ::at1::dialogue_scene::Receipt &side) {
    native_pointer_presented(frame,success,source_viewport_matches,side,{});
}
void native_pointer_presented(std::uint64_t frame,bool success,bool source_viewport_matches,
                              const ::at1::dialogue_scene::Receipt &side,desktop_input::GeometryReceipt geometry) {
    if (side) std::abort(); // the synthetic pictures carry no side dialogue
    std::lock_guard lock(fake::mutex);
    if (fake::inside_present) std::abort(); // an ack before surfacePresent returns is invalid
    if(frame==fake::expected_window_frame)
        fake::window_ack_valid=at1::window_ui::presented(frame,at1::window_ui::display().revision,77,fake::expected_window_layer)==fake::expected_window_receipt;
    fake::acks.push_back({frame,success,source_viewport_matches,std::move(geometry)});
    if (fake::lose_on_submit || fake::lose_on_present || fake::lose_on_acquire || fake::lose_on_view ||
        fake::lose_on_oldest_fence || fake::present_status==WGPUStatus_Error)
        std::fprintf(stderr, "terminal source ACK %llu %d\n", static_cast<unsigned long long>(frame), int(success));
}
}

extern "C" {
void wgpuSurfaceGetCurrentTexture(WGPUSurface, WGPUSurfaceTexture *out) {
    fake::check(!fake::outstanding_image, "next acquire while previous image is outstanding");
    ++fake::acquisitions;
    out->status = fake::acquire;
    out->texture = fake::missing_texture ? nullptr : fake::texture;
    fake::outstanding_image = out->texture && (out->status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                                               out->status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal);
    if (fake::lose_on_acquire)
        ps2::gs::gpu::on_device_lost(nullptr, WGPUDeviceLostReason_Unknown, {}, nullptr, nullptr);
    if (auto callback=std::exchange(fake::after_acquire,{})) callback();
}
WGPUTextureView wgpuTextureCreateView(WGPUTexture texture, const WGPUTextureViewDescriptor *) {
    fake::check(!fake::lose_on_acquire, "texture-view creation after terminal acquire callback");
    fake::check(texture != nullptr, "creating a view without an acquired texture");
    if (fake::lose_on_view) {
        ps2::gs::gpu::on_device_lost(nullptr, WGPUDeviceLostReason_Unknown, {}, nullptr, nullptr);
        return nullptr;
    }
    return fake::missing_view ? nullptr : fake::target;
}
WGPUStatus wgpuSurfacePresent(WGPUSurface) {
    std::unique_lock lock(fake::mutex);
    fake::inside_present = true;
    fake::cv.notify_all();
    if (fake::block) fake::cv.wait(lock, [] { return fake::release; });
    fake::check(fake::outstanding_image, "present without an admitted acquired image");
    fake::outstanding_image = false;
    ++fake::presents;
    if (fake::trace_present_completion) fake::present_completion_steps.push_back("present");
    fake::inside_present = false;
    if (fake::lose_on_present)
        ps2::gs::gpu::on_device_lost(nullptr, WGPUDeviceLostReason_Unknown, {}, nullptr, nullptr);
    return fake::present_status;
}
void wgpuSurfaceConfigure(WGPUSurface, const WGPUSurfaceConfiguration *) {}
void wgpuTextureViewRelease(WGPUTextureView) { ++fake::view_releases; }
void wgpuBindGroupAddRef(WGPUBindGroup) {}
void wgpuBindGroupRelease(WGPUBindGroup handle) { if (reinterpret_cast<std::uintptr_t>(handle)>1000) fake::release_overlay(handle); }
void wgpuBindGroupLayoutRelease(WGPUBindGroupLayout handle) { fake::release_overlay(handle); }
void wgpuComputePipelineRelease(WGPUComputePipeline) { std::abort(); }
void wgpuRenderPipelineRelease(WGPURenderPipeline handle) { fake::release_overlay(handle); }
void wgpuDeviceAddRef(WGPUDevice) {}
void wgpuDeviceRelease(WGPUDevice) {}
bool scene_texture_fixture(WGPUTexture);
void wgpuTextureRelease(WGPUTexture texture) {
    if (scene_texture_fixture(texture)) return;
    fake::check(!fake::lose_on_view && fake::present_status!=WGPUStatus_Error, "invalid post-error discard crossed the C ABI");
    // A failed view is an explicit discard in this fixture; a successful view
    // must reach native present, not be abandoned by a late cap veto.
    fake::check(!fake::outstanding_image || fake::missing_view, "acquired image released without present/discard");
    fake::outstanding_image = false;
    ++fake::texture_releases;
    if (fake::trace_present_completion) fake::present_completion_steps.push_back("release");
}
void wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer, std::uint64_t, const void *, std::size_t) {}
WGPUCommandEncoder wgpuDeviceCreateCommandEncoder(WGPUDevice, const WGPUCommandEncoderDescriptor *) {
    return reinterpret_cast<WGPUCommandEncoder>(++fake::encoder_id);
}
WGPUCommandBuffer wgpuCommandEncoderFinish(WGPUCommandEncoder enc, const WGPUCommandBufferDescriptor *) {
    {
        auto &f=fake::parallel_finish;
        std::unique_lock lock(f.mutex);
        if (const auto at=std::ranges::find(f.encoders,enc); enc && at!=f.encoders.end()) {
            const unsigned bit=1u<<(at-f.encoders.begin());
            f.entered|=bit;
            f.cv.notify_all();
            if (!f.cv.wait_for(lock,std::chrono::seconds(5),[&]{return f.allowed&bit;})) std::abort();
            f.finished|=bit;
            f.cv.notify_all();
            return f.fail&bit ? nullptr : reinterpret_cast<WGPUCommandBuffer>(enc);
        }
    }
    {
        auto &gate=fake::native_finish;
        std::unique_lock lock(gate.mutex);
        if (gate.encoder && gate.encoder==enc) {
            gate.entered=true;
            gate.cv.notify_all();
            gate.cv.wait(lock,[&]{return gate.released;});
            gate.encoder=nullptr;
        }
    }
    auto &f=fake::optional_finish;
    std::unique_lock lock(f.mutex);
    if (f.encoder && f.encoder==enc) {
        if (std::this_thread::get_id()==f.render_owner) throw std::runtime_error("DX12 optional finish blocked the render owner");
        ++f.entered;
        f.cv.notify_all();
        if (!f.cv.wait_for(lock,std::chrono::seconds(5),[&] { return f.allowed; })) std::abort();
        ++f.finished;
        f.cv.notify_all();
        return reinterpret_cast<WGPUCommandBuffer>(enc);
    }
    return reinterpret_cast<WGPUCommandBuffer>(12);
}
WGPURenderPassEncoder wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder,const WGPURenderPassDescriptor *) {
    using namespace fake;
    current_draw={};encoded_draws.clear();
    current_draw.scissor={0,0,ps2::gs::gpu::g_surface_width,ps2::gs::gpu::g_surface_height};
    return reinterpret_cast<WGPURenderPassEncoder>(13);
}
void wgpuRenderPassEncoderSetViewport(WGPURenderPassEncoder,float x,float y,float w,float h,float,float) {
    fake::current_draw.viewport={unsigned(x),unsigned(y),unsigned(w),unsigned(h)};
}
void wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder,std::uint32_t x,std::uint32_t y,std::uint32_t w,std::uint32_t h) {
    fake::current_draw.scissor={x,y,w,h};
}
void wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder,WGPURenderPipeline) {}
void wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder,std::uint32_t,WGPUBindGroup group,std::size_t,const std::uint32_t *) {
    fake::current_draw.group=group;
}
void wgpuRenderPassEncoderDraw(WGPURenderPassEncoder,std::uint32_t n,std::uint32_t count,std::uint32_t,std::uint32_t first_instance) {
    auto &draw=fake::current_draw;draw.vertices=n;draw.instances=count;draw.first_instance=first_instance;
    fake::encoded_draws.push_back(draw);
}
void wgpuRenderPassEncoderEnd(WGPURenderPassEncoder) {}
void wgpuRenderPassEncoderRelease(WGPURenderPassEncoder) {}

void wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder,const WGPUTexelCopyTextureInfo *,
                                           const WGPUTexelCopyBufferInfo *,const WGPUExtent3D *) { std::abort(); }
void wgpuQueueSubmit(WGPUQueue, std::size_t, const WGPUCommandBuffer *) { ++fake::submissions; }
WGPUSubmissionIndex wgpuQueueSubmitForIndex(WGPUQueue queue, std::size_t count, const WGPUCommandBuffer *commands) {
    if (count && commands[0]!=reinterpret_cast<WGPUCommandBuffer>(12)) {
        auto &f=fake::optional_finish;
        std::lock_guard lock(f.mutex);
        fake::check(std::this_thread::get_id()==f.render_owner,"finish-only worker submitted optional GPU work");
        ++f.queued;
    }
    wgpuQueueSubmit(queue, count, commands);
    if (fake::lose_on_submit)
        ps2::gs::gpu::on_device_lost(nullptr, WGPUDeviceLostReason_Unknown, {}, nullptr, nullptr);
    return WGPUSubmissionIndex(fake::submissions);
}
void wgpuCommandBufferRelease(WGPUCommandBuffer cmd) {
    if (cmd==reinterpret_cast<WGPUCommandBuffer>(12)) return;
    {
        auto &f=fake::parallel_finish;
        std::lock_guard lock(f.mutex);
        const auto at=std::ranges::find(f.encoders,reinterpret_cast<WGPUCommandEncoder>(cmd));
        if (cmd && at!=f.encoders.end()) {
            f.commands_disposed|=1u<<(at-f.encoders.begin());
            f.cv.notify_all();
            return;
        }
    }
    auto &f=fake::optional_finish;
    std::lock_guard lock(f.mutex);
    ++f.released;
    f.cv.notify_all();
}
void wgpuCommandEncoderRelease(WGPUCommandEncoder enc) {
    auto &f=fake::parallel_finish;
    std::lock_guard lock(f.mutex);
    const auto at=std::ranges::find(f.encoders,enc);
    if (enc && at!=f.encoders.end()) {
        f.disposed|=1u<<(at-f.encoders.begin());
        f.cv.notify_all();
    }
}
WGPUFuture wgpuQueueOnSubmittedWorkDone(WGPUQueue, WGPUQueueWorkDoneCallbackInfo callback) {
    fake::completion.push_back({WGPUSubmissionIndex(fake::submissions),callback});
    return {};
}
WGPUBool wgpuDevicePoll(WGPUDevice, WGPUBool sync, const WGPUSubmissionIndex *index) {
    if (sync && index) fake::waited.push_back(*index);
    if (sync && index && fake::lose_on_oldest_fence) {
        fake::check(!fake::acquisitions,"surface acquired before oldest-fence wait");
        ps2::gs::gpu::on_device_lost(nullptr, WGPUDeviceLostReason_Unknown, {}, nullptr, nullptr);
        return false;
    }
    if (fake::trace_present_completion) {
        fake::check(!sync && !index,"optional completion poll blocked on a queue fence");
        fake::present_completion_steps.push_back("poll");
    }
    // The recording stand-in never emits a dependent prefix under acquire.
    // A routine completion poll is not required to make a real surface ACK.
    fake::check(!fake::outstanding_image || sync, "opportunistic poll before acquired image presented");
    if (fake::queue_empty || (sync && !index)) fake::complete_work(fake::submissions);
    else if (sync && index) fake::complete_work(*index);
    else if (fake::poll_completed_index) fake::complete_work(std::exchange(fake::poll_completed_index,0));
    return fake::queue_empty;
}
WGPUFuture wgpuBufferMapAsync(WGPUBuffer, WGPUMapMode, std::size_t, std::size_t, WGPUBufferMapCallbackInfo) { std::abort(); }
const void *wgpuBufferGetConstMappedRange(WGPUBuffer, std::size_t, std::size_t) { std::abort(); }
void wgpuBufferUnmap(WGPUBuffer) { std::abort(); }
// The static isolated-replay owner's destructor is linked even when the fixture
// never allocates replay resources.
void wgpuBufferRelease(WGPUBuffer handle) { fake::release_overlay(handle); }
// GCC sanitizer metadata may retain the unused mip compiler worker thunk.
WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice, const WGPUComputePipelineDescriptor *) { std::abort(); }
void wgpuShaderModuleRelease(WGPUShaderModule handle) { fake::release_overlay(handle); }
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *) { return fake::overlay_resource<WGPUBuffer>(); }
WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice,const WGPUShaderModuleDescriptor *) { return fake::overlay_resource<WGPUShaderModule>(); }
WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice,const WGPURenderPipelineDescriptor *) {
    return fake::overlay_resource<WGPURenderPipeline>();
}
WGPUBindGroupLayout wgpuDeviceCreateBindGroupLayout(WGPUDevice,const WGPUBindGroupLayoutDescriptor *) { return fake::overlay_resource<WGPUBindGroupLayout>(); }
WGPUPipelineLayout wgpuDeviceCreatePipelineLayout(WGPUDevice,const WGPUPipelineLayoutDescriptor *) { return fake::overlay_resource<WGPUPipelineLayout>(); }
void wgpuPipelineLayoutRelease(WGPUPipelineLayout handle) { fake::release_overlay(handle); }
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice,const WGPUBindGroupDescriptor *) {
    return fake::fail_overlay_group ? nullptr : fake::overlay_resource<WGPUBindGroup>();
}
void wgpuDevicePushErrorScope(WGPUDevice,WGPUErrorFilter) {}
WGPUFuture wgpuDevicePopErrorScope(WGPUDevice,WGPUPopErrorScopeCallbackInfo info) {
    const auto fail=std::exchange(fake::fail_overlay_validation,false);
    info.callback(WGPUPopErrorScopeStatus_Success,fail ? WGPUErrorType_Validation : WGPUErrorType_NoError,{},info.userdata1,info.userdata2);
    return {};
}
void wgpuDeviceDestroy(WGPUDevice) { std::abort(); }
void wgpuInstanceProcessEvents(WGPUInstance) {}

}

#include "gpu_present_slow_fixture.hpp"

void verify_parallel_finish() {
    using namespace ps2::gs::gpu;
    using namespace std::chrono_literals;
    using fake::check;
    const motion::FinishCost previous{1000,1000};
    check(motion::FinishCost{750,1000}.cheaper_than(previous) &&
          motion::FinishCost{1000,750}.cheaper_than(previous),"materially cheaper work did not reset its cost class");
    check(!motion::FinishCost{750,1500}.cheaper_than(previous) &&
          !motion::FinishCost{1500,750}.cheaper_than(previous) &&
          !motion::FinishCost{900,900}.cheaper_than(previous),"mixed or insignificant cost change bypassed overrun backoff");
    setenv("AT1_MOTION_PARALLEL_FINISH_QA","1",1);
    motion::OptionalFinish finish;
    check(finish.start(false)==1,"ordinary optional work uses one Finish lane");
    check(finish.start(motion::parallel_finish_enabled())==3,"held work can expand to three Finish lanes");
    check(finish.start(false)==1,"ordinary optional work still receives one encoder after held work");
    fake::optional_finish.render_owner=std::this_thread::get_id();
    g_live_submissions.bind_queue();
    auto &gate=fake::parallel_finish;
    const auto wait=[&](const unsigned &mask,unsigned expected) {
        std::unique_lock lock(gate.mutex);
        check(gate.cv.wait_for(lock,2s,[&]{return mask==expected;}),"Finish lane watchdog");
    };
    const auto until=[&](auto ready) {
        const auto bound=std::chrono::system_clock::now()+2s;
        while (!ready() && std::chrono::system_clock::now()<bound) std::this_thread::yield();
        check(ready(),"whole Finish ticket never became ready or idle");
    };
    for (unsigned scenario=0;scenario<3;++scenario) {
        const auto begin=TestClock::time_point(100s+std::chrono::seconds(scenario));
        const motion::FinishKey key{g_live_submissions.epoch,21,23,begin+1ms,begin+20ms,1};
        fake::time_ns=begin.time_since_epoch().count();
        SceneMotionOutput::Recording recording;
        {
            std::lock_guard lock(gate.mutex);
            gate.entered=gate.allowed=gate.finished=gate.disposed=gate.commands_disposed=0;
            gate.fail=scenario==1 ? 2u : 0u;
            for (unsigned i=0;i<3;++i) {
                gate.encoders[i]=reinterpret_cast<WGPUCommandEncoder>(std::uintptr_t(30100+scenario*3+i));
                recording.encoders[i].reset(gate.encoders[i]);
            }
        }
        auto bank=std::make_shared<int>(1);
        const std::weak_ptr<int> held=bank;
        recording.target=SceneMotionOutput::Lease(bank,nullptr);
        bank.reset();
        recording.receipt={1,1}; recording.count=3;
        const auto submissions=fake::submissions;
        finish.enqueue(key,{640*448,120},begin,std::move(recording));
        wait(gate.entered,7);
        if (scenario==2) {
            fake::time_ns=key.expires.time_since_epoch().count();
            finish.cancel(key.expires);
        }
        for (unsigned mask:{4u,6u,7u}) {
            {
                std::lock_guard lock(gate.mutex);
                gate.allowed=mask;
                gate.cv.notify_all();
            }
            wait(gate.disposed,mask);
            if (mask!=7)
                check(!held.expired() && !finish.idle() && !finish.ready_to_submit(key) && !finish.take(key),
                      "partial or expired Finish released a bank or exposed a prefix");
        }
        if (!scenario) {
            until([&]{return finish.ready_to_submit(key);});
            auto stale=key; ++stale.epoch;
            check(!finish.take(stale),"another epoch took a finished pose");
            const auto result=finish.take(key);
            check(result && result.count==3 && fake::submissions==submissions,"Finish workers submitted or lost a chunk");
            std::array<WGPUCommandBuffer,3> ordered{};
            for (unsigned i=0;i<3;++i) {
                ordered[i]=result.commands[i].get();
                check(ordered[i]==reinterpret_cast<WGPUCommandBuffer>(gate.encoders[i]),
                      "reverse completion changed queue order");
            }
            const auto index=g_live_submissions.submit(std::span(ordered),"motion-draw",key.after);
            check(index && fake::submissions==submissions+1 && g_live_submissions.size==1,
                  "three ordered chunks must cost one queue fence and credit");
        } else {
            until([&]{return finish.idle();});
            check(!finish.ready_to_submit(key) && !finish.take(key) && fake::submissions==submissions,
                  "failed or expired Finish submitted a partial batch");
        }
        wait(gate.commands_disposed,scenario==1 ? 5u : 7u);
        check(held.expired(),"disposed ticket retained its target lease");
    }
    fake::time_ns=0;
    std::puts("Parallel Finish: reverse retirement, atomic submit, partial failure and expiry PASS");
}

int main(int argc, char **argv) {
    using namespace ps2::gs::gpu;
    using fake::check;
    try {
        // Surface policy uses the real production selector, not a fixture enum.
        WGPUPresentMode fallback_modes[]={WGPUPresentMode_FifoRelaxed,WGPUPresentMode_Immediate,WGPUPresentMode_Fifo};
        WGPUPresentMode mailbox_modes[]={WGPUPresentMode_Fifo,WGPUPresentMode_Mailbox};
        WGPUSurfaceCapabilities fallback=WGPU_SURFACE_CAPABILITIES_INIT;
        fallback.presentModes=fallback_modes;fallback.presentModeCount=3;
        auto mailbox=fallback;mailbox.presentModes=mailbox_modes;mailbox.presentModeCount=2;
        auto tearing=fallback;tearing.presentModeCount=2;
        check(choose_surface_mode(fallback,0,true)==WGPUPresentMode_Fifo,"Auto must not select tearing");
        check(choose_surface_mode(mailbox,0,false)==WGPUPresentMode_Mailbox,"Auto prefers offered Mailbox");
        check(choose_surface_mode(fallback,3,false)==WGPUPresentMode_Immediate &&
              choose_surface_mode(fallback,4,false)==WGPUPresentMode_FifoRelaxed,"explicit offered modes are honored");
        check(choose_surface_mode(fallback,2,true)==WGPUPresentMode_Fifo &&
              choose_surface_mode(fallback,2,false)==WGPUPresentMode_Undefined,"boot fallback differs from unsupported live preview");
        check(choose_surface_mode(tearing,0,true)==WGPUPresentMode_Undefined,"Auto refuses tearing-only capabilities");
        // Saturated queue never reuses a still-pending slot. Polling a specific
        // fence may leave newer work pending; wraparound keeps FIFO order.
        LiveSubmissions busy;
        fake::queue_empty = false;
        const auto start = fake::submissions;
        for (unsigned i=0; i<LiveSubmissions::limit()+3; ++i) {
            busy.admit(); busy.submit(reinterpret_cast<WGPUCommandBuffer>(12)); busy.poll();
        }
        check(busy.size == LiveSubmissions::limit(), "in-flight queue was not bounded");
        check(fake::waited == std::vector<WGPUSubmissionIndex>{unsigned(start+1),unsigned(start+2),unsigned(start+3)},
              "queue throttling must wait for the oldest indexed submit only");
        check(busy.completed==fake::waited.back() && busy.completed<busy.last,
              "an indexed blocking wait completes that fence, not a later pending source");
        fake::queue_empty = true;
        busy.poll(); busy.admit();
        check(!busy.size && fake::waited.size()==3,"empty poll must retire the window without a blocking wait");

        fake::queue_empty=false;
        const auto command=reinterpret_cast<WGPUCommandBuffer>(12);
        busy.bind_queue();
        const auto first=busy.submit(command);
        busy.submit(command);
        fake::complete_work(first); busy.poll();
        check(busy.completed==first && busy.size==1,"exact callback did not retire a busy queue's completed prefix");
        busy.admit();
        check(fake::waited.size()==3,"confirmed completion did not restore submission credit");
        const auto abandoned=busy.last;
        busy.bind_queue();
        const auto current=busy.submit(command);
        fake::complete_work(abandoned); busy.poll();
        check(busy.completed==0 && busy.size==1,"abandoned queue epoch retired a live credit");
        fake::complete_work(current); busy.poll();
        check(busy.completed==current && !busy.size,"current queue epoch did not complete");
        fake::queue_empty=true;
        g_surface = reinterpret_cast<WGPUSurface>(1);
        g_surface_width = 1280; g_surface_height = 720;
        g_video_limits.maxTextureDimension2D = 16384;
        DisplaySource src{0, 640, 0, 0, 0, 640, 448, false, {}};
        if (argc > 1) {
            if (std::string_view(argv[1]) == "retained-visibility") {
                check(argc==3,"retained visibility backend missing");
                verify_retained_visibility(src,argv[2]); return 0;
            }
            if (std::string_view(argv[1]) == "field-history") { verify_field_history(src); return 0; }
            if (std::string_view(argv[1]) == "clocked-originals") { verify_clocked_originals(src); return 0; }
            if (std::string_view(argv[1]) == "canonical-worker-turn") {
                constexpr std::uint64_t frame = 140;
                static std::atomic<unsigned> wakes{};
                auto &edge = host_presentation::source_edge;
                g_shader_backend = "dx12";
                check(post::mode() == 2, "canonical worker turn needs DX12 submit mode");
                set_scheduled_presentation(true, +[] { ++wakes; });
                set_scheduled_surface_visible(true);
                host_presentation::boundary.configure(0);
                edge.defer(frame); // seal early, before this source can present
                auto &worker = fake::native_finish;
                worker.encoder = reinterpret_cast<WGPUCommandEncoder>(11);
                check(present(src, frame), "early source was not retained");
                {
                    std::unique_lock lock(worker.mutex);
                    check(worker.cv.wait_for(lock, std::chrono::seconds(3), [&] { return worker.entered; }),
                          "the worker did not begin finishing the early source");
                }
                check(edge.release(frame) && edge.eligible(frame + 1), "the source turns were not eligible");
                const auto drains = fake::drain_calls;
                const auto admission = present_scheduled_picture(false, false);
                check(admission == PictureAdmission::pending && fake::drain_calls == drains,
                      "due canonical present drained a busy worker before GS ingress");
                check(hold_for_canonical_present() && !scheduled_picture_available() &&
                      pending_original_frame() == frame && fake::acquisitions == 0 && fake::events().empty(),
                      "worker turn allowed a successor or acquired before the handoff");
                {
                    std::lock_guard lock(worker.mutex);
                    worker.released = true;
                    worker.cv.notify_all();
                }
                post::drain();
                const auto wake_deadline = std::chrono::high_resolution_clock::now() + std::chrono::seconds(3);
                while (!wakes && std::chrono::high_resolution_clock::now() < wake_deadline) std::this_thread::yield();
                check(wakes && hold_for_canonical_present() && scheduled_picture_available(),
                      "worker release did not wake the exact source before its successor");
                check(present_scheduled_picture(false, false) == PictureAdmission::pending,
                      "the due source did not consume its reserved turn");
                post::drain();
                fake::expect_ack(1, frame, true);
                check(!hold_for_canonical_present() && !pending_original_frame(),
                      "the completed source held another turn");
                set_scheduled_presentation(false);
                std::puts("canonical worker turn: nonblocking ingress, wake, exact ACK PASS");
                return 0;
            }
            if (std::string_view(argv[1]) == "held-transport") { verify_held_transport(src); return 0; }
            if (std::string_view(argv[1]) == "held-chain") {
                check(argc==5,"held chain arguments missing");
                verify_held_chain(src,unsigned(std::atoi(argv[2])),std::atoi(argv[3])!=0,std::atoi(argv[4])!=0);return 0;
            }
            if (std::string_view(argv[1]) == "held-prequeue") { verify_held_transport(src,HeldPreparation::prequeue); return 0; }
            if (std::string_view(argv[1]) == "held-prequeue-short") { verify_held_transport(src,HeldPreparation::short_runway); return 0; }
            if (std::string_view(argv[1]) == "held-producer-pressure") { verify_held_transport(src,HeldPreparation::producer_pressure); return 0; }
            if (std::string_view(argv[1]) == "held-native-pressure") { verify_held_transport(src,HeldPreparation::native_pressure); return 0; }
            if (std::string_view(argv[1]) == "held-source-pressure") { verify_held_transport(src,HeldPreparation::held_source_pressure); return 0; }
            if (std::string_view(argv[1]) == "held-source-room") { verify_held_transport(src,HeldPreparation::held_source_room); return 0; }
            if (std::string_view(argv[1]) == "held-prequeue-owner") { verify_held_transport(src,HeldPreparation::native_owner); return 0; }
            if (std::string_view(argv[1]) == "reserve-h") { verify_held_transport(src,HeldPreparation::reserve_h); return 0; }
            if (std::string_view(argv[1]) == "reserve-h-retry") { verify_held_transport(src,HeldPreparation::reserve_h_retry); return 0; }
            if (std::string_view(argv[1]) == "reserve-h-overlay") { verify_held_transport(src,HeldPreparation::reserve_h_overlay); return 0; }
            if (std::string_view(argv[1]) == "reserve-no-h") { verify_held_transport(src,HeldPreparation::reserve_no_h); return 0; }
            if (std::string_view(argv[1]) == "reserve-no-b") { verify_held_transport(src,HeldPreparation::reserve_no_b); return 0; }
            if (std::string_view(argv[1]) == "reserve-native-pressure") { verify_held_transport(src,HeldPreparation::reserve_native_pressure); return 0; }
            if (std::string_view(argv[1]) == "runtime-motion") {
                check(argc==3,"runtime motion scenario missing");
                verify_runtime_motion(src,argv[2]); return 0;
            }
            if (std::string_view(argv[1]) == "slow-motion") {
                verify_slow_schedule(src,argc>2 ? argv[2] : ""); return 0;
            }
            if (std::string_view(argv[1]) == "optional-finish") { verify_optional_finish(src); return 0; }
            if (std::string_view(argv[1]) == "default-held-parallel" && argc==4) {
                g_shader_backend=argv[2];
                fake::check(!motion::parallel_finish_enabled(),"ordinary source enabled held parallel Finish");
                fake::check(motion::parallel_finish_enabled(true)==(std::string_view(argv[3])=="1"),
                            "exact held scene reached the wrong submit mode");
                return 0;
            }
            if (std::string_view(argv[1]) == "parallel-finish") { verify_parallel_finish(); return 0; }
            const bool clocked_fused=std::string_view(argv[1])=="clocked-fused";
            if (clocked_fused || std::string_view(argv[1])=="motion-no-candidate") {
                constexpr std::uint64_t frame=41;
                check(post::mode()==2,"expected finish/submit/present worker");
                g_shader_backend="dx12";
                set_scheduled_presentation(true);
                set_scheduled_surface_visible(true);
                host_presentation::set_interpolation_hz(clocked_fused ? 0 : 240);
                auto &edge=host_presentation::source_edge;
                edge.configure_motion(clocked_fused ? 0 : 240,0,clocked_fused);
                using namespace std::chrono;
                constexpr auto period=16'666'666ns;
                if (clocked_fused) {
                    host_presentation::boundary.configure(60);
                    fake::time_ns=duration_cast<nanoseconds>(10s).count();
                }
                const auto due=PresentationClock::now();
                edge.time_motion_source(edge.timing_epoch(),frame,due,period);
                if (clocked_fused)
                    check(edge.original_timing(frame).deadline==due,"zero-delay originals did not publish their exact edge");
                fake::native_texture_without_motion=true;
                const auto submitted=fake::submissions;
                check(present(src,frame),"opt-in canonical scene was not ingested");
                post::drain();
                // Run the actual fallback lane too so the count distinguishes
                // one fused submit from stage + an otherwise successful blit.
                if (scheduled_picture_needs_present()) {
                    (void)present_scheduled_picture(false,false);
                    post::drain();
                }
                fake::expect_ack(1,frame,true);
                std::printf("source operations: submits=%d acquired=%d presents=%d acks=%zu\n",
                    fake::submissions-submitted,fake::acquisitions,fake::presents,fake::events().size());
                finish_motion_output();
                check(fake::submissions==submitted+1 && fake::acquisitions==1 && fake::presents==1,
                      "ready immutable seal split source and display submission");
                if (clocked_fused) {
                    constexpr auto measured=16'641'921ns;
                    const auto epoch=edge.timing_epoch();
                    const auto second=due+measured;
                    fake::time_ns=second.time_since_epoch().count();
                    check(!host_presentation::boundary.ready(),"ordinary cap opened before its full interval");
                    edge.time_motion_source(epoch,frame+1,second,period);
                    check(present(src,frame+1),"second source rejected");
                    post::drain();
                    fake::expect_ack(2,frame+1,true);
                    check(fake::submissions==submitted+2,"exact second deadline did not use fusion");

                    const auto third=second+measured;
                    fake::time_ns=(third-1ns).time_since_epoch().count();
                    edge.time_motion_source(epoch,frame+2,third,period);
                    check(present(src,frame+2),"early source rejected");
                    post::drain();
                    check(scheduled_source_deadline()==third && fake::events().size()==2,
                          "fused and retained lanes disagreed on the early source");
                    fake::time_ns=third.time_since_epoch().count();
                    service_gpu_presentation(false); post::drain();
                    fake::expect_ack(3,frame+2,true);
                    check(fake::submissions==submitted+4 && fake::acquisitions==3,
                          "early source did not use exactly one stage and one surface submit");
                    std::puts("source lock: fused and retained exact deadline PASS");
                }
                return 0;
            }
            if (std::string_view(argv[1]) == "fatal-callback") {
                std::atexit([] { std::fputs("ran live-thread shutdown handlers\n",stderr); std::_Exit(37); });
                ::ps2::terminal_log::preserve = [](const char *line,std::size_t n) {
                    if (std::string_view(line,n).ends_with("bounded callback message\n")) {
                        std::fputs("host retained complete terminal line\n",stdout); std::fflush(stdout);
                    }
                };
                on_error(nullptr, WGPUErrorType_Validation, {"bounded callback message",WGPU_STRLEN}, nullptr, nullptr);
                std::_Exit(38);
            }
            // A returning native submit publishes terminal device loss before
            // either the sync owner or post worker can present its image.
            fake::lose_on_submit = std::string_view(argv[1]) == "lose-on-submit";
            fake::lose_on_present = std::string_view(argv[1]) == "lose-on-present";
            const std::string_view where=argv[1];
            fake::lose_on_acquire = where=="lose-on-retained-acquire" || where=="lose-on-acquire";
            fake::lose_on_view = where=="lose-on-retained-view" || where=="lose-on-view";
            if (where=="lose-on-oldest-fence") {
                fake::queue_empty=false;
                for (unsigned i=0;i<LiveSubmissions::limit();++i) { submit(); post::drain(); }
                fake::lose_on_oldest_fence=true;
            }
            if(where=="surface-error" || where=="retained-surface-error") fake::present_status=WGPUStatus_Error;
            const bool retained=where=="lose-on-retained-acquire" || where=="lose-on-retained-view" || where=="retained-surface-error";
            if (retained) set_scheduled_presentation(true);
            present(src, 99);
            post::drain();
            if (retained) present_again();
            throw std::runtime_error("native device loss did not terminate");
        }
        std::size_t expected = 0;
        if (post::enabled()) {
            // Surface present is blocked after handover, while the EE advances.
            constexpr std::uint64_t frame_a = (std::uint64_t{1} << 40) + 100;
            constexpr std::uint64_t frame_b = frame_a + 1;
            { std::lock_guard lock(fake::mutex); fake::block = true; fake::release = false; }
            fake::latest_ee_frame = frame_a;
            check(present(src, frame_a), "async GPU present must preserve handled=true");
            bool token_ok;
            {
                std::unique_lock lock(fake::mutex);
                check(fake::cv.wait_for(lock, std::chrono::seconds(3), [] { return fake::inside_present; }), "submit worker did not reach surface present");
                check(fake::acks.empty(), "async submission is not presentation");
                token_ok = post::g_state->job.present_frame == ps2::native_pointer_source_frame(frame_a);
                fake::latest_ee_frame = frame_b; // callback must not read this newer clock
                fake::release = true;
                fake::cv.notify_all();
            }
            post::drain();
            check(token_ok, "queued frame token was not captured with encoder/texture");
            fake::expect_ack(++expected, frame_a, true);
            check(post::g_state->job.present_frame == 0, "completed job retained a frame token");
            { std::lock_guard lock(fake::mutex); fake::block = false; }
            check(present(src, frame_b), "second async frame rejected");
            post::drain();
            fake::expect_ack(++expected, frame_b, true);
            // A normal upload reuses the same job, but must not re-ack frame B.
            submit(); post::drain();
            check(fake::events().size() == expected, "non-present submit replayed a completed frame");
        }
        for (auto status : {WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal,
                            WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal}) {
            fake::acquire = status;
            const auto frame = 200 + expected;
            check(present(src, frame), "successful present changed handled contract");
            post::drain();
            fake::expect_ack(++expected, frame, true);
        }
        for (auto status : {WGPUSurfaceGetCurrentTextureStatus_Timeout,
                            WGPUSurfaceGetCurrentTextureStatus_Outdated,
                            WGPUSurfaceGetCurrentTextureStatus_Lost,
                            WGPUSurfaceGetCurrentTextureStatus_Error,
                            static_cast<WGPUSurfaceGetCurrentTextureStatus>(WGPUSurfaceGetCurrentTextureStatus_Occluded)}) {
            fake::acquire = status;
            const int before = fake::presents;
            const auto frame = 300 + expected;
            check(present(src, frame), "acquire failure must remain handled=true, not CPU fallback");
            post::drain();
            fake::expect_ack(++expected, frame, false);
            check(fake::presents == before, "failed acquire reached surfacePresent");
        }
        fake::acquire = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
        for (bool no_texture : {true, false}) {
            fake::missing_texture = no_texture; fake::missing_view = !no_texture;
            const int before = fake::presents;
            const auto frame = 400 + expected;
            check(present(src, frame), "missing acquire resource changed handled bool");
            post::drain();
            fake::expect_ack(++expected, frame, false);
            check(fake::presents == before, "missing texture/view was acknowledged as shown");
        }
        fake::missing_texture = fake::missing_view = false;

        check(present(src), "legacy present(src) signature stopped working"); post::drain();
        check(fake::events().size() == expected, "zero/untracked frame produced an acknowledgement");
        const auto redraw_count = fake::presents;
        const bool redraw_completed = present_again();
        check(redraw_completed == !post::enabled(), "an idle retained redraw must enqueue in async modes, not report completion");
        post::drain();
        check(fake::presents == redraw_count + 1, "untracked overlay redraw stopped working");
        check(fake::events().size() == expected, "overlay redraw acknowledged a fresh snapshot");
        // Cap admission must precede acquire, after the previous async owner
        // drained. Capped sources retain compute/field work and exact false ACK.
        host_presentation::boundary.configure(1);
        const auto stats_before = host_presentation::boundary.snapshot();
        const auto presents_before = fake::presents;
        check(present(src, 800), "first capped-policy source not handled"); post::drain();
        fake::expect_ack(++expected, 800, true);
        const int acquire_before_cap = fake::acquisitions, submit_before_cap = fake::submissions;
        const int display_before_cap = fake::display_calls;
        const auto field_before_cap = g_field;
        check(present(src, 801), "capped source must still retire as handled"); post::drain();
        fake::expect_ack(++expected, 801, false);
        check(fake::acquisitions == acquire_before_cap && !fake::outstanding_image, "capped source acquired a swapchain image");
        check(fake::submissions == submit_before_cap + 1 && fake::display_calls == display_before_cap + 1,
              "capped source lost GPU compute submission");
        check(g_field == field_before_cap + 1 && g_have_previous == src.halved && g_last_width == src.width && g_last_height == src.height,
              "capped source lost field bookkeeping");
        check(fake::presents == presents_before + 1, "capped source reached native surfacePresent");
        const auto stats_after = host_presentation::boundary.snapshot();
        check(stats_after.presents == stats_before.presents + 1, "GPU success counter is not native completion count");
        check(stats_after.failed == stats_before.failed && stats_after.capped == stats_before.capped + 1, "cap is recorded separately from native failure");
        check(!present_again(), "capped menu redraw must remain dirty for retry");
        check(fake::acquisitions == acquire_before_cap && !fake::outstanding_image, "capped menu redraw acquired a swapchain image");
        check(fake::events().size() == expected, "capped redraw acknowledged an unrelated source");
        host_presentation::boundary.configure(0);
        const int released_before_next = fake::texture_releases, views_before_next = fake::view_releases;
        check(present(src, 802), "next admitted source rejected after cap"); post::drain();
        fake::expect_ack(++expected, 802, true);
        check(fake::acquisitions == acquire_before_cap + 1 && fake::presents == presents_before + 2 && !fake::outstanding_image,
              "next admitted source did not acquire/present exactly once");
        check(fake::texture_releases == released_before_next + 1 && fake::view_releases == views_before_next + 1,
              "next admitted source resource ownership mismatch");
        // Menu redraws reserve once before acquire as well, without source ACKs.
        host_presentation::boundary.configure(1);
        const auto menu_presents = fake::presents;
        const bool menu_completed = present_again();
        check(menu_completed == !post::g_presented_async, "async menu enqueue reported completion");
        post::drain();
        check(fake::presents == menu_presents + 1, "admitted menu redraw did not complete");
        const int acquire_after_menu = fake::acquisitions;
        check(!present_again() && fake::acquisitions == acquire_after_menu && !fake::outstanding_image,
              "second capped menu redraw acquired an image");
        check(fake::events().size() == expected, "menu redraw acknowledged an unrelated source");
        host_presentation::boundary.configure(0);
        // A native page needs its own encoded layer and native completion.
        // Successful presentation of the game image alone is insufficient.
        namespace ui=at1::window_ui;
        ui::publish_display({1280,720,1280,720,9});
        g_window_pipeline=reinterpret_cast<WGPURenderPipeline>(82);
        const auto stage_layer=[](std::uint64_t frame,ui::Layer kind,unsigned binding,unsigned count,
                                  std::uint64_t epoch=77,unsigned encounter_draws=0) {
            auto layer=std::make_shared<WindowLayer>();layer->packet.space=ui::space();
            layer->packet.frame=frame;layer->packet.owner_epoch=epoch;layer->packet.layer=kind;
            layer->packet.draws.resize(count);
            layer->packet.encounter_base_draws=encounter_draws;
            auto gpu=std::make_shared<WindowLayer::Payload>();gpu->group=reinterpret_cast<WGPUBindGroup>(std::uintptr_t(binding));
            layer->gpu=std::move(gpu);
            check(g_window_pictures.stage(layer),"window layer source staging");
        };
        for(unsigned kind=0;kind<3;++kind) {
            const std::uint64_t frame=900+kind;
            stage_layer(frame,ui::Layer::modal,kind==2?0:83,1);
            check(!ui::presented(frame,9,77),"submission invented a native receipt");
            fake::expected_window_frame=frame;fake::expected_window_receipt=kind==0;
            fake::acquire=kind==1?WGPUSurfaceGetCurrentTextureStatus_Outdated:WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
            check(present(src,frame),"window layer source not handled");post::drain();
            check(fake::window_ack_valid,"window layer native acknowledgement must precede pointer ACK");
            fake::expect_ack(++expected,frame,kind!=1);
            check(ui::presented(frame,9,77)==(kind==0),"window receipt ignored render/present outcome");
            check(ui::presented(900,9,77)==(kind<2),"failed acquire retired visible UI or blank present kept it");
        }
        fake::acquire=WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
        // Native scene refusal changes only the source image to centered 4:3.
        // Surface completion and a separately encoded modal stay successful;
        // source pointer geometry must carry the exact rendered viewport.
        fake::present_status=WGPUStatus_Success;
        ps2::g_options.widescreen=true;
        for(bool promoted:{false,true}) {
            const std::uint64_t frame=1000+unsigned(promoted);
            stage_layer(frame,ui::Layer::hud,84,2);
            stage_layer(frame,ui::Layer::modal,83,1);
            fake::scene_promoted=promoted;
            fake::expected_window_frame=frame;fake::expected_window_receipt=true;
            const auto display_count = fake::display_calls;
            if(post::enabled()) {
                std::lock_guard lock(fake::mutex);fake::block=true;fake::release=false;
            }
            check(present(src,frame,1),"wide-source native presentation not handled");
            check(fake::display_calls == display_count + int(!promoted) && !g_have_previous,
                  "native progressive picture issued a redundant GS display or fallback lost its field");
            check(g_picture.widescreen==promoted && g_picture.source_viewport_matches==promoted,
                  "native scene refusal retained wide source geometry");
            check(g_picture.blit[5]==(promoted?1280u:960u) && g_picture.blit[6]==720,
                  "native scene refusal stretched original 4:3 raster");
            if(post::enabled()) {
                std::unique_lock lock(fake::mutex);
                check(fake::cv.wait_for(lock,std::chrono::seconds(3),[]{return fake::inside_present;}),
                      "wide-source async present did not reach worker");
                check(!promoted || (ui::presented(1000,9,77) && ui::presented(1000,9,77,ui::Layer::hud) &&
                          !ui::presented(1001,9,77)), "queued successor retired displayed layers before native completion");
                // A later mutable picture cannot change the submitted job's
                // geometry verdict. The worker owns its immutable bool/receipt.
                g_picture.source_viewport_matches=!promoted;
                fake::release=true;fake::cv.notify_all();
            }
            post::drain();g_picture.source_viewport_matches=promoted;
            fake::expect_ack(++expected,frame,true,promoted);
            check(fake::window_ack_valid && ui::presented(frame,9,77),
                  "source 4:3 fallback revoked independently presented native modal");
            check(fake::encoded_draws.size()==3 && fake::encoded_draws[0].vertices==3 &&
                  fake::encoded_draws[1].group==reinterpret_cast<WGPUBindGroup>(84) &&
                  fake::encoded_draws[2].group==reinterpret_cast<WGPUBindGroup>(83) &&
                  fake::encoded_draws[1].scissor==fake::encoded_draws[0].viewport &&
                  fake::encoded_draws[2].scissor==std::array<unsigned,4>{0,0,1280,720},
                  "canonical compositor lost scene -> fitted HUD -> full-window modal order");
            {std::lock_guard lock(fake::mutex);fake::block=false;}
        }
        fake::expected_window_frame=0;
        fake::scene_promoted=true;
        const ::at1::camera::AspectRatio deck{1280,800}, odd{1601,991};
        g_hardware_scene_wide=true;g_hardware_scene_aspect=deck;
        g_surface_width=1280;g_surface_height=800;::at1::camera::request_aspect(deck);
        check(present(src,1020,1,deck),"native 16:10 source not handled");
        post::drain();fake::expect_ack(++expected,1020,true,true);
        check(g_picture.aspect==deck&&g_picture.blit[5]==1280&&g_picture.blit[6]==800,
              "native 16:10 source did not fill its drawable");
        g_surface_width=1601;g_surface_height=991;::at1::camera::request_aspect(odd);
        check(present(src,1021,1,odd),"old chart must survive a pending resize");
        post::drain();fake::expect_ack(++expected,1021,true,false);
        check(g_picture.aspect==deck&&g_picture.blit[5]==1585&&g_picture.blit[6]==991,
              "resize reinterpreted an already recorded source's aspect");
        // The fake seal controls geometry; production adopts the stamped
        // chart for the next recording after sealing the preceding frame.
        g_hardware_scene_aspect=odd;
        check(present(src,1022,1,odd),"odd-aspect scene not handled");
        post::drain();fake::expect_ack(++expected,1022,true,true);
        check(g_picture.aspect==odd&&g_picture.blit[5]==1601&&g_picture.blit[6]==991,
              "odd drawable still uses a fixed 16:9 fit");
        g_surface_width=1280;g_surface_height=720;g_hardware_scene_wide=false;
        ::at1::camera::request_aspect(::at1::camera::classic_aspect);
        ps2::g_options.widescreen=false;fake::scene_promoted=false;
        fake::present_status=WGPUStatus_Success;
        auto interlaced = src;
        interlaced.halved = true;
        for (unsigned i=0; i<2; ++i) {
            const auto count = fake::display_calls;
            const auto frame = 1040 + i;
            check(present(interlaced, frame, 0), "field after native progressive source not handled");
            post::drain();fake::expect_ack(++expected,frame,true);
            check(g_picture.blit[4] == i && fake::display_calls == count + 1 && g_have_previous,
                  "field scanout blended a skipped scratch field or failed to weave a valid next field");
        }
        // Progressive native scanout must not inherit the old interlaced
        // scratch history or issue another packed-memory display dispatch.
        fake::scene_promoted = true;
        const auto progressive_count = fake::display_calls;
        check(present(src,1050,0), "native progressive scene not handled");
        post::drain();fake::expect_ack(++expected,1050,true);
        check(fake::display_calls == progressive_count && !g_have_previous,
              "native progressive scene issued packed display or retained field history");
        fake::scene_promoted = false;
        // Field owner H wrote a three-image gauge into B's exact opposite
        // color target. H's independent overlay must end with H.
        const auto epoch=at1::hud_packets::epoch.load();
        constexpr std::uint32_t timeline=0;
        auto scanout_h=src,scanout_b=src;
        scanout_h.fbw=scanout_b.fbw=10;
        scanout_h.psm=scanout_b.psm=1;
        scanout_h.fbp=0x1180;scanout_b.fbp=0;
        fake::encounter_target={0,10,1};
        fake::native_texture_without_motion=true;
        fake::encounter_field=668;
        g_scene_texture.group=reinterpret_cast<WGPUBindGroup>(89);
        auto encounter_display=ui::display();
        const auto retire=[&](std::uint32_t frame) {
            for(unsigned i=1;i<=3;++i)
                encounter::retirements.observe(frame,epoch,0x1230,ui::display(),i,encounter::Target::frame(0x10a0000));
        };
        const auto show=[&](DisplaySource input,std::uint32_t frame,std::uint32_t domain=0) {
            const auto token=ps2::native_pointer_source(domain,frame);
            check(present(input,token,0),"field HUD source was not handled");
            post::drain();
            fake::expect_ack(++expected,token,true);
        };
        stage_layer(2445,ui::Layer::hud,84,4,epoch,3);
        retire(2445);
        show(scanout_h,2445);
        const auto h=g_picture;
        check(ui::presented(2445,encounter_display.revision,epoch,ui::Layer::hud) &&
              fake::encoded_draws.size()==2 && fake::encoded_draws[1].instances==4,
              "H lost its exact base, overlay or receipt");
        stage_layer(2446,ui::Layer::hud,85,1,epoch);
        show(scanout_b,2446);
        check(g_picture.window.encounter_base==h.window.layers[0] &&
              motion_window_pair(h,g_picture,encounter_display) &&
              fake::encoded_draws.size()==3 && fake::encoded_draws[1].group==reinterpret_cast<WGPUBindGroup>(84) &&
              fake::encoded_draws[1].instances==3 && fake::encoded_draws[2].group==reinterpret_cast<WGPUBindGroup>(85),
              "B did not draw exactly H's base below its own overlay");
        check(!ui::presented(2445,encounter_display.revision,epoch,ui::Layer::hud) &&
               ui::presented(2446,encounter_display.revision,epoch,ui::Layer::hud),
              "a borrowed base published a stale H receipt");
        show(scanout_b,2447);
        check(!g_picture.window.visible_hud() && fake::encoded_draws.size()==1,
              "a consumed H lease followed a second source");
        for(unsigned refusal=0;refusal<9;++refusal) {
            const unsigned frame=2449+2*refusal;
            stage_layer(frame,ui::Layer::hud,84,4,epoch,3);
            if(refusal!=8)retire(frame);
            show(scanout_h,frame);
            auto even=scanout_b;
            if(refusal==0)even.fbp=scanout_h.fbp;
            if(refusal==1)++fake::encounter_field;
            if(refusal==2)stage_layer(frame+1,ui::Layer::modal,83,1,epoch);
            if(refusal==3)stage_layer(frame+1,ui::Layer::hud,85,3,epoch,3);
            if(refusal==4) {++encounter_display.revision;ui::publish_display(encounter_display);}
            if(refusal==5)even.movie_observed=true;
            if(refusal==6) {g_overlay.on=true;g_overlay.group=reinterpret_cast<WGPUBindGroup>(87);}
            show(even,frame+1,timeline+unsigned(refusal==7));
            check(!g_picture.window.encounter_base,"wrong bank, field, modal, fresh gauge, resize, movie, overlay, timeline, or unauthenticated kicks reused H");
            if(refusal==1)--fake::encounter_field;
            if(refusal==6)g_overlay={};
        }
        fake::encounter_field=0;fake::native_texture_without_motion=false;
        retire_scene_texture();
        // Scheduled source owns field history even without a native acquire.
        set_scheduled_presentation(true);
        set_scheduled_surface_visible(false);
        const auto start_acquires=fake::acquisitions;
        const auto stage_field=[&](const DisplaySource &input,std::uint64_t frame,bool blend) {
            check(present(input,frame,0),"hidden scheduled source was not retained");
            post::drain();
            check(g_picture.blit[4]==unsigned(blend) && fake::acquisitions==start_acquires,
                  "hidden source field history or surface admission drift");
        };
        check(ps2::os::set_env("PS2_PRESENT_CAPTURE_DIR",ps2::os::env("AGENT_OUT_DIR")) &&
              ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES","1053,1057,1100"),"fixture capture environment");
        g_present_capture.configure(WGPUTextureUsage_CopySrc,WGPUTextureFormat_BGRA8Unorm);
        stage_field(src,1051,false);
        stage_field(interlaced,1052,false);fake::expect_ack(++expected,1051,false);
        stage_field(interlaced,1053,true);fake::expect_ack(++expected,1052,false);
        check(capture_source_pending() && g_picture.capture_frame==1053,"capture owns the exact retained source");
        const auto deadline=g_picture.capture_deadline;
        stage_field(interlaced,1053,false);
        check(fake::events().size()==expected && g_picture.capture_deadline==deadline,
              "duplicate source changed capture deadline or retired its token");
        g_picture.capture_deadline=PresentationClock::now()-std::chrono::milliseconds(1);
        check(!capture_source_pending() && !g_present_capture.requested(1053) && g_present_capture.requested(1057),
              "capture timeout must retire only the expired request");
        stage_field(interlaced,1055,false);fake::expect_ack(++expected,1053,false);
        stage_field(src,1056,false);fake::expect_ack(++expected,1055,false);
        stage_field(interlaced,1057,false);fake::expect_ack(++expected,1056,false);
        check(capture_source_pending(),"next selected source lost its capture hold");
        suspend_presentation();fake::expect_ack(++expected,1057,false);
        check(!capture_source_pending() && !g_present_capture.requested(1057) && g_present_capture.requested(1100),
              "suspend must cancel the current capture but preserve future requests");
        stage_field(src,1054,false);
        check(!g_present_capture.armed(),"rewound source clock retained requests from the old timeline");
        reset_presentation();fake::expect_ack(++expected,1054,false);
        check(!scheduled_picture_available() && !g_have_previous && !g_field,"reset retained stale field history");
        auto &field_edge=host_presentation::source_edge;
        field_edge.defer(1058);
        stage_field(src,1058,false);
        check(!scheduled_picture_available() && !present_again() && fake::events().size()==expected,
              "future original acquired before its source clock edge");
        suspend_presentation();fake::expect_ack(++expected,1058,false);
        check(field_edge.release(1058),"suspending source incorrectly consumed its clock edge");
        (void)present_again();post::drain();
        check(fake::events().size()==expected,"restored picture resurrected a retired pointer token");
        set_scheduled_presentation(false);
        check(!g_present_capture.armed(),"stopping scheduled presentation left pending diagnostic capture");
        ui::publish_display({1280,720,1280,720,10});
        check(!ui::presented(900,9,77), "viewport change retained native proof");
        set_scheduled_presentation(true);
        check(present(src,1060),"scheduled source wasn't retained");
        post::drain();
        auto drains = fake::drain_calls;
        const auto scheduled = [&](bool repeat) {
            const auto result = present_scheduled_picture(repeat,false);
            check(result==(post::enabled() ? PictureAdmission::pending : PictureAdmission::completed),
                  "scheduled picture did not reach the original present lane");
        };
        scheduled(false);
        check(fake::drain_calls==drains+1,"scheduled source repeatedly recovered the same worker handoff");
        post::drain();
        fake::expect_ack(++expected,1060,true);
        drains = fake::drain_calls;
        const auto steady_field = g_field;
        const auto steady_submits = fake::submissions;
        scheduled(true);
        check(fake::drain_calls==drains,"idle repeat relocked an already idle worker handoff");
        post::drain();
        check(g_field==steady_field && fake::submissions==steady_submits+1 && fake::events().size()==expected,
              "idle repeat consumed source state or changed the number of GPU submissions");
        // Feed the same delayed-original receipt that a qualified geometry
        // publisher yields. Source A must survive staging B before A's first
        // attempt; only an actual native completion may ACK either option.
        // Renderer proof is covered by retained-pointer-geometry on WGPU;
        // here the boundary supplies two immutable receipts to the real jobs.
        const auto pointer_receipt=[](std::uint64_t source) -> desktop_input::GeometryReceipt {
            auto value=std::make_shared<desktop_input::PresentedGeometry>();
            value->identity={source,7,10,source,3};value->image=source+0x10000;
            return value;
        };
        const auto geometry_a=pointer_receipt(1080),geometry_b=pointer_receipt(1081),foreign_geometry=pointer_receipt(1090);
        const auto block_pointer_completion=[] {
            if(post::enabled()) {std::lock_guard lock(fake::mutex);fake::block=true;fake::release=false;}
        };
        const auto complete_pointer=[&](const desktop_input::GeometryReceipt &geometry) {
            if(post::enabled()) {
                std::unique_lock lock(fake::mutex);
                check(fake::cv.wait_for(lock,std::chrono::seconds(3),[]{return fake::inside_present;}),
                      "retained pointer job did not reach delayed native present");
                check(post::g_state->job.pointer_geometry==geometry,"retained job captured another picture's geometry");
                g_picture.pointer_geometry=foreign_geometry;
                fake::release=true;fake::cv.notify_all();
            }
            post::drain();
            check(fake::events().back().geometry==geometry,"completed ACK read newer mutable picture geometry");
            {std::lock_guard lock(fake::mutex);fake::block=false;}
        };
        auto &edge=host_presentation::source_edge;
        edge.configure_motion(240);
        set_scheduled_surface_visible(true);
        const auto stamp=PresentationClock::now()+std::chrono::seconds(1);
        edge.time_motion_source(edge.motion_epoch(),1080,stamp,std::chrono::milliseconds(16));
        g_surface_width=1280; g_surface_height=720;
        stage_layer(1080,ui::Layer::hud,84,1);
        check(present(src,1080),"motion endpoint A not ingested");
        post::drain();
        g_picture.motion_deadline=edge.motion_deadline(1080);
        g_picture.texture_scene=true;
        g_picture.pointer_geometry=geometry_a;
        g_scene_texture.group=reinterpret_cast<WGPUBindGroup>(81);
        check(!scheduled_picture_available() && fake::events().size()==expected,"qualified A escaped before its presentation edge");
        edge.defer(1081);
        stage_layer(1081,ui::Layer::hud,85,2);
        check(present(src,1081),"motion endpoint B not ingested");
        post::drain();
        g_picture.pointer_geometry=geometry_b;
        check(pending_original_frame()==1080 && g_pending_present_source.load()==1081 && fake::events().size()==expected,
              "staging B retired or acknowledged original A");
        const auto display=ui::display();
        const auto &left=scheduled_picture();
        const auto right=g_picture;
        check(motion_window_pair(left,right,display),"same HUD owner with changed payload should allow sample-and-hold");
        auto changed=right;
        changed.window.layers[0].reset();
        auto bare_left=left;bare_left.window.layers[0].reset();
        check(motion_window_pair(bare_left,changed,display),"sources without window UI lost motion admission");
        check(!motion_window_pair(left,changed,display) && !motion_window_pair(changed,right,display),
              "HUD disappearance or appearance admitted a motion pair");
        changed=right;
        const auto new_owner=std::make_shared<WindowLayer>(*right.window.layers[0]);
        ++new_owner->packet.owner_epoch;
        changed.window.layers[0]=new_owner;
        check(!motion_window_pair(left,changed,display),"HUD owner epoch change admitted a motion pair");
        changed=right;
        const auto modal=std::make_shared<WindowLayer>(*right.window.layers[0]);
        modal->packet.layer=ui::Layer::modal;
        changed.window.layers[1]=modal;
        check(!motion_window_pair(left,changed,display) && !motion_window_pair(changed,right,display),
              "a modal source admitted a motion pair");
        changed=right;changed.blit[5]+=2;
        check(!motion_window_pair(left,changed,display),"different scene viewport admitted a motion pair");
        const auto enc=reinterpret_cast<WGPUCommandEncoder>(11);
        const auto interior=reinterpret_cast<WGPUBindGroup>(86);
        const auto original=g_delayed_sources[g_delayed_head].texture.group;
        const auto tickets=encode_picture(enc,fake::target,left,left.blit,interior,false);
        check(tickets==WindowReceipts{},"motion blit invented a window receipt");
        const auto test_motion_blit=[&](WGPUBindGroup available,bool fresh) {
            check(encode_motion_picture(enc,fake::target,left,right,original,available)==fresh,
                  "post-acquire motion admitted the wrong scene");
            check(fake::encoded_draws.size()==2 && fake::encoded_draws[0].group==(fresh?interior:original) &&
                  fake::encoded_draws[1].group==reinterpret_cast<WGPUBindGroup>(84) &&
                  fake::encoded_draws[1].instances==1 && fake::encoded_draws[1].scissor==fake::encoded_draws[0].viewport &&
                  fake::encoded_draws[1].first_instance==((1280u-left.blit[5])<<ui::draw_index_bits),
                  "motion composition must draw exact left HUD at the scene viewport without any ticket");
        };
        test_motion_blit(interior,true);
        test_motion_blit(nullptr,false); // slot expired during acquire
        auto revised=display;++revised.revision;
        ui::publish_display(revised);
        test_motion_blit(interior,false); // drop interior after display revision changed during acquire
        ui::publish_display(display);
        edge.configure_motion(0); // normal disable removes A's playout delay, not the original
        fake::expected_window_frame=1080;fake::expected_window_layer=ui::Layer::hud;
        const auto overlay=g_overlay;
        g_overlay.on=true;g_overlay.group=reinterpret_cast<WGPUBindGroup>(87);g_overlay.width=g_overlay.height=16;
        block_pointer_completion();
        scheduled(false);
        complete_pointer(geometry_a);g_picture.pointer_geometry=geometry_b;
        g_overlay=overlay;
        fake::expect_ack(++expected,1080,true);
        check(fake::window_ack_valid && ui::presented(1080,10,77,ui::Layer::hud) && !ui::presented(1081,10,77,ui::Layer::hud),
              "older canonical source lost its own HUD ticket or acknowledged the successor's ticket");
        check(fake::encoded_draws.size()==3 && fake::encoded_draws[1].group==reinterpret_cast<WGPUBindGroup>(84) &&
              fake::encoded_draws[1].vertices==6 && fake::encoded_draws[1].instances==1,
              "older canonical source did not draw its exact HUD after blit");
        check(fake::encoded_draws[2].group==reinterpret_cast<WGPUBindGroup>(87) &&
              fake::encoded_draws[2].scissor==std::array<unsigned,4>{0,0,1280,720},
              "older source HUD clipped the independent window overlay");
        check(g_pending_present_source.load()==1081 && !scheduled_picture_available(),"A's present stole the held B token");
        check(edge.release(1081),"B's natural edge was modified by presentation");
        block_pointer_completion();
        scheduled(false);
        complete_pointer(geometry_b);g_picture.pointer_geometry=geometry_b;
        fake::expect_ack(++expected,1081,true);
        check(!ui::presented(1080,10,77,ui::Layer::hud) &&
              ui::presented(1081,10,77,ui::Layer::hud) && fake::encoded_draws.size()==2 &&
              fake::encoded_draws[1].group==reinterpret_cast<WGPUBindGroup>(85) && fake::encoded_draws[1].instances==2,
              "canonical successor did not switch to its own HUD");
        fake::expected_window_frame=0;
        set_scheduled_presentation(false);
        g_surface = nullptr;
        check(!present(src, 600), "no-surface must preserve handled=false");
        check(fake::events().size() == expected, "unhandled source stole fallback ACK ownership");
        ps2::native_pointer_presented(600, false); // stand-in for caller fallback completion
        fake::expect_ack(++expected, 600, false);
        if (post::g_state) {
            // A job without a view cannot report success; token is consumed once.
            auto &job = post::g_state->job;
            job.present_frame = 700;
            job.enc = reinterpret_cast<WGPUCommandEncoder>(11);
            start_present(700); // production admission normally establishes this attempt
            post::run(job);
            fake::expect_ack(++expected, 700, false);
            check(job.present_frame == 0, "no-view job retained token");
        }
        g_surface = reinterpret_cast<WGPUSurface>(1);
        g_surface_format=WGPUTextureFormat_RGBA8Unorm;
        g_video_limits.maxBufferSize=g_video_limits.maxStorageBufferBindingSize=8u<<20;
        std::vector<std::uint32_t> panel(800*800,0xff123456);
        fake::fail_overlay_validation=true;
        set_overlay(panel.data(),16,16,0,0);
        check(!g_overlay.on && !g_overlay.pipeline && !g_overlay.capacity &&
              fake::overlay_allocated==fake::overlay_released,"overlay error object partially committed");
        set_overlay(panel.data(),16,16,0,0);
        check(g_overlay.on && g_overlay.group && g_overlay.capacity,"same-size overlay retry failed");
        const auto old_group=g_overlay.group;
        const auto old_capacity=g_overlay.capacity;
        fake::fail_overlay_group=true;
        set_overlay(panel.data(),800,800,0,0);
        check(!g_overlay.on && g_overlay.group==old_group && g_overlay.capacity==old_capacity,
              "failed resize published new capacity or stale clickable pixels");
        fake::fail_overlay_group=false;
        set_overlay(panel.data(),800,800,0,0);
        check(g_overlay.on && g_overlay.group!=old_group && g_overlay.capacity>old_capacity,
              "same-size resize retry did not make new binding");
        set_scheduled_presentation(true);
        const auto source=ps2::native_pointer_source(2,1200);
        check(present(src,source), "scheduled source not staged");
        post::drain();
        const auto overlay_revision=g_overlay_revision;
        const auto admission=present_scheduled_picture(false,false);
        check(admission==(post::enabled()?PictureAdmission::pending:PictureAdmission::completed),
              "native admission confused pending and completion");
        post::drain();
        fake::expect_ack(++expected,source,true);
        check(g_presented_overlay_revision.load()==overlay_revision &&
              !scheduled_picture_needs_present(),"completed overlay still dirty");
        // Simulate an update crossing an older receipt. Completion may retire
        // its encoded revision but must never claim the newer one.
        start_present(0,true);
        ++g_overlay_revision;
        acknowledge_present(0,true);
        check(scheduled_picture_needs_present(),"older completion retired newer overlay");
        fake::acquire=WGPUSurfaceGetCurrentTextureStatus_Timeout;
        check(present_scheduled_picture(false,false)==PictureAdmission::rejected &&
              scheduled_picture_needs_present(),"failed admission retired dirty overlay");
        set_scheduled_presentation(false);
        fake::acquire=WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
        check(present(src,1201),"legacy source not staged");
        post::drain();
        fake::expect_ack(++expected,1201,true);
        set_overlay(panel.data(),16,16,0,0);
        const auto legacy_presents_before=fake::presents;
        const bool settled=present_overlay_change();
        check(settled==!post::enabled(),"legacy menu confused async handoff with overlay completion");
        post::drain();
        check(present_overlay_change() && fake::presents==legacy_presents_before+1,
              "legacy menu submitted the same overlay again after completion");
        if (post::g_state) {
            // Exercise back-to-back handoffs with and without giving the
            // worker a head start. Every job must be consumed once before
            // its encoder field may be reused by the render owner.
            const auto before=fake::submissions;
            constexpr unsigned turns=4096;
            for(unsigned turn=0;turn<turns;++turn) {
                g_live_submissions.admit();
                auto &job=post::slot();
                job.enc=reinterpret_cast<WGPUCommandEncoder>(11);
                post::go();
                if (turn % 2) std::this_thread::yield();
                post::drain();
                check(post::try_idle() && !job.enc,"submit handed back an unfinished job");
            }
            check(fake::submissions==before+int(turns),"lost or repeated submit wake");
        }
        check(fake::texture_releases >= fake::view_releases, "surface texture ownership mismatch");
        std::printf("GPU presentation acknowledgement CPU: PASS (mode=%d; %d assertions; %zu acks)\n", post::mode(), fake::checks, expected);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU presentation acknowledgement CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
