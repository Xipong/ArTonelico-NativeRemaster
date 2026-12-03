// CPU fake C API; draw recording alone is stubbed by test_gpu_present_ack.py.
// Real present(), post job/worker/drain and async capture block are compiled.
#include "hwdraw.hpp"
#include <map>
namespace fake {
// The fake HAL must outlive the included renderer globals: their retained
// motion targets release textures during destruction.
std::map<At1HalTexture,At1HalTextureDescriptor> textures;
int seal_calls = 0;
std::optional<bool> scene_wide;
bool native_texture_without_motion=false;
std::uint64_t encounter_field{};
std::uint64_t encounter_target{};
bool stage_scene(std::uint64_t);
ps2::renderer::gpu::hw::SceneMotionFrame take_scene(std::uint64_t,std::uint64_t);
}
#include "gpu_present_scopes.cpp"
#include <functional>
#include <stdexcept>

namespace fake {
std::atomic<int> checks{};
void check(bool ok, const char *why) {
    checks.fetch_add(1,std::memory_order_relaxed);
    if (!ok) throw std::runtime_error(why);
}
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
bool fail_overlay_group=false, fail_overlay_pipeline=false;
template<class Handle> Handle overlay_resource() {
    return reinterpret_cast<Handle>(std::uintptr_t(1000+ ++overlay_allocated));
}
template<class Handle> void release_overlay(Handle handle) {
    check(reinterpret_cast<std::uintptr_t>(handle)>1000,"released an invalid overlay resource");
    ++overlay_released;
}
bool inside_present{};
std::thread::id present_gate_owner;
class PresentGate {
public:
    explicit PresentGate(bool enabled=true):armed_(enabled) {
        if (!armed_) return;
        std::lock_guard lock(mutex);
        present_gate_owner=std::this_thread::get_id();
    }
    PresentGate(const PresentGate &)=delete;
    PresentGate &operator=(const PresentGate &)=delete;
    ~PresentGate() {
        if (!armed_) return;
        std::lock_guard lock(mutex);
        open();
    }

    void inspect_and_release(const char *failure,auto inspect) {
        if (!armed_) return;
        std::unique_lock lock(mutex);
        // The fixture can freeze steady_clock to control rendering deadlines.
        const auto until=std::chrono::system_clock::now()+std::chrono::seconds(3);
        check(cv.wait_until(lock,until,[]{return inside_present;}),failure);
        lock.unlock();
        inspect();
        lock.lock();
        open();
    }
private:
    void open() {
        present_gate_owner={};
        armed_=false;
        cv.notify_all();
    }
    bool armed_;
};
int presents = 0, texture_releases = 0, view_releases = 0, acquisitions = 0, submissions = 0;
unsigned surface_configures = 0;
std::vector<At1HalCommandBuffer> submitted_commands;
// Hold only the optional command encoder handed to Finish. Canonical
// command buffers stay independent and their queue/ACKs remain observable.
struct OptionalFinish {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread::id render_owner;
    At1HalEncoder encoder{};
    unsigned entered{}, finished{}, released{}, queued{}, wakes{};
    bool allowed{};
} optional_finish;
struct ParallelFinish {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<At1HalEncoder> encoders;
    unsigned entered{}, allowed{}, finished{}, disposed{}, commands_disposed{}, fail{};
} parallel_finish;
struct NativeFinish {
    std::mutex mutex;
    std::condition_variable cv;
    At1HalEncoder encoder{};
    bool entered{},released{};
} native_finish;
struct NativeAcquire {
    std::mutex mutex;
    std::condition_variable cv;
    bool block{},entered{},release{};
} native_acquire;
bool discard_for_resize{};
std::size_t world_pending_draws{};
std::uintptr_t encoder_id=20000;
bool queue_empty = true;
bool trace_present_completion=false;
std::vector<std::string_view> present_completion_steps;
At1HalSubmissionIndex poll_completed_index{};
At1HalSubmissionIndex completed_index{};
std::vector<At1HalSubmissionIndex> waited;
struct WorkDone { At1HalSubmissionIndex index; At1HalQueueWorkDoneCallbackInfo callback; };
std::vector<WorkDone> completion;
void complete_work(At1HalSubmissionIndex through) {
    completed_index=std::max(completed_index,through);
    while (!completion.empty() && completion.front().index<=through) {
        const auto cb=completion.front().callback;
        completion.erase(completion.begin());
        cb.callback(At1HalQueueWorkDoneStatus_Success,{},cb.userdata1);
    }
}
bool outstanding_image = false;
At1HalSurfaceGetCurrentTextureStatus acquire = At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
At1HalStatus present_status = At1HalStatus_Success;
bool missing_texture = false, missing_view = false;
std::function<void()> after_acquire;
bool lose_on_submit = false, lose_on_present = false;
bool lose_on_acquire = false, lose_on_view = false;
bool lose_on_oldest_fence = false;
std::uint64_t expected_window_frame=0;bool expected_window_receipt=false,window_ack_valid=true;
at1::window_ui::Layer expected_window_layer=at1::window_ui::Layer::modal;
struct Draw {
    At1HalBindGroup group{};
    std::array<unsigned,4> viewport{},scissor{};
    unsigned vertices{},instances{},first_instance{};
};
Draw current_draw;
std::vector<Draw> encoded_draws;
std::uint64_t latest_ee_frame = 0;
At1HalTexture texture = reinterpret_cast<At1HalTexture>(2);
At1HalTextureView target = reinterpret_cast<At1HalTextureView>(3);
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
namespace ps2::renderer::gpu::hw {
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
std::uint64_t scene_encounter_field(std::uint64_t bank) {
    return bank==fake::encounter_target ? fake::encounter_field : 0;
}
void scene_submitted() { std::abort(); }
void memlog_report(void *, void *, std::uint64_t) { std::abort(); }
}
namespace ps2::renderer { std::uint64_t input_source_frame() noexcept {return 1;} }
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
        fake::lose_on_oldest_fence || fake::present_status==At1HalStatus_Error)
        std::fprintf(stderr, "terminal source ACK %llu %d\n", static_cast<unsigned long long>(frame), int(success));
}
}

extern "C" {
void at1HalSurfaceGetCurrentTexture(At1HalSurface, At1HalBool, At1HalSurfaceTexture *out) {
    {
        auto &gate=fake::native_acquire;
        std::unique_lock lock(gate.mutex);
        if (gate.block) {
            gate.entered=true;
            gate.cv.notify_all();
            if (!gate.cv.wait_for(lock,std::chrono::seconds(3),[&] { return gate.release; })) std::abort();
        }
    }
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
    return fake::missing_view ? nullptr : fake::target;
}
At1HalStatus at1HalSurfacePresent(At1HalSurface) {
    std::unique_lock lock(fake::mutex);
    if (fake::present_gate_owner==std::this_thread::get_id())
        throw std::runtime_error("blocked surface present reached the render owner");
    fake::inside_present=true;
    if (fake::present_gate_owner!=std::thread::id{}) {
        fake::cv.notify_all();
        const auto until=std::chrono::system_clock::now()+std::chrono::seconds(5);
        if (!fake::cv.wait_until(lock,until,[]{return fake::present_gate_owner==std::thread::id{};}))
            throw std::runtime_error("test did not release the blocked surface present");
    }
    fake::check(fake::outstanding_image, "present without an admitted acquired image");
    fake::outstanding_image = false;
    ++fake::presents;
    if (fake::trace_present_completion) fake::present_completion_steps.push_back("present");
    fake::inside_present = false;
    if (fake::lose_on_present)
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
    return fake::present_status;
}
void at1HalSurfaceConfigure(At1HalSurface, const At1HalSurfaceConfiguration *) {
    fake::check(!fake::outstanding_image,"reconfigured before retiring an acquired texture");
    ++fake::surface_configures;
}
void at1HalTextureViewRelease(At1HalTextureView) { ++fake::view_releases; }
void at1HalBindGroupAddRef(At1HalBindGroup) {}
void at1HalBindGroupRelease(At1HalBindGroup handle) { if (reinterpret_cast<std::uintptr_t>(handle)>1000) fake::release_overlay(handle); }
void at1HalBindGroupLayoutRelease(At1HalBindGroupLayout handle) { fake::release_overlay(handle); }
void at1HalComputePipelineRelease(At1HalComputePipeline) { std::abort(); }
void at1HalRenderPipelineRelease(At1HalRenderPipeline handle) { fake::release_overlay(handle); }
void at1HalDeviceAddRef(At1HalDevice) {}
void at1HalDeviceRelease(At1HalDevice) {}
bool scene_texture_fixture(At1HalTexture);
void at1HalTextureRelease(At1HalTexture texture) {
    if (scene_texture_fixture(texture)) return;
    fake::check(!fake::lose_on_view && fake::present_status!=At1HalStatus_Error, "invalid post-error discard crossed the C ABI");
    // A failed view is an explicit discard in this fixture; a successful view
    // must reach native present, not be abandoned by a late cap veto.
    fake::check(!fake::outstanding_image || fake::missing_view || fake::discard_for_resize,
                "acquired image released without present/discard");
    fake::outstanding_image = false;
    ++fake::texture_releases;
    if (fake::trace_present_completion) fake::present_completion_steps.push_back("release");
}
void at1HalQueueWriteBuffer(At1HalQueue, At1HalBuffer, std::uint64_t, const void *, std::size_t) {}
At1HalEncoder at1HalBeginEncoding(At1HalDevice, const At1HalCommandEncoderDescriptor *) {
    return reinterpret_cast<At1HalEncoder>(++fake::encoder_id);
}
At1HalCommandBuffer at1HalEncoderFinish(At1HalEncoder enc, const At1HalCommandBufferDescriptor *) {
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
            return f.fail&bit ? nullptr : reinterpret_cast<At1HalCommandBuffer>(enc);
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
        return reinterpret_cast<At1HalCommandBuffer>(enc);
    }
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
    if (count && commands[0]!=reinterpret_cast<At1HalCommandBuffer>(12)) {
        auto &f=fake::optional_finish;
        std::lock_guard lock(f.mutex);
        fake::check(std::this_thread::get_id()==f.render_owner,"finish-only worker submitted optional GPU work");
        ++f.queued;
    }
    ++fake::submissions;
    fake::submitted_commands.insert(fake::submitted_commands.end(), commands, commands + count);
    if (fake::lose_on_submit)
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
    return At1HalSubmissionIndex(fake::submissions);
}
void at1HalCommandBufferRelease(At1HalCommandBuffer cmd) {
    if (cmd==reinterpret_cast<At1HalCommandBuffer>(12)) return;
    {
        auto &f=fake::parallel_finish;
        std::lock_guard lock(f.mutex);
        const auto at=std::ranges::find(f.encoders,reinterpret_cast<At1HalEncoder>(cmd));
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
void at1HalEncoderRelease(At1HalEncoder enc) {
    auto &f=fake::parallel_finish;
    std::lock_guard lock(f.mutex);
    const auto at=std::ranges::find(f.encoders,enc);
    if (enc && at!=f.encoders.end()) {
        f.disposed|=1u<<(at-f.encoders.begin());
        f.cv.notify_all();
    }
}
void at1HalQueueOnSubmittedWorkDone(At1HalQueue, At1HalQueueWorkDoneCallbackInfo callback) {
    fake::completion.push_back({At1HalSubmissionIndex(fake::submissions),callback});
}
void at1HalFinishQueueTiming(At1HalDevice) {}
At1HalSubmissionIndex at1HalDeviceGetCompletedSubmissionIndex(At1HalDevice) { return fake::completed_index; }
At1HalBool at1HalDevicePoll(At1HalDevice, At1HalBool sync, const At1HalSubmissionIndex *index) {
    if (sync && index) fake::waited.push_back(*index);
    if (sync && index && fake::lose_on_oldest_fence) {
        fake::check(!fake::acquisitions,"surface acquired before oldest-fence wait");
        ps2::renderer::gpu::on_device_lost(nullptr, At1HalDeviceLostReason_Unknown, {}, nullptr);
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
void at1HalBufferMapAsync(At1HalBuffer, At1HalMapMode, std::size_t, std::size_t, At1HalBufferMapCallbackInfo) { std::abort(); }
const void *at1HalBufferGetConstMappedRange(At1HalBuffer, std::size_t, std::size_t) { std::abort(); }
void at1HalBufferUnmap(At1HalBuffer) { std::abort(); }
// The static isolated-replay owner's destructor is linked even when the fixture
// never allocates replay resources.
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

static ps2::scene_source::Frame published_frame(std::uint64_t token, std::int64_t time_ns = -1) {
    return {ps2::native_pointer_source_frame(token), ps2::native_pointer_source_timeline(token), time_ns};
}

#include "gpu_present_slow_fixture.hpp"

void verify_parallel_finish() {
    using namespace ps2::renderer::gpu;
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
    finish.start(false);
    const auto lanes=finish.start(motion::parallel_finish_enabled());
    check(lanes>0,"no usable Finish worker");
    fake::optional_finish.render_owner=std::this_thread::get_id();
    g_live_submissions.bind_queue();
    auto &gate=fake::parallel_finish;
    gate.encoders.resize(lanes);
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
            gate.fail=scenario==1 ? 1u : 0u;
            for (unsigned i=0;i<lanes;++i) {
                gate.encoders[i]=reinterpret_cast<At1HalEncoder>(std::uintptr_t(30100+scenario*3+i));
                recording.encoders[i].reset(gate.encoders[i]);
            }
        }
        auto bank=std::make_shared<int>(1);
        const std::weak_ptr<int> held=bank;
        recording.target=SceneMotionOutput::Lease(bank,nullptr);
        bank.reset();
        recording.receipt={1,1}; recording.count=lanes;
        const auto submissions=fake::submissions;
        const auto commands_before=fake::submitted_commands.size();
        finish.enqueue(key,{640*448,120},begin,std::move(recording));
        const unsigned all=(1u<<lanes)-1;
        wait(gate.entered,all);
        if (scenario==2) {
            fake::time_ns=key.expires.time_since_epoch().count();
            finish.cancel(key.expires);
        }
        unsigned mask=0;
        for (unsigned remaining=lanes;remaining;--remaining) {
            mask|=1u<<(remaining-1);
            {
                std::lock_guard lock(gate.mutex);
                gate.allowed=mask;
                gate.cv.notify_all();
            }
            wait(gate.disposed,mask);
            if (mask!=all)
                check(!held.expired() && !finish.idle() && !finish.ready_to_submit(key) && !finish.take(key),
                      "partial or expired Finish released a bank or exposed a prefix");
        }
        if (!scenario) {
            until([&]{return finish.ready_to_submit(key);});
            auto stale=key; ++stale.epoch;
            check(!finish.take(stale),"another epoch took a finished pose");
            const auto result=finish.take(key);
            check(result && result.count==lanes && fake::submitted_commands.size()==commands_before,
                  "unfinished batch reached the GPU or lost a command");
            std::vector<At1HalCommandBuffer> ordered(lanes);
            for (unsigned i=0;i<lanes;++i) {
                ordered[i]=result.commands[i].get();
                check(ordered[i]==reinterpret_cast<At1HalCommandBuffer>(gate.encoders[i]),
                      "reverse completion changed queue order");
            }
            const auto index=g_live_submissions.submit(std::span(ordered),"motion-draw",key.after);
            check(index && fake::submitted_commands.size()==commands_before+ordered.size() &&
                  std::equal(ordered.begin(),ordered.end(),fake::submitted_commands.begin()+commands_before),
                  "completed commands did not reach the GPU exactly once in source order");
        } else {
            until([&]{return finish.idle();});
            check(!finish.ready_to_submit(key) && !finish.take(key) && fake::submissions==submissions,
                  "failed or expired Finish submitted a partial batch");
        }
        wait(gate.commands_disposed,scenario==1 ? all&~1u : all);
        check(held.expired(),"disposed ticket retained its target lease");
    }
    fake::time_ns=0;
    std::puts("Parallel Finish: reverse retirement, atomic submit, partial failure and expiry PASS");
}

int main(int argc, char **argv) {
    using namespace ps2::renderer::gpu;
    using fake::check;
    try {
        // Surface policy uses the real production selector, not a fixture enum.
        At1HalPresentMode fallback_modes[]={At1HalPresentMode_FifoRelaxed,At1HalPresentMode_Immediate,At1HalPresentMode_Fifo};
        At1HalPresentMode mailbox_modes[]={At1HalPresentMode_Fifo,At1HalPresentMode_Mailbox};
        At1HalSurfaceCapabilities fallback=AT1_HAL_SURFACE_CAPABILITIES_INIT;
        fallback.presentModes=fallback_modes;fallback.presentModeCount=3;
        auto mailbox=fallback;mailbox.presentModes=mailbox_modes;mailbox.presentModeCount=2;
        auto tearing=fallback;tearing.presentModeCount=2;
        check(choose_surface_mode(fallback,0,true)==At1HalPresentMode_Fifo,"Auto must not select tearing");
        check(choose_surface_mode(mailbox,0,false)==At1HalPresentMode_Mailbox,"Auto prefers offered Mailbox");
        check(choose_surface_mode(fallback,3,false)==At1HalPresentMode_Immediate &&
              choose_surface_mode(fallback,4,false)==At1HalPresentMode_FifoRelaxed,"explicit offered modes are honored");
        check(choose_surface_mode(fallback,2,true)==At1HalPresentMode_Fifo &&
              choose_surface_mode(fallback,2,false)==At1HalPresentMode_Undefined,"boot fallback differs from unsupported live preview");
        check(choose_surface_mode(tearing,0,true)==At1HalPresentMode_Undefined,"Auto refuses tearing-only capabilities");
        // Saturation waits for the oldest unfinished work. Completed prefixes
        // restore admission without claiming that newer work has completed.
        LiveSubmissions busy;
        fake::queue_empty = false;
        const auto start = fake::submissions;
        for (unsigned i=0; i<LiveSubmissions::limit()+3; ++i) {
            busy.admit(); busy.submit(reinterpret_cast<At1HalCommandBuffer>(12)); busy.poll();
        }
        check(!busy.try_spare(), "saturated queue admitted optional work ahead of canonical work");
        check(fake::waited == std::vector<At1HalSubmissionIndex>{unsigned(start+1),unsigned(start+2),unsigned(start+3)},
              "queue throttling must wait for the oldest indexed submit only");
        fake::queue_empty = true;
        busy.poll(); busy.admit();
        check(busy.try_spare() && fake::waited.size()==3,"completed work did not restore admission without another wait");

        fake::queue_empty=false;
        const auto command=reinterpret_cast<At1HalCommandBuffer>(12);
        busy.bind_queue();
        const auto first=busy.submit(command);
        At1HalSubmissionIndex abandoned=first;
        for(unsigned n=1;n<LiveSubmissions::limit();++n)abandoned=busy.submit(command);
        fake::complete_work(first); busy.poll();
        check(!busy.try_spare(),"one completion released newer unfinished work");
        busy.admit();
        check(fake::waited.size()==3,"confirmed completion did not restore submission credit");
        busy.bind_queue();
        const auto current=busy.submit(command);
        for(unsigned n=1;n<LiveSubmissions::limit()-1;++n)busy.submit(command);
        fake::complete_work(abandoned); busy.poll();
        check(!busy.try_spare(),"abandoned queue completion admitted new optional work");
        fake::complete_work(current); busy.poll();
        check(busy.try_spare(),"current queue completion did not restore optional admission");
        fake::queue_empty=true;
        g_surface = reinterpret_cast<At1HalSurface>(1);
        g_surface_width = 1280; g_surface_height = 720;
        g_video_limits.maxTextureDimension2D = 16384;
        DisplaySource src{1, 640, 448, false};
        if (argc > 1) {
            if (std::string_view(argv[1]) == "submission-index") {
                LiveSubmissions traced;
                traced.bind_queue();
                fake::queue_empty=false;
                const auto fence=traced.submit(command,"motion-draw",100);
                for(unsigned n=1;n<LiveSubmissions::limit();++n) traced.submit(command,"source",100);
                const auto before=fake::waited.size();
                traced.admit("source",101);
                check(fake::waited.size()==before+1 && fake::waited.back()==fence,"trace scenario did not wait for the intended submission");
                std::printf("waited fence=%llu epoch=%llu\n",static_cast<unsigned long long>(fence),
                            static_cast<unsigned long long>(traced.epoch));
                return 0;
            }
            if (std::string_view(argv[1]) == "retained-visibility") {
                check(argc==3,"retained visibility backend missing");
                verify_retained_visibility(src,argv[2]); return 0;
            }
            if (std::string_view(argv[1]) == "source-history") { verify_source_history(src); return 0; }
            if (std::string_view(argv[1]) == "clocked-originals") { verify_clocked_originals(src); return 0; }
            if (std::string_view(argv[1]) == "clocked-early-originals") {
                verify_early_clocked_originals(src); return 0;
            }
            if (std::string_view(argv[1]) == "clocked-originals-win32-vulkan") {
                verify_clocked_originals(src,true); return 0;
            }
            if (const std::string_view scenario=argv[1]; scenario.starts_with("vulkan-fifo-acquire")) {
                using namespace std::chrono_literals;
                constexpr std::uint64_t frame=140;
                static std::atomic<unsigned> wakes{};
                auto &edge=host_presentation::source_edge;
                const bool resized=scenario=="vulkan-fifo-acquire-resize";
                const bool older=scenario=="vulkan-fifo-acquire-older";
                const bool reset=scenario=="vulkan-fifo-acquire-reset";
                const bool device_lost=scenario=="vulkan-fifo-acquire-device-lost";
                constexpr auto period=16'666'666ns;
                const auto first=PresentationClock::time_point(10s);
                g_shader_backend="vulkan";
                g_present_mode=At1HalPresentMode_Fifo;
                g_surface_target.kind=SurfaceTarget::Win32;
                check(post::mode()==0,"fixture must exercise the independent acquire owner");
                set_scheduled_presentation(true,+[] { ++wakes; });
                set_scheduled_surface_visible(true);
                host_presentation::boundary.configure(older ? 60 : 0);
                if (older) {
                    fake::slow_fixture=true;
                    fake::time_ns=first.time_since_epoch().count();
                    edge.configure_motion(0,1,true);
                }
                const auto stamp=[&](std::uint64_t source,PresentationClock::time_point at) {
                    edge.defer(source);
                    if (older) edge.time_motion_source(edge.timing_epoch(),source,at,period);
                    check(present(src,published_frame(source)),"source was not sealed");
                    check(edge.release(source),"source turn was not eligible");
                };
                stamp(frame,first);
                if (older) {
                    fake::time_ns=(first+period-500us).time_since_epoch().count();
                    stamp(frame+1,first+period);
                    fake::time_ns=(first+period+100us).time_since_epoch().count();
                    check(pending_original_frame()==frame && g_picture.frame==frame+1,
                          "fixture did not create an older retained original");
                }
                auto &gate=fake::native_acquire;
                gate.block=true;
                fake::lose_on_acquire=device_lost;
                check(present_scheduled_picture(false,false)==PictureAdmission::pending,
                      "driver acquire parked the render owner");
                {
                    std::unique_lock lock(gate.mutex);
                    check(gate.cv.wait_for(lock,std::chrono::seconds(3),[&] { return gate.entered; }),
                          "worker did not enter acquire");
                }
                if (older) fake::time_ns=(first+period*4).time_since_epoch().count();
                check(!prepared_original().token && hold_for_canonical_present() &&
                          pending_original_frame()==frame && !scheduled_picture_available(),
                      "pending acquire did not preserve the exact original for its drawable");
                const auto before=fake::submissions;
                submit(); // same queue remains available to non-surface native work
                check(fake::submissions==before+1 && fake::events().empty(),
                      "queue credit or ACK crossed the unresolved surface call");
                {
                    std::lock_guard lock(gate.mutex);
                    gate.release=true;
                    gate.block=false;
                    gate.cv.notify_all();
                }
                if (resized) {
                    fake::discard_for_resize=true;
                    resize_surface(1024,768);
                    fake::discard_for_resize=false;
                    check(fake::surface_configures==1 && fake::texture_releases==1 &&
                              !fake::outstanding_image && pending_original_frame()==frame &&
                              fake::events().empty(),
                          "resize lost the pending source or kept the obsolete drawable");
                    check(present_scheduled_picture(false,false)==PictureAdmission::pending,
                          "source on new surface could not retry its exact acquire");
                }
                if (reset) {
                    fake::discard_for_resize=true;
                    reset_presentation();
                    fake::discard_for_resize=false;
                    fake::expect_ack(1,frame,false);
                    check(!fake::outstanding_image && !hold_for_canonical_present(),
                          "reset left an obsolete drawable or held original");
                    stamp(frame+1,first+period);
                    wakes.store(0);
                    check(present_scheduled_picture(false,false)==PictureAdmission::pending && fake::surface_configures==1,
                          "first source after reset attempted to reuse the abandoned swapchain");
                }
                const auto until=std::chrono::high_resolution_clock::now()+std::chrono::seconds(3);
                const auto wake_count=unsigned(resized ? 2 : 1);
                while ((!scheduled_picture_available() || wakes<wake_count) &&
                       std::chrono::high_resolution_clock::now()<until) std::this_thread::yield();
                check(wakes>=wake_count &&
                          present_scheduled_picture(false,false)==PictureAdmission::completed,
                      "ready drawable did not wake and complete its exact presentation");
                fake::expect_ack(1+unsigned(reset),frame+unsigned(reset),true);
                if (older) {
                    fake::time_ns=(first+period*5).time_since_epoch().count();
                    check(scheduled_picture_available() && pending_original_frame()==frame+1 &&
                              present_scheduled_picture(false,false)==PictureAdmission::pending,
                          "old acquire did not leave the successor its own turn");
                    while ((!scheduled_picture_available() || wakes<2) &&
                           std::chrono::high_resolution_clock::now()<until) std::this_thread::yield();
                    check(present_scheduled_picture(false,false)==PictureAdmission::completed,
                          "successor needed a second surface turn");
                    fake::expect_ack(2,frame+1,true);
                }
                check(fake::presents==1+int(older) && fake::acquisitions==1+int(resized || older || reset) &&
                          fake::texture_releases==fake::acquisitions && !hold_for_canonical_present(),
                      "surface acquire leaked or used an extra present turn");
                set_scheduled_presentation(false);
                std::puts("Vulkan FIFO canonical acquire: independent queue, exact ACK and drawable retirement PASS");
                return 0;
            }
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
                worker.encoder = reinterpret_cast<At1HalEncoder>(11);
                check(present(src, published_frame(frame)), "early source was not retained");
                {
                    std::unique_lock lock(worker.mutex);
                    check(worker.cv.wait_for(lock, std::chrono::seconds(3), [&] { return worker.entered; }),
                          "the worker did not begin finishing the early source");
                }
                check(edge.release(frame) && edge.eligible(frame + 1), "the source turns were not eligible");
                const auto admission = present_scheduled_picture(false, false);
                check(admission == PictureAdmission::pending,
                      "due canonical present did not return while the earlier worker was blocked");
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
                std::uint64_t worker_ns{}, worker_jobs{};
                check(wt::post_totals(worker_ns,worker_jobs),"there was no submit worker");
                std::printf("worker jobs=%llu\n",static_cast<unsigned long long>(worker_jobs));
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
            if (std::string_view(argv[1]) == "parallel-finish") { verify_parallel_finish(); return 0; }
            if (std::string_view(argv[1])=="uncaptured-source") { verify_uncaptured_source(src); return 0; }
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
                check(present(src, published_frame(frame)),"opt-in canonical scene was not ingested");
                post::drain();
                // A source without a motion candidate still reaches native
                // presentation, including the retained fallback when needed.
                if (scheduled_picture_needs_present()) {
                    (void)present_scheduled_picture(false,false);
                    post::drain();
                }
                fake::expect_ack(1,frame,true);
                std::puts("source without motion candidate: exact original ACK PASS");
                finish_motion_output();
                check(fake::acquisitions==1 && fake::presents==1,
                      "ready immutable source was lost or presented more than once");
                if (clocked_fused) {
                    constexpr auto measured=16'641'921ns;
                    const auto epoch=edge.timing_epoch();
                    const auto second=due+measured;
                    fake::time_ns=second.time_since_epoch().count();
                    check(!host_presentation::boundary.ready(),"ordinary cap opened before its full interval");
                    edge.time_motion_source(epoch,frame+1,second,period);
                    check(present(src, published_frame(frame+1)),"second source rejected");
                    post::drain();
                    fake::expect_ack(2,frame+1,true);

                    const auto third=second+measured;
                    fake::time_ns=(third-1ns).time_since_epoch().count();
                    edge.time_motion_source(epoch,frame+2,third,period);
                    check(present(src, published_frame(frame+2)),"early source rejected");
                    post::drain();
                    check(scheduled_source_deadline()==third && fake::events().size()==2,
                          "fused and retained lanes disagreed on the early source");
                    fake::time_ns=third.time_since_epoch().count();
                    service_gpu_presentation(false); post::drain();
                    fake::expect_ack(3,frame+2,true);
                    check(fake::acquisitions==3,"early source was acquired more than once");
                    std::puts("source lock: fused and retained exact deadline PASS");
                }
                return 0;
            }
            if (std::string_view(argv[1]) == "fatal-callback") {
                std::atexit([] { std::fputs("ran live-thread shutdown handlers\n",stderr); std::_Exit(37); });
                const ps2::session_timing::Time baseline{std::chrono::seconds(10)};
                ps2::session_timing::session.observe(ps2::session_timing::Metric::ee_gap,501,0,baseline);
                ps2::session_timing::session.observe(ps2::session_timing::Metric::ee_gap,502,0,baseline+std::chrono::milliseconds(500));
                ::ps2::terminal_log::preserve = [](const char *line,std::size_t n) {
                    if (std::string_view(line,n).starts_with("[session-timing-terminal] metric=ee-gap frame=502")) {
                        std::fputs("host retained session timing\n",stdout); std::fflush(stdout);
                    }
                    if (std::string_view(line,n).ends_with("bounded callback message\n")) {
                        std::fputs("host retained complete terminal line\n",stdout); std::fflush(stdout);
                    }
                };
                on_error(nullptr, At1HalErrorType_Validation, {"bounded callback message",AT1_HAL_STRLEN}, nullptr);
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
            if(where=="surface-error" || where=="retained-surface-error") fake::present_status=At1HalStatus_Error;
            const bool retained=where=="lose-on-retained-acquire" || where=="lose-on-retained-view" || where=="retained-surface-error";
            if (retained) set_scheduled_presentation(true);
            present(src, published_frame(99));
            post::drain();
            if (retained) present_again();
            throw std::runtime_error("native device loss did not terminate");
        }
        std::size_t expected = 0;
        if (post::enabled()) {
            // Surface present is blocked after handover, while the EE advances.
            constexpr std::uint64_t frame_a = (std::uint64_t{1} << 40) + 100;
            constexpr std::uint64_t frame_b = frame_a + 1;
            fake::PresentGate gate;
            fake::latest_ee_frame = frame_a;
            check(present(src, published_frame(frame_a)), "async GPU present must preserve handled=true");
            gate.inspect_and_release("submit worker did not reach surface present",[&] {
                check(fake::events().empty(), "async submission is not presentation");
                fake::latest_ee_frame = frame_b; // callback must not read this newer clock
            });
            post::drain();
            fake::expect_ack(++expected, frame_a, true);
            check(present(src, published_frame(frame_b)), "second async frame rejected");
            post::drain();
            fake::expect_ack(++expected, frame_b, true);
            // A normal upload reuses the same job, but must not re-ack frame B.
            submit(); post::drain();
            check(fake::events().size() == expected, "non-present submit replayed a completed frame");
        }
        for (auto status : {At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal,
                            At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal}) {
            fake::acquire = status;
            const auto frame = 200 + expected;
            check(present(src, published_frame(frame)), "successful present changed handled contract");
            post::drain();
            fake::expect_ack(++expected, frame, true);
        }
        for (auto status : {At1HalSurfaceGetCurrentTextureStatus_Timeout,
                            At1HalSurfaceGetCurrentTextureStatus_Outdated,
                            At1HalSurfaceGetCurrentTextureStatus_Lost,
                            At1HalSurfaceGetCurrentTextureStatus_Error,
                            static_cast<At1HalSurfaceGetCurrentTextureStatus>(At1HalSurfaceGetCurrentTextureStatus_Occluded)}) {
            fake::acquire = status;
            const int before = fake::presents;
            const auto frame = 300 + expected;
            check(present(src, published_frame(frame)), "acquire failure must remain handled=true, not CPU fallback");
            post::drain();
            fake::expect_ack(++expected, frame, false);
            check(fake::presents == before, "failed acquire reached surfacePresent");
        }
        fake::acquire = At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
        for (bool no_texture : {true, false}) {
            fake::missing_texture = no_texture; fake::missing_view = !no_texture;
            const int before = fake::presents;
            const auto frame = 400 + expected;
            check(present(src, published_frame(frame)), "missing acquire resource changed handled bool");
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
        check(present(src, published_frame(800)), "first capped-policy source not handled"); post::drain();
        fake::expect_ack(++expected, 800, true);
        const int acquire_before_cap = fake::acquisitions, submit_before_cap = fake::submissions;
        const int display_before_cap = fake::seal_calls;
        check(present(src, published_frame(801)), "capped source must still retire as handled"); post::drain();
        fake::expect_ack(++expected, 801, false);
        check(fake::acquisitions == acquire_before_cap && !fake::outstanding_image, "capped source acquired a swapchain image");
        check(fake::submissions == submit_before_cap + 1 && fake::seal_calls == display_before_cap + 1,
              "capped source lost GPU compute submission");
        check(g_picture.frame==801 && g_picture.available,"capped native picture was not retained");
        check(fake::presents == presents_before + 1, "capped source reached native surfacePresent");
        const auto stats_after = host_presentation::boundary.snapshot();
        check(stats_after.presents == stats_before.presents + 1, "GPU success counter is not native completion count");
        check(stats_after.failed == stats_before.failed && stats_after.capped == stats_before.capped + 1, "cap is recorded separately from native failure");
        check(!present_again(), "capped menu redraw must remain dirty for retry");
        check(fake::acquisitions == acquire_before_cap && !fake::outstanding_image, "capped menu redraw acquired a swapchain image");
        check(fake::events().size() == expected, "capped redraw acknowledged an unrelated source");
        host_presentation::boundary.configure(0);
        const int released_before_next = fake::texture_releases, views_before_next = fake::view_releases;
        check(present(src, published_frame(802)), "next admitted source rejected after cap"); post::drain();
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
        g_window_pipeline=reinterpret_cast<At1HalRenderPipeline>(82);
        const auto stage_layer=[](std::uint64_t frame,ui::Layer kind,unsigned binding,unsigned count,
                                  std::uint64_t epoch=77,unsigned encounter_draws=0) {
            auto layer=std::make_shared<WindowLayer>();layer->packet.space=ui::space();
            layer->packet.frame=frame;layer->packet.owner_epoch=epoch;layer->packet.layer=kind;
            layer->packet.draws.resize(count);
            layer->packet.encounter_base_draws=encounter_draws;
            auto gpu=std::make_shared<WindowLayer::Payload>();gpu->group=reinterpret_cast<At1HalBindGroup>(std::uintptr_t(binding));
            layer->gpu=std::move(gpu);
            check(g_window_pictures.stage(layer),"window layer source staging");
        };
        for(unsigned kind=0;kind<3;++kind) {
            const std::uint64_t frame=900+kind;
            stage_layer(frame,ui::Layer::modal,kind==2?0:83,1);
            check(!ui::presented(frame,9,77),"submission invented a native receipt");
            fake::expected_window_frame=frame;fake::expected_window_receipt=kind==0;
            fake::acquire=kind==1?At1HalSurfaceGetCurrentTextureStatus_Outdated:At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
            check(present(src, published_frame(frame)),"window layer source not handled");post::drain();
            check(fake::window_ack_valid,"window layer native acknowledgement must precede pointer ACK");
            fake::expect_ack(++expected,frame,kind!=1);
            check(ui::presented(frame,9,77)==(kind==0),"window receipt ignored render/present outcome");
            check(ui::presented(900,9,77)==(kind<2),"failed acquire retired visible UI or blank present kept it");
        }
        fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
        // Both native charts retain their exact viewport and independent modal receipts.
        fake::present_status=At1HalStatus_Success;
        ps2::g_options.widescreen=true;
        for(bool promoted:{false,true}) {
            const std::uint64_t frame=1000+unsigned(promoted);
            stage_layer(frame,ui::Layer::hud,84,2);
            stage_layer(frame,ui::Layer::modal,83,1);
            fake::scene_wide=promoted;
            fake::expected_window_frame=frame;fake::expected_window_receipt=true;
            const auto display_count = fake::seal_calls;
            fake::PresentGate gate(post::enabled());
            check(present(src, published_frame(frame),1),"wide-source native presentation not handled");
            check(fake::seal_calls == display_count + 1,
                  "native picture must seal exactly once");
            check(g_picture.widescreen==promoted && g_picture.source_viewport_matches==promoted,
                  "native chart lost its exact source geometry");
            check(g_picture.blit[5]==(promoted?1280u:960u) && g_picture.blit[6]==720,
                  "native chart used a different aspect");
            gate.inspect_and_release("wide-source async present did not reach worker",[&] {
                check(!promoted || (ui::presented(1000,9,77) && ui::presented(1000,9,77,ui::Layer::hud) &&
                          !ui::presented(1001,9,77)), "queued successor retired displayed layers before native completion");
                // A later mutable picture cannot change the submitted job's
                // geometry verdict. The worker owns its immutable bool/receipt.
                g_picture.source_viewport_matches=!promoted;
            });
            post::drain();g_picture.source_viewport_matches=promoted;
            fake::expect_ack(++expected,frame,true,promoted);
            check(fake::window_ack_valid && ui::presented(frame,9,77),
                  "native classic chart revoked independently presented modal");
            check(fake::encoded_draws.size()==3 && fake::encoded_draws[0].vertices==3 &&
                  fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(84) &&
                  fake::encoded_draws[2].group==reinterpret_cast<At1HalBindGroup>(83) &&
                  fake::encoded_draws[1].scissor==fake::encoded_draws[0].viewport &&
                  fake::encoded_draws[2].scissor==std::array<unsigned,4>{0,0,1280,720},
                  "canonical compositor lost scene -> fitted HUD -> full-window modal order");
        }
        fake::expected_window_frame=0;
        fake::scene_wide.reset();
        const ::at1::camera::AspectRatio deck{1280,800}, odd{1601,991};
        g_hardware_scene_wide=true;g_hardware_scene_aspect=deck;
        g_surface_width=1280;g_surface_height=800;::at1::camera::request_aspect(deck);
        check(present(src, published_frame(1020),1,deck),"native 16:10 source not handled");
        post::drain();fake::expect_ack(++expected,1020,true,true);
        check(g_picture.aspect==deck&&g_picture.blit[5]==1280&&g_picture.blit[6]==800,
              "native 16:10 source did not fill its drawable");
        g_surface_width=1601;g_surface_height=991;::at1::camera::request_aspect(odd);
        check(present(src, published_frame(1021),1,odd),"old chart must survive a pending resize");
        post::drain();fake::expect_ack(++expected,1021,true,false);
        check(g_picture.aspect==deck&&g_picture.blit[5]==1585&&g_picture.blit[6]==991,
              "resize reinterpreted an already recorded source's aspect");
        // The fake seal controls geometry; production adopts the stamped
        // chart for the next recording after sealing the preceding frame.
        g_hardware_scene_aspect=odd;
        check(present(src, published_frame(1022),1,odd),"odd-aspect scene not handled");
        post::drain();fake::expect_ack(++expected,1022,true,true);
        check(g_picture.aspect==odd&&g_picture.blit[5]==1601&&g_picture.blit[6]==991,
              "odd drawable still uses a fixed 16:9 fit");
        g_surface_width=1280;g_surface_height=720;g_hardware_scene_wide=false;
        ::at1::camera::request_aspect(::at1::camera::classic_aspect);
        ps2::g_options.widescreen=false;fake::scene_wide.reset();
        fake::present_status=At1HalStatus_Success;
        auto repeated_source = src;
        for (unsigned i=0; i<2; ++i) {
            const auto count = fake::seal_calls;
            const auto frame = 1040 + i;
            check(present(repeated_source, published_frame(frame), 0), "successive native picture was not handled");
            post::drain();fake::expect_ack(++expected,frame,true);
            check(g_picture.blit[4] == 0 && fake::seal_calls == count + 1,
                  "native source did not seal its explicit surface");
        }
        // Each native source retains its own immutable surface picture.
        fake::scene_wide.reset();
        const auto source_count = fake::seal_calls;
        check(present(src, published_frame(1050),0), "native source scene not handled");
        post::drain();fake::expect_ack(++expected,1050,true);
        check(fake::seal_calls == source_count+1,
              "native source picture did not seal exactly once");
        fake::scene_wide.reset();
        // Field owner H wrote a three-image gauge into B's exact opposite
        // color target. H's independent overlay must end with H.
        const auto epoch=at1::hud_source::epoch.load();
        constexpr std::uint32_t timeline=0;
        auto scanout_h=src,scanout_b=src;
        scanout_h.native_color=201;scanout_b.native_color=202;
        fake::encounter_target=202;
        fake::native_texture_without_motion=true;
        fake::encounter_field=668;
        g_scene_texture.group=reinterpret_cast<At1HalBindGroup>(89);
        auto encounter_display=ui::display();
        const auto retire=[&](std::uint32_t frame) {
            for(unsigned i=1;i<=3;++i)
                encounter::retirements.observe(frame,epoch,0x1230,ui::display(),i,encounter::Target{202});
        };
        const auto show=[&](DisplaySource input,std::uint32_t frame,std::uint32_t domain=0) {
            const auto token=ps2::native_pointer_source(domain,frame);
            check(present(input, published_frame(token),0),"field HUD source was not handled");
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
              fake::encoded_draws.size()==3 && fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(84) &&
              fake::encoded_draws[1].instances==3 && fake::encoded_draws[2].group==reinterpret_cast<At1HalBindGroup>(85),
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
            if(refusal==0)even.native_color=scanout_h.native_color;
            if(refusal==1)++fake::encounter_field;
            if(refusal==2)stage_layer(frame+1,ui::Layer::modal,83,1,epoch);
            if(refusal==3)stage_layer(frame+1,ui::Layer::hud,85,3,epoch,3);
            if(refusal==4) {++encounter_display.revision;ui::publish_display(encounter_display);}
            if(refusal==5)even.movie_observed=true;
            if(refusal==6) {g_overlay.on=true;g_overlay.group=reinterpret_cast<At1HalBindGroup>(87);}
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
        const auto stage_field=[&](const DisplaySource &input,std::uint64_t frame,bool) {
            check(present(input, published_frame(frame),0),"hidden scheduled source was not retained");
            post::drain();
            check(g_picture.frame==frame && g_picture.blit[4]==0 && fake::acquisitions==start_acquires,
                  "hidden source field history or surface admission drift");
        };
        check(ps2::os::set_env("PS2_PRESENT_CAPTURE_DIR",ps2::os::env("AGENT_OUT_DIR")) &&
              ps2::os::set_env("PS2_PRESENT_CAPTURE_FRAMES","1053,1057,1100"),"fixture capture environment");
        g_present_capture.configure(At1HalTextureUsage_CopySrc,At1HalTextureFormat_BGRA8Unorm);
        stage_field(src,1051,false);
        stage_field(repeated_source,1052,false);fake::expect_ack(++expected,1051,false);
        stage_field(repeated_source,1053,true);fake::expect_ack(++expected,1052,false);
        check(capture_source_pending() && g_picture.capture_frame==1053,"capture owns the exact retained source");
        const auto deadline=g_picture.capture_deadline;
        stage_field(repeated_source,1053,false);
        check(fake::events().size()==expected && capture_source_pending(),
              "duplicate source retired its capture token");
        fake::time_ns=(deadline+std::chrono::milliseconds(1)).time_since_epoch().count();
        check(!capture_source_pending() && !g_present_capture.requested(1053) && g_present_capture.requested(1057),
              "capture timeout must retire only the expired request");
        stage_field(repeated_source,1055,false);fake::expect_ack(++expected,1053,false);
        stage_field(src,1056,false);fake::expect_ack(++expected,1055,false);
        stage_field(repeated_source,1057,false);fake::expect_ack(++expected,1056,false);
        check(capture_source_pending(),"next selected source lost its capture hold");
        suspend_presentation();fake::expect_ack(++expected,1057,false);
        check(!capture_source_pending() && !g_present_capture.requested(1057) && g_present_capture.requested(1100),
              "suspend must cancel the current capture but preserve future requests");
        stage_field(src,1054,false);
        check(!g_present_capture.armed(),"rewound source clock retained requests from the old timeline");
        reset_presentation();fake::expect_ack(++expected,1054,false);
        check(!scheduled_picture_available(),"reset retained a presentable picture");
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
        check(present(src, published_frame(1060)),"scheduled source wasn't retained");
        post::drain();
        const auto scheduled = [&](bool repeat) {
            const auto result = present_scheduled_picture(repeat,false);
            check(result==(post::enabled() ? PictureAdmission::pending : PictureAdmission::completed),
                  "scheduled picture did not reach the original present lane");
        };
        scheduled(false);
        post::drain();
        fake::expect_ack(++expected,1060,true);
        const auto steady_presents = fake::presents;
        scheduled(true);
        post::drain();
        check(fake::presents==steady_presents+1 && fake::events().size()==expected,
              "idle repeat lost the shown image or acknowledged a fresh source");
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
        const auto complete_pointer=[&](const desktop_input::GeometryReceipt &geometry) {
            fake::PresentGate gate(post::enabled());
            scheduled(false);
            gate.inspect_and_release("retained pointer job did not reach delayed native present",[&] {
                g_picture.pointer_geometry=foreign_geometry;
            });
            post::drain();
            check(fake::events().back().geometry==geometry,"completed ACK read newer mutable picture geometry");
        };
        auto &edge=host_presentation::source_edge;
        edge.configure_motion(240);
        set_scheduled_surface_visible(true);
        const auto stamp=PresentationClock::now()+std::chrono::seconds(1);
        edge.time_motion_source(edge.motion_epoch(),1080,stamp,std::chrono::milliseconds(16));
        g_surface_width=1280; g_surface_height=720;
        stage_layer(1080,ui::Layer::hud,84,1);
        check(present(src, published_frame(1080)),"motion endpoint A not ingested");
        post::drain();
        g_picture.motion_deadline=edge.motion_deadline(1080);
        g_picture.texture_scene=true;
        g_picture.pointer_geometry=geometry_a;
        g_scene_texture.group=reinterpret_cast<At1HalBindGroup>(81);
        check(!scheduled_picture_available() && fake::events().size()==expected,"qualified A escaped before its presentation edge");
        edge.defer(1081);
        stage_layer(1081,ui::Layer::hud,85,2);
        check(present(src, published_frame(1081)),"motion endpoint B not ingested");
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
        const auto enc=reinterpret_cast<At1HalEncoder>(11);
        const auto interior=reinterpret_cast<At1HalBindGroup>(86);
        const auto original=g_delayed_sources[g_delayed_head].texture.group;
        const auto tickets=encode_picture(enc,fake::target,left,left.blit,interior,false);
        check(tickets==WindowReceipts{},"motion blit invented a window receipt");
        const auto test_motion_blit=[&](At1HalBindGroup available,bool fresh) {
            check(encode_motion_picture(enc,fake::target,left,right,original,available)==fresh,
                  "post-acquire motion admitted the wrong scene");
            check(fake::encoded_draws.size()==2 && fake::encoded_draws[0].group==(fresh?interior:original) &&
                  fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(84) &&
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
        g_overlay.on=true;g_overlay.group=reinterpret_cast<At1HalBindGroup>(87);g_overlay.width=g_overlay.height=16;
        complete_pointer(geometry_a);g_picture.pointer_geometry=geometry_b;
        g_overlay=overlay;
        fake::expect_ack(++expected,1080,true);
        check(fake::window_ack_valid && ui::presented(1080,10,77,ui::Layer::hud) && !ui::presented(1081,10,77,ui::Layer::hud),
              "older canonical source lost its own HUD ticket or acknowledged the successor's ticket");
        check(fake::encoded_draws.size()==3 && fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(84) &&
              fake::encoded_draws[1].vertices==6 && fake::encoded_draws[1].instances==1,
              "older canonical source did not draw its exact HUD after blit");
        check(fake::encoded_draws[2].group==reinterpret_cast<At1HalBindGroup>(87) &&
              fake::encoded_draws[2].scissor==std::array<unsigned,4>{0,0,1280,720},
              "older source HUD clipped the independent window overlay");
        check(g_pending_present_source.load()==1081 && !scheduled_picture_available(),"A's present stole the held B token");
        check(edge.release(1081),"B's natural edge was modified by presentation");
        complete_pointer(geometry_b);g_picture.pointer_geometry=geometry_b;
        fake::expect_ack(++expected,1081,true);
        check(!ui::presented(1080,10,77,ui::Layer::hud) &&
              ui::presented(1081,10,77,ui::Layer::hud) && fake::encoded_draws.size()==2 &&
              fake::encoded_draws[1].group==reinterpret_cast<At1HalBindGroup>(85) && fake::encoded_draws[1].instances==2,
              "canonical successor did not switch to its own HUD");
        fake::expected_window_frame=0;
        set_scheduled_presentation(false);
        g_surface = nullptr;
        check(!present(src, published_frame(600)), "no-surface must preserve handled=false");
        check(fake::events().size() == expected, "unhandled source stole fallback ACK ownership");
        ps2::native_pointer_presented(600, false); // stand-in for caller fallback completion
        fake::expect_ack(++expected, 600, false);
        g_surface = reinterpret_cast<At1HalSurface>(1);
        g_surface_format=At1HalTextureFormat_RGBA8Unorm;
        g_device=reinterpret_cast<At1HalDevice>(2);
        g_video_limits.maxBufferSize=g_video_limits.maxStorageBufferBindingSize=8u<<20;
        std::vector<std::uint32_t> panel(800*800,0xff123456);
        const auto overlay_visible=[&] {
            check(present(src),"overlay source was not accepted");post::drain();
            return std::ranges::any_of(fake::encoded_draws,[](const auto &draw) {
                return reinterpret_cast<std::uintptr_t>(draw.group)>1000;
            });
        };
        const auto resources_before=fake::overlay_allocated-fake::overlay_released;
        fake::fail_overlay_pipeline=true;
        set_overlay(panel.data(),16,16,0,0);
        check(!overlay_visible() && fake::overlay_allocated-fake::overlay_released==resources_before,
              "failed overlay pipeline creation drew pixels or leaked GPU resources");
        check(prepare_overlay_resources(1u<<20) && !g_overlay.on,
              "surface preparation displayed a menu before its first open");
        const auto prepared_overlay=fake::overlay_allocated;
        set_overlay(panel.data(),16,16,0,0);
        check(overlay_visible() && fake::overlay_allocated==prepared_overlay,
              "first menu open did not use the already prepared compositor");
        fake::fail_overlay_group=true;
        set_overlay(panel.data(),800,800,0,0);
        check(!overlay_visible(),"failed overlay resize drew stale pixels");
        fake::fail_overlay_group=false;
        set_overlay(panel.data(),800,800,0,0);
        check(overlay_visible(),"same-size overlay resize retry did not draw");
        set_scheduled_presentation(true);
        const auto source=ps2::native_pointer_source(2,1200);
        check(present(src, published_frame(source)), "scheduled source not staged");
        post::drain();
        const auto admission=present_scheduled_picture(false,false);
        check(admission==(post::enabled()?PictureAdmission::pending:PictureAdmission::completed),
              "native admission confused pending and completion");
        post::drain();
        fake::expect_ack(++expected,source,true);
        check(!scheduled_picture_needs_present(),"completed overlay still dirty");
        // Simulate an update crossing an older receipt. Completion may retire
        // its encoded revision but must never claim the newer one.
        start_present(0,true);
        set_overlay(panel.data(),16,16,0,0);
        acknowledge_present(0,true);
        check(scheduled_picture_needs_present(),"older completion retired newer overlay");
        fake::acquire=At1HalSurfaceGetCurrentTextureStatus_Timeout;
        check(present_scheduled_picture(false,false)==PictureAdmission::rejected &&
              scheduled_picture_needs_present(),"failed admission retired dirty overlay");
        set_scheduled_presentation(false);
        fake::acquire=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal;
        check(present(src, published_frame(1201)),"legacy source not staged");
        post::drain();
        fake::expect_ack(++expected,1201,true);
        set_overlay(panel.data(),16,16,0,0);
        const auto legacy_presents_before=fake::presents;
        const bool settled=present_overlay_change();
        check(settled==!post::enabled(),"legacy menu confused async handoff with overlay completion");
        post::drain();
        check(present_overlay_change() && fake::presents==legacy_presents_before+1,
              "legacy menu submitted the same overlay again after completion");
        if (post::enabled()) {
            // Back-to-back work survives both immediate and delayed worker
            // scheduling. Every command reaches the GPU exactly once.
            const auto before=fake::submitted_commands.size();
            constexpr unsigned turns=4096;
            for(unsigned turn=0;turn<turns;++turn) {
                submit();
                if (turn % 2) std::this_thread::yield();
                post::drain();
                check(post::try_idle(),"completed work did not leave the worker available");
            }
            check(fake::submitted_commands.size()==before+turns,"lost or repeated GPU command");
        }
        check(fake::texture_releases >= fake::view_releases, "surface texture ownership mismatch");
        std::printf("GPU presentation acknowledgement CPU: PASS (mode=%d; %d assertions; %zu acks)\n", post::mode(), fake::checks.load(std::memory_order_relaxed), expected);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU presentation acknowledgement CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
