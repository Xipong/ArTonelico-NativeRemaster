#include <algorithm>
#include <fstream>
#include <string_view>
#include <random>
#include <ctime>
#include <semaphore>
#include "../../native_ink_reference.hpp"
#include "../../native_pipeline_layout.hpp"
// Native Vulkan prefix copies and the renderer's retained endpoint leases.
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#include "at1_hip_game_pose.hpp"
#include "at1_sha256.hpp"
#include "../../../upstream/runtime/host/desktop_pointer.hpp"
namespace fixture {
extern std::uint64_t source_frame,input_source;
extern std::function<void(std::uint64_t,bool,bool,desktop_input::GeometryReceipt)> pointer_presented;
}
#define __wrap_at1VkEncoderBeginRenderPass source_field_begin_pass
#ifdef AT1_NATIVE_PC_ONLY
#include "../../native_scene_consumer_vulkan.cpp"
#else
#define AT1_NATIVE_AFAIL_HELPERS
#include "../../native_afail_vulkan.cpp"
#endif
#undef __wrap_at1VkEncoderBeginRenderPass
#include "render/gpu/scene/internal.hpp"
#include "render/gpu/rigid-projection.hpp"
#include "render/gpu/visual_scene_output.hpp"
#include "../materials/world_pso_warmup_vulkan.inc"
#include "../textures/world_resource_probe.hpp"

namespace {
bool measure_world{};
bool drew_field_full_feedback{};
std::uint64_t interlock_storage_draws{};
std::uint64_t sprite_interlock_draws{};
At1VkTexture observed_sprite_storage_target{};
unsigned sprite_storage_passes{},sprite_storage_attachment_passes{};
At1VkEncoder rejected_source_clear{};
At1VkTexture rejected_source_clear_attachment{};
At1VkTexture rejected_source_clear_integer{};
unsigned rejected_source_clear_count{};
At1VkEncoder rejected_source_rgb{};
At1VkTexture rejected_source_rgb_attachment{};
unsigned rejected_source_rgb_count{};
bool pc_track_materials{};
bool check_unlit_triangles{},reference_unlit_triangles{};
std::unordered_map<At1VkRenderPipeline,bool> unlit_triangle_programs;
std::array<unsigned,2> unlit_triangle_draws{};
unsigned pc_material_draws{};
std::unordered_set<At1VkRenderPipeline> pc_material_pipelines,stock_unlit_pipelines;
unsigned interlock_coverage_draws{},interlock_repeat_draws{},stock_unlit_draws{},repeat_modulate_draws{},covered_repeat_draws{};
std::unordered_set<At1VkRenderPipeline> covered_repeat_pipelines;
std::unordered_set<At1VkRenderPipeline> repeat_modulate_pipelines,paired_repeat_programs;
std::unordered_map<At1VkRenderPipeline,unsigned> paired_repeat_modes;
std::unordered_set<At1VkRenderPipeline> repeat_attachment_programs;
std::unordered_map<At1VkRenderPipeline,unsigned> opaque_repeat_attachment_masks;
std::array<unsigned,4> opaque_repeat_attachment_draws{};
std::array<unsigned,3> paired_repeat_draws{},prepared_vertex_draws{};
std::vector<unsigned> *captured_prepared_sizes{};
std::vector<unsigned> *captured_world_sizes{};
std::unordered_set<At1VkRenderPipeline> prepared_vertex_programs,prepared_vertex_materials;
unsigned world_color_copies{},world_depth_copies{},world_passes{},world_field_passes{};
unsigned world_feedback_gathers{},world_stock_feedback_gathers{},world_stock_feedback_draws{};
std::uint64_t world_fold_pixels{};
unsigned world_raster_draws{},covered_field_passes{},covered_clear_passes{},covered_field_draws{};
At1VkRenderPass covered_field_pass{};
struct IndirectCall {
    At1VkEncoder encoder{};
    At1VkBuffer arguments{},counts{};
    std::uint64_t offset{},count_offset{};
    std::uint32_t capacity{};
};
std::vector<IndirectCall> *capture_indirect_calls{};
At1VkEncoder captured_pass_encoder{};
std::uint64_t world_color_copy_bytes{},world_depth_copy_bytes{},rgba_z_copy_bytes{};
std::array<std::uint64_t,3> measured_seed_plane_bytes{};
unsigned world_compute_dispatches{}, world_visibility_dispatches{}, visibility_dependencies{};
enum class LimitedWorldCaps { none, storage_buffers, dynamic_storage, indirect_feature, indirect_minimum };
LimitedWorldCaps limited_world_caps{};
At1VkDevice retiring_fixture_device{};
At1VkResourceCounts retired_fixture_resources{};
unsigned observed_device_releases{};
bool measure_sampled_images{};
// The Qmap attachment has no sampled view. Observe it through a diagnostic
// copy without changing the strict sampling-only snapshot image contract.
bool readable_feedback_attachment{};
std::uint64_t sampled_image_allocations{},sampled_image_upload_bytes{};
// Independent byte totals for one complete RGBA8 upload at each fixture size.
constexpr std::size_t rgba_2x2_bytes=(2*2+1)*sizeof(std::uint32_t);
constexpr std::size_t rgba_4x2_bytes=(4*2+2+1)*sizeof(std::uint32_t);
constexpr std::size_t rgba_4x4_bytes=(4*4+2*2+1)*sizeof(std::uint32_t);

// Measure actual Vulkan admission, including host-visible parameter suffixes.
// Labels identify production owners without adding counters to their hot paths.
struct AdmissionWork {
    struct Buffers {
        std::uint64_t allocations{},allocation_bytes{},flushes{},flush_bytes{},uploads{},upload_bytes{};
    };
    std::map<std::string,Buffers> buffers;
    std::uint64_t descriptors{},descriptor_entries{},world_descriptors{},camera_descriptors{},pipelines{},raster_materials{};
    Buffers buffer(std::string_view label) const {
        const auto found=buffers.find(std::string(label));
        return found==buffers.end() ? Buffers{} : found->second;
    }
    std::uint64_t buffer_allocations() const {
        std::uint64_t result{};
        for(const auto &[label,work]:buffers)result+=work.allocations;
        return result;
    }
    std::uint64_t buffer_flush_bytes() const {
        std::uint64_t result{};
        for(const auto &[label,work]:buffers)result+=work.flush_bytes;
        return result;
    }
    std::uint64_t buffer_upload_bytes() const {
        std::uint64_t result{};
        for(const auto &[label,work]:buffers)result+=work.upload_bytes;
        return result;
    }
};
AdmissionWork *admission_work{};
std::mutex admission_mutex;
std::unordered_map<At1VkBuffer,std::string> admission_buffer_labels;
struct AdmissionMeasure {
    AdmissionWork *previous{};
    explicit AdmissionMeasure(AdmissionWork &work) {
        const std::lock_guard lock(admission_mutex);
        previous=std::exchange(admission_work,&work);
    }
    ~AdmissionMeasure() {
        const std::lock_guard lock(admission_mutex);
        admission_work=previous;
    }
};
bool reject_fixture_integer_allocation{};
unsigned rejected_fixture_integer_allocations{};
std::uint64_t fixture_integer_allocations{},fixture_integer_bytes{};
struct FixtureRawDepthWork { std::uint64_t attachment_passes{},clear_pixels{}; };
FixtureRawDepthWork *fixture_raw_depth_work{};
void observe_raw_depth_pass(At1VkRenderPass pass,const At1VkRenderPassDescriptor *desc) {
    if(!fixture_raw_depth_work || !pass || !desc)return;
    for(const auto &attachment:std::span(desc->colorAttachments,desc->colorAttachmentCount)) {
        if(!attachment.view || at1VkTextureGetFormat(attachment.view)!=At1VkTextureFormat_R32Uint)continue;
        ++fixture_raw_depth_work->attachment_passes;
        if(attachment.loadOp==At1VkLoadOp_Clear)
            fixture_raw_depth_work->clear_pixels+=desc->renderArea[2] ?
                std::uint64_t(desc->renderArea[2])*desc->renderArea[3] :
                std::uint64_t(at1VkTextureGetWidth(attachment.view))*at1VkTextureGetHeight(attachment.view);
    }
}

}

extern "C" At1VkBuffer __real_at1VkDeviceCreateBuffer(At1VkDevice,const At1VkBufferDescriptor *);
extern "C" At1VkBuffer __wrap_at1VkDeviceCreateBuffer(At1VkDevice device,const At1VkBufferDescriptor *desc) {
    const auto buffer=__real_at1VkDeviceCreateBuffer(device,desc);
    if(buffer && desc) {
        const auto label=desc->label.data ? std::string(desc->label.data,
            desc->label.length==AT1_VK_STRLEN ? std::strlen(desc->label.data) : desc->label.length) : std::string{};
        const std::lock_guard lock(admission_mutex);
        admission_buffer_labels[buffer]=label;
        if(admission_work) {
            auto &work=admission_work->buffers[label];
            ++work.allocations;work.allocation_bytes+=desc->size;
        }
    }
    return buffer;
}
extern "C" At1VkBool __real_at1VkBufferFlush(At1VkBuffer,std::uint64_t,std::uint64_t);
extern "C" At1VkBool __wrap_at1VkBufferFlush(At1VkBuffer buffer,std::uint64_t offset,std::uint64_t size) {
    const auto result=__real_at1VkBufferFlush(buffer,offset,size);
    if(result) {
        const std::lock_guard lock(admission_mutex);
        if(admission_work) {
            const auto found=admission_buffer_labels.find(buffer);
            auto &work=admission_work->buffers[found==admission_buffer_labels.end() ? std::string{} : found->second];
            ++work.flushes;work.flush_bytes+=size;
        }
    }
    return result;
}
static thread_local At1VkBuffer rejected_upload{};
extern "C" At1VkBool __real_at1VkUploadBuffer(At1VkDevice,At1VkBuffer,std::uint64_t,const void *,std::size_t);
extern "C" At1VkBool __wrap_at1VkUploadBuffer(At1VkDevice device,At1VkBuffer buffer,std::uint64_t offset,
        const void *data,std::size_t size) {
    if (buffer && buffer==rejected_upload) return false;
    const auto result=__real_at1VkUploadBuffer(device,buffer,offset,data,size);
    if(result) {
        const std::lock_guard lock(admission_mutex);
        if(admission_work) {
            const auto found=admission_buffer_labels.find(buffer);
            auto &work=admission_work->buffers[found==admission_buffer_labels.end() ? std::string{} : found->second];
            ++work.uploads;work.upload_bytes+=size;
        }
    }
    return result;
}
extern "C" At1VkDescriptorSet __real_at1VkDeviceCreateDescriptorSet(At1VkDevice,const At1VkDescriptorSetDescriptor *);
extern "C" At1VkDescriptorSet __wrap_at1VkDeviceCreateDescriptorSet(At1VkDevice device,const At1VkDescriptorSetDescriptor *desc) {
    const auto set=__real_at1VkDeviceCreateDescriptorSet(device,desc);
    if(set && desc) {
        const std::lock_guard lock(admission_mutex);
        if(admission_work) {
            ++admission_work->descriptors;
            admission_work->descriptor_entries+=desc->entryCount;
            const auto &gpu=ps2::renderer::gpu::hw::g_gpu;
            admission_work->world_descriptors+=desc->layout==gpu.world_layout;
            admission_work->camera_descriptors+=desc->layout==gpu.world_camera_layout;
        }
    }
    return set;
}

extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor *);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice device,const At1VkTextureDescriptor *desc) {
    const bool integer=desc && desc->format==At1VkTextureFormat_R32Uint;
    if(integer && std::exchange(reject_fixture_integer_allocation,false)) {
        ++rejected_fixture_integer_allocations;
        return nullptr;
    }
    auto readable=*desc;
    if(readable_feedback_attachment && (desc->usage&At1VkTextureUsage_InputAttachment))
        readable.usage|=At1VkTextureUsage_CopySrc;
    const auto texture=__real_at1VkDeviceCreateTexture(device,&readable);
    world_resource_probe::created(texture,desc);
    if(texture && integer) {
        ++fixture_integer_allocations;
        fixture_integer_bytes+=std::uint64_t(desc->size.width)*desc->size.height*4;
    }
    if(measure_sampled_images && texture &&
        desc->usage==(At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst))
        ++sampled_image_allocations;
    return texture;
}
extern "C" At1VkBool __real_at1VkUploadTexture(At1VkDevice,const At1VkTexelCopyTextureInfo *,
    const void *,std::size_t,const At1VkTexelCopyBufferLayout *,const At1VkExtent3D *);
extern "C" At1VkBool __wrap_at1VkUploadTexture(At1VkDevice device,const At1VkTexelCopyTextureInfo *to,
    const void *data,std::size_t size,const At1VkTexelCopyBufferLayout *layout,const At1VkExtent3D *extent) {
    if(std::exchange(world_resource_probe::refuse_upload,false))return false;
    const auto result=__real_at1VkUploadTexture(device,to,data,size,layout,extent);
    if(result) {
        world_resource_probe::uploaded(size);
        if(measure_sampled_images)sampled_image_upload_bytes+=size;
    }
    return result;
}
extern "C" At1VkBool __real_at1VkUploadRgba8MipChain(At1VkDevice,At1VkTexture,std::uint32_t,const At1VkRgba8MipData *);
extern "C" At1VkBool __wrap_at1VkUploadRgba8MipChain(At1VkDevice device,At1VkTexture texture,
    std::uint32_t count,const At1VkRgba8MipData *mips) {
    if(std::exchange(world_resource_probe::refuse_upload,false))return false;
    const auto result=__real_at1VkUploadRgba8MipChain(device,texture,count,mips);
    if(result) {
        std::size_t bytes=0;
        for(std::uint32_t i=0;i<count;++i)bytes+=mips[i].wordCount*sizeof(std::uint32_t);
        world_resource_probe::uploaded(bytes);
        if(measure_sampled_images)sampled_image_upload_bytes+=bytes;
    }
    return result;
}



extern "C" void __real_at1VkDeviceRelease(At1VkDevice);
extern "C" void __wrap_at1VkDeviceRelease(At1VkDevice device) {
    if (retiring_fixture_device && device==retiring_fixture_device) {
        ++observed_device_releases;
        at1VkGetResourceCounts(device,&retired_fixture_resources);
    }
    __real_at1VkDeviceRelease(device);
}

#ifndef AT1_NATIVE_PC_ONLY
// Independently hold native command recording and the admitted driver submission.
namespace {
struct HeldVisualSubmit;
HeldVisualSubmit *held_visual{};
struct HeldVisualSubmit {
    At1VkSubmissionAdmissionCallback admitted{};
    void *userdata{};
    std::binary_semaphore recording{0},submitting{0};
    std::counting_semaphore<2> release_recording{0},release_driver{0};
    HeldVisualSubmit() { held_visual=this; }
    ~HeldVisualSubmit() {
        if (held_visual==this) {
            release_recording.release();
            release_driver.release();
            finish();
        }
    }
    void finish() {
        ps2::renderer::gpu::post::drain();
        held_visual=nullptr;
    }
    std::atomic<bool> timed_out{};
    bool hold_recording{true};
    static void hold(At1VkSubmissionIndex index,void *data) {
        auto &turn=*static_cast<HeldVisualSubmit *>(data);
        turn.admitted(index,turn.userdata);
        turn.submitting.release();
        if (!turn.release_driver.try_acquire_for(std::chrono::seconds(5))) turn.timed_out=true;
    }
};
}
extern "C" At1VkCommandBuffer __real_at1VkEncoderFinish(At1VkEncoder);
extern "C" At1VkCommandBuffer __wrap_at1VkEncoderFinish(At1VkEncoder encoder) {
    if (auto *held=held_visual;held && std::exchange(held->hold_recording,false)) {
        held->recording.release();
        if (!held->release_recording.try_acquire_for(std::chrono::seconds(5))) held->timed_out=true;
    }
    return __real_at1VkEncoderFinish(encoder);
}
extern "C" At1VkSubmissionIndex __real_at1VkSubmitWithAdmission(At1VkDevice,std::size_t,
    const At1VkCommandBuffer *,At1VkSubmissionAdmissionCallback,void *);
extern "C" At1VkSubmissionIndex __wrap_at1VkSubmitWithAdmission(At1VkDevice device,std::size_t count,
    const At1VkCommandBuffer *commands,At1VkSubmissionAdmissionCallback admitted,void *userdata) {
    if (auto *held=held_visual) {
        held->admitted=admitted;
        held->userdata=userdata;
        return __real_at1VkSubmitWithAdmission(device,count,commands,HeldVisualSubmit::hold,held);
    }
    return __real_at1VkSubmitWithAdmission(device,count,commands,admitted,userdata);
}

#include "scheduled_picture_vulkan.inc"

namespace ps2::renderer::gpu {
static void staged_source_during_visual_submit() {
    using namespace ::at1::display_resources;
    constexpr unsigned w=640,h=448;
    hw::scene_extent(w,h,w,h);
    Owner owner;
    const auto pages=owner.initialize(0xade000,1,{w,h,ColorFormat::rgb8,DepthFormat::unsigned16},{w,h,true,false});
    publish_display(owner.turn(0,{true,0x80442810u,0},true));
    wait_idle();
    // A native capture can report a failed source recording and continue the
    // ordered stream. Its encoder must stay locally owned until queue handoff.
    {
        using namespace hw::live;
        constexpr unsigned rw=32,rh=16;
        auto bank=make_gen(rw,rh,rw,rh);
        auto ink=std::make_shared<HeldCanvasInk>();
        ink->preserve_alpha=true;
        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size={1,1,1};desc.format=At1VkTextureFormat_RGBA8Unorm;
        desc.usage=At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst;
        ink->texture=at1VkDeviceCreateTexture(g_device,&desc);
        need(ink->texture,"allocate failing source Canvas ink");
        auto scene=std::make_shared<OwnedScene>();
        scene->device=g_device;scene->width=scene->logical_w=rw;
        scene->height=scene->logical_h=rh;scene->projection=1.f;
        scene->clear={21,39,57,93};scene->continuity=scene->layout_generation=1;
        scene->actions.emplace_back(OwnedScene::Canvas{ink,{0,0,rw,rh},
            {at1::native_ui::VisualProducer::dialogue,0xade100,0}});
        scene->prepare_source();
        At1VkResourceCounts before{},after{};
        at1VkGetResourceCounts(g_device,&before);
        const auto submits=g_submits;
        const auto unavailable=std::exchange(hw::g_gpu.canvas_replay,nullptr);
        std::size_t failures=0;
        // The SDK counts pooled native allocations, including idle recorders.
        // More failures than that existing pool expose a missing C-handle release.
        for(std::size_t attempt=0;attempt<=before.encoders;++attempt) {
            bank->defer_visual(scene);
            hw::queue_visual_read(*bank);
            try { submit_until(PresentationClock::time_point::max()); }
            catch(const std::runtime_error &error) {
                failures+=std::string_view(error.what()).find("retained Canvas ink")!=std::string_view::npos;
            }
            // Discard the failed tape explicitly; this does not assert
            // transactional rollback of the source cursor or sampled state.
            hw::scene_submitted();
            g_commands={};g_param_records.clear();g_arena.clear();
            source_stage=SourceStage::unprepared;
        }
        hw::g_gpu.canvas_replay=unavailable;
        at1VkGetResourceCounts(g_device,&after);
        std::printf("SOURCE_ENCODER_FAILURE attempts=%zu before=%zu after=%zu submits=%llu\n",
            before.encoders+1,before.encoders,after.encoders,static_cast<unsigned long long>(g_submits-submits));
        need(failures==before.encoders+1 && before.encoders==after.encoders &&
             g_submits==submits && post::try_idle(),
             "failed source recording releases its encoder before any submit handoff");
    }
    // A conservative physical frontier follows an independently owned
    // numeric source operation. The production bounded path must publish
    // the logical prefix without allocating an encoder or taking a credit.
    {
        auto expr=std::make_shared<scene_source::WorldUvExpression>();
        expr->literal={0x13572468u,0xabcdef01u};
        auto value=std::make_shared<scene_source::WorldUvValue>(expr);
        prepare_world_uv(value);
        fixture_data::upload_rgb24(pages->colors[0].value,w,h,
            std::vector<std::uint8_t>(w*h*3,0x2a));
        const auto before=source_recording_stats;
        const auto submits=g_submits;
        const auto progress=submit_until(PresentationClock::now()+std::chrono::seconds(1));
        need(progress==SourceProgress::more && value->resident() &&
             value->endpoint()==expr->literal && g_submits==submits &&
             source_recording_stats.logical_turns==before.logical_turns+1 &&
             source_recording_stats.empty_encoders==before.empty_encoders &&
             source_recording_stats.canvas_upload_bytes==before.canvas_upload_bytes &&
             source_stage==SourceStage::prepared,
             "consume CPU-only source prefix without a recording credit or canvas upload");
        wait_idle();
        need(source_stage==SourceStage::unprepared && g_submits>submits,
             "physical successor completes on its original ordered frontier");
    }
    g_live_submissions.admit();
    At1VkBufferDescriptor desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size=4;desc.usage=At1VkBufferUsage_CopyDst;desc.memory=At1VkMemory_Readback;
    using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
    Buffer buffer(at1VkDeviceCreateBuffer(g_device,&desc),at1VkBufferRelease);
    need(bool(buffer),"create cross-owner upload readback");
    auto input_desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    input_desc.size=4;
    input_desc.usage=At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst;
    Buffer input(at1VkDeviceCreateBuffer(g_device,&input_desc),at1VkBufferRelease);
    need(bool(input),"create visual copy source");
    At1VkSurfaceImpl target{1,1};
    SurfaceWorker surface(nullptr);
    ::at1::vulkan::UploadStream stream(g_device);
    for (bool source_first:{false,true}) {
        // Each ordering case deliberately leaves exactly one completed but
        // unretired submission below its held encoder. The previous case's
        // RGB24 receipt no longer retires unrelated submissions on read.
        wait_idle();
        surface.acquire(&target);
        surface.wait();
        const auto acquired=surface.take_image();
        need(acquired && acquired->image.texture,"acquire controlled Vulkan drawable");
        const std::uint32_t visual=11,source=source_first ? 33 : 22;
        const auto record_visual=[&] {
            need(can_record(SubmissionTurns::Work::visual),"reserve visual recording credit");
            auto encoder=at1VkBeginDeferredEncoding(g_device);
            need(encoder && at1VkEncoderSealPendingUploads(encoder),"freeze source prefix");
            auto uploads=stream.record(encoder);
            if (!source_first) at1VkUploadBuffer(g_device,input.get(),0,&visual,sizeof visual);
            at1VkEncoderCopyBufferToBuffer(encoder,input.get(),0,buffer.get(),0,4);
            uploads.seal();
            surface.begin_submission(&target,acquired->image.texture);
            post::submit_visual(post::slot(),encoder,1,{1,1,1,SurfaceWorker::Clock::now(),false,&surface});
        };
        const auto record_source=[&] {
            at1VkUploadBuffer(g_device,input.get(),0,&source,sizeof source);
            std::vector<std::uint8_t> rgb(w*h*3,std::uint8_t(source));
            fixture_data::upload_rgb24(pages->colors[0].value,w,h,rgb);
            SourceProgress progress;
            do {
                progress=submit_until(PresentationClock::now()+std::chrono::milliseconds(30));
            } while (progress==SourceProgress::more);
            need(progress==SourceProgress::complete,"record physical FIFO encoder at the ordered head");
        };

        // Leave an older submission unpolled. Its physical completion must
        // free a credit even while the next native worker is stopped.
        auto older_encoder=at1VkBeginEncoding(g_device);
        auto older_command=at1VkEncoderFinish(older_encoder);
        const auto older=g_live_submissions.submit(older_command);
        at1VkCommandBufferRelease(older_command);
        at1VkEncoderRelease(older_encoder);
        const auto timeout=PresentationClock::now()+std::chrono::seconds(5);
        while (at1VkDeviceObserveCompletedPrefix(g_device,older)<older && PresentationClock::now()<timeout)
            std::this_thread::yield();
        need(at1VkDeviceObserveCompletedPrefix(g_device,older)==older &&
             at1VkDeviceGetCompletedSubmissionIndex(g_device)<older,"timeline advances without draining the receipt ledger");
        HeldVisualSubmit held;
        if (source_first) record_source(); else record_visual();
        held.recording.acquire();
        const bool older_unpolled=at1VkDeviceGetCompletedSubmissionIndex(g_device)<older;
        if (source_first) record_visual(); else record_source();
        const auto outstanding=post::g_state->outstanding();
        const auto early_admission=surface.admission();
        const bool visual_credit=can_record(SubmissionTurns::Work::visual);
        const bool source_credit=can_record(SubmissionTurns::Work::source);
        const bool both_recorded=outstanding==2 && !early_admission && !visual_credit && !source_credit;
        submission_turns.cancel(SubmissionTurns::Work::visual);
        submission_turns.cancel(SubmissionTurns::Work::source);
        // A guest read selects its immutable color now. Neither the display
        // pump nor the FIFO consumer may join the held native submit here.
        const CaptureSpan capture{pages,pages->colors[0],3,1,true};
        RasterLease capture_color;
        CapturedTiles captured;
        SourceProgress blocked;
        do {
            blocked=capture_span_until(capture,capture_color,captured,
                                       PresentationClock::now()+std::chrono::milliseconds(20));
        } while(blocked==SourceProgress::more);
        need(blocked==SourceProgress::waiting_worker && capture_color && !captured.storage &&
             !held.timed_out,"capture yields its FIFO head when both submission credits are occupied");
        const auto pinned=capture_color;
        held.release_recording.release();
        held.submitting.acquire();
        const auto visual_index=surface.admission();
        held.release_driver.release();
        held.finish();
        surface.wait();
        const auto shown=surface.take_completion();
        need(shown && shown->status==At1VkStatus_Success && !shown->retired &&
             shown->submitted!=SurfaceWorker::Clock::time_point{} && shown->returned>=shown->submitted,
             "retire the exact admitted drawable after queue submission");
        if(!older_unpolled || !both_recorded || !visual_index || held.timed_out) {
            std::fprintf(stderr,"[held-submit] source_first=%u older_unpolled=%u outstanding=%u early_admission=%llu visual_credit=%u source_credit=%u visual_index=%llu timeout=%u\n",
                unsigned(source_first),unsigned(older_unpolled),outstanding,
                static_cast<unsigned long long>(early_admission),unsigned(visual_credit),unsigned(source_credit),
                static_cast<unsigned long long>(visual_index),unsigned(held.timed_out.load()));
        }
        need(older_unpolled && both_recorded && visual_index && !held.timed_out,
             "both encoders must finish CPU handoff while the first recording is held");
        wait_idle();
        need(source_first ? g_live_submissions.last==visual_index : g_live_submissions.last>visual_index,
             "neither recording may overtake its predecessor");

        SourceProgress progress;
        do {
            progress=capture_span_until(capture,capture_color,captured,
                                        PresentationClock::now()+std::chrono::milliseconds(20));
        } while(progress==SourceProgress::more);
        need(progress==SourceProgress::complete && captured.raster==pinned,
             "resume the selected GPU source after the visual submission");
        const auto guest_rgb=captured.rgb();
        need(guest_rgb.size()==::at1::backdrop::tile_bytes &&
             std::ranges::all_of(guest_rgb,[source](std::uint8_t byte) {return byte==source;}),
             "the guest sees the authored tile after the delayed submission");

        need(at1VkBufferInvalidate(buffer.get(),0,4),"invalidate visual copy readback");
        const auto *mapped=at1VkBufferHostPointer(buffer.get());
        std::uint32_t value{};
        need(mapped,"map visual output");
        std::memcpy(&value,mapped,sizeof value);
        need(value==(source_first ? source : visual),"visual copy must read the ordered source revision");
        std::vector<std::uint32_t> rgba;
        unsigned width{},height{};
        need(read_surface_color(pages->colors[0].value,rgba,width,height) && width==w && height==h &&
             std::ranges::all_of(rgba,[source](unsigned pixel) {return (pixel&0xffffffu)==source*0x010101u;}),
             "source color must contain every physical raster pixel");
    }
    at1VkTextureRelease(std::exchange(scheduled_drawable,nullptr));
    restore_display(nullptr);
    hw::scene_reset(true);
}
}

#endif

extern "C" At1VkStatus __real_at1VkDeviceGetLimits(At1VkDevice,At1VkLimits *);
extern "C" At1VkStatus __wrap_at1VkDeviceGetLimits(At1VkDevice device,At1VkLimits *limits) {
    const auto status=__real_at1VkDeviceGetLimits(device,limits);
    if(status==At1VkStatus_Success) {
        if(limited_world_caps==LimitedWorldCaps::storage_buffers)
            limits->maxStorageBuffersPerShaderStage=std::min(limits->maxStorageBuffersPerShaderStage,4u);
        if(limited_world_caps==LimitedWorldCaps::dynamic_storage)
            limits->maxDynamicStorageBuffersPerPipelineLayout=0;
        if(limited_world_caps==LimitedWorldCaps::indirect_minimum) {
            limits->maxStorageBuffersPerShaderStage=std::min(limits->maxStorageBuffersPerShaderStage,7u);
            limits->maxDynamicStorageBuffersPerPipelineLayout=std::min(limits->maxDynamicStorageBuffersPerPipelineLayout,1u);
        }
    }
    return status;
}
extern "C" At1VkBool __real_at1VkDeviceHasFeature(At1VkDevice,At1VkFeatureName);
extern "C" At1VkBool __wrap_at1VkDeviceHasFeature(At1VkDevice device,At1VkFeatureName feature) {
    if(ps2::renderer::gpu::hw::world_pso_test::immutable_color && feature==At1VkFeatureName_DynamicColorState)return false;
    if(limited_world_caps==LimitedWorldCaps::indirect_feature && feature==At1VkFeatureName_IndirectFirstInstance)
        return false;
    return __real_at1VkDeviceHasFeature(device,feature);
}

static At1VkTexture measured_sprite_target{};
static unsigned sprite_color_copies{};
#include "../materials/battle_gpu_work.inc"
static void count_world_copy(const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    battle_copy_image(b,n);
    if (!measure_world)return;
    const auto format=at1VkTextureGetFormat(b->texture);
    const auto bytes=std::uint64_t(n->width)*n->height*n->depthOrArrayLayers*4;
    if (format==At1VkTextureFormat_RGBA8Unorm || format==At1VkTextureFormat_R32Uint ||
        format==At1VkTextureFormat_Depth32Float)rgba_z_copy_bytes+=bytes;
    if(format==At1VkTextureFormat_RGBA8Unorm)measured_seed_plane_bytes[0]+=bytes;
    if(format==At1VkTextureFormat_R32Uint)measured_seed_plane_bytes[1]+=bytes;
    if(format==At1VkTextureFormat_Depth32Float)measured_seed_plane_bytes[2]+=bytes;
    if (at1VkTextureGetUsage(b->texture)==(At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst)) {
        if (format==At1VkTextureFormat_RGBA8Unorm) { ++world_color_copies; world_color_copy_bytes+=bytes; }
        if (format==At1VkTextureFormat_R32Uint) { ++world_depth_copies; world_depth_copy_bytes+=bytes; }
    }
}
extern "C" void __real_at1VkEncoderCopyTextureToTexture(At1VkEncoder,const At1VkTexelCopyTextureInfo *,
    const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToTexture(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,
    const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    if (measured_sprite_target && a->texture==measured_sprite_target) ++sprite_color_copies;
    count_world_copy(b,n);
    __real_at1VkEncoderCopyTextureToTexture(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTexturePair(At1VkEncoder,const At1VkTexelCopyTextureInfo *,
    const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTexturePair(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,
    const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    for(unsigned i=0;i<2;++i) {
        if (measured_sprite_target && a[i].texture==measured_sprite_target) ++sprite_color_copies;
        count_world_copy(&b[i],n);
    }
    __real_at1VkEncoderCopyTexturePair(e,a,b,n);
}
extern "C" void __real_at1VkEncoderCopyTextureTriple(At1VkEncoder,const At1VkTexelCopyTextureInfo *,
    const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureTriple(At1VkEncoder e,const At1VkTexelCopyTextureInfo *a,
    const At1VkTexelCopyTextureInfo *b,const At1VkExtent3D *n) {
    for(unsigned i=0;i<3;++i) {
        if (measured_sprite_target && a[i].texture==measured_sprite_target) ++sprite_color_copies;
        count_world_copy(&b[i],n);
    }
    __real_at1VkEncoderCopyTextureTriple(e,a,b,n);
}
static std::array<unsigned,4> sprite_clear_area{};
static unsigned sprite_passes{};
static std::optional<bool> sprite_clear_binds_depth;
static void observe_sprite_pass(const At1VkRenderPassDescriptor *desc) {
    if (!measured_sprite_target || !desc || !desc->colorAttachmentCount ||
        desc->colorAttachments[0].view!=measured_sprite_target) return;
    ++sprite_passes;
    if (desc->colorAttachments[0].loadOp==At1VkLoadOp_Clear) {
        std::copy_n(desc->renderArea,4,sprite_clear_area.begin());
        sprite_clear_binds_depth=desc->colorAttachmentCount>1 || desc->depthStencilAttachment;
    }
}
extern "C" At1VkRenderPass __real_at1VkEncoderBeginColorInputPass(At1VkEncoder,const At1VkRenderPassDescriptor *);
extern "C" At1VkRenderPass __real_at1VkEncoderBeginColorInputsPass(At1VkEncoder,const At1VkRenderPassDescriptor *,std::uint32_t);
static unsigned world_local_feedback_passes{},world_repeat_over_draws{};
// A specialized-case oracle must not silently compare the portable path
// against itself. Observe a real draw, without prescribing a draw/pass count.
static bool drew_general_map_feedback{},drew_local_field_feedback{};
static void witness_map_feedback_draw(const At1VkRenderDrawState *state) {
    if (!state || !state->pipeline) return;
    const auto &gpu=ps2::renderer::gpu::hw::g_gpu;
    const bool field_color=state->pipeline==gpu.field_color_interlock;
    const bool sprite=state->pipeline==gpu.sprite_ordered_pipeline;
    sprite_interlock_draws+=sprite;
    const bool field_feedback=state->pipeline==gpu.field_feedback_ordered || state->pipeline==gpu.field_feedback_stock;
    const bool repeat_coverage=state->pipeline==gpu.unlit_coverage_repeat;
    const bool coverage=repeat_coverage || state->pipeline==gpu.unlit_coverage_interlock;
    interlock_storage_draws+=coverage || sprite || state->pipeline==gpu.field_ordered || field_color || (!gpu.map_ordered_local &&
        (field_feedback || state->pipeline==gpu.map_ordered_pipeline || state->pipeline==gpu.map_ordered_stock ||
         state->pipeline==gpu.unlit_ordered_pipeline || state->pipeline==gpu.unlit_ordered_stock));
    if (!measure_world)return;
    drew_field_full_feedback|=field_feedback;
    interlock_coverage_draws+=coverage;
    interlock_repeat_draws+=repeat_coverage;
    stock_unlit_draws+=coverage || stock_unlit_pipelines.contains(state->pipeline);
    covered_repeat_draws+=covered_repeat_pipelines.contains(state->pipeline);
    repeat_modulate_draws+=repeat_modulate_pipelines.contains(state->pipeline);
    if (check_unlit_triangles) {
        const auto program=unlit_triangle_programs.find(state->pipeline);
        if (program!=unlit_triangle_programs.end()) ++unlit_triangle_draws[program->second];
    }
    const auto paired=paired_repeat_modes.find(state->pipeline);
    if (paired!=paired_repeat_modes.end()) {
        const auto mode=paired->second;
        ++paired_repeat_draws.at(mode);
        prepared_vertex_draws.at(mode)+=prepared_vertex_materials.contains(state->pipeline);
        stock_unlit_draws++;
        repeat_modulate_draws+=mode==0;
        covered_field_draws+=mode==1;
        covered_repeat_draws+=mode==1;
        world_stock_feedback_draws+=mode==2;
        world_repeat_over_draws+=mode==2;
    }
    if (const auto opaque=opaque_repeat_attachment_masks.find(state->pipeline);opaque!=opaque_repeat_attachment_masks.end())
        ++opaque_repeat_attachment_draws.at(opaque->second);
    world_stock_feedback_gathers+=state->pipeline==gpu.world_feedback_gather_stock;
    drew_local_field_feedback|=state->pipeline==gpu.field_ordered_read_only || field_color;
    drew_general_map_feedback|=state->pipeline==gpu.map_ordered_pipeline || state->pipeline==gpu.unlit_ordered_pipeline;
    world_stock_feedback_draws+=state->pipeline==gpu.map_ordered_stock || state->pipeline==gpu.unlit_ordered_stock ||
        state->pipeline==gpu.unlit_ordered_repeat_over;
    world_repeat_over_draws+=state->pipeline==gpu.unlit_ordered_repeat_over;
}
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginColorInputsPass(At1VkEncoder encoder,
        const At1VkRenderPassDescriptor *desc,std::uint32_t inputs) {
    const auto pass=__real_at1VkEncoderBeginColorInputsPass(encoder,desc,inputs);
    observe_raw_depth_pass(pass,desc);
    covered_field_pass=nullptr;
    if (battle_gpu_work && pass) ++battle_gpu_work->passes;
    if (capture_indirect_calls) captured_pass_encoder=encoder;
    if (measure_world && pass) {
        ++world_local_feedback_passes;
        ++world_passes;
    }
    return pass;
}
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginColorInputPass(At1VkEncoder encoder,const At1VkRenderPassDescriptor *desc) {
    observe_sprite_pass(desc);
    const auto pass=__real_at1VkEncoderBeginColorInputPass(encoder,desc);
    observe_raw_depth_pass(pass,desc);
    covered_field_pass=nullptr;
    if (battle_gpu_work && pass) ++battle_gpu_work->passes;
    if (capture_indirect_calls) captured_pass_encoder=encoder;
    if (pass && desc && desc->colorAttachmentCount==2 &&
        at1VkTextureGetFormat(desc->colorAttachments[0].view)==At1VkTextureFormat_R32Uint) {
        covered_field_pass=pass;
        ++covered_field_passes;
        covered_clear_passes+=desc->colorAttachments[0].loadOp==At1VkLoadOp_Clear &&
            desc->colorAttachments[1].loadOp==At1VkLoadOp_Clear && desc->depthStencilAttachment &&
            desc->depthStencilAttachment->depthLoadOp==At1VkLoadOp_Clear;
    }
    return pass;
}
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginRenderPass(At1VkEncoder encoder,
        const At1VkRenderPassDescriptor *desc) {
    if (encoder==rejected_source_rgb && desc && desc->colorAttachmentCount==1 &&
        desc->colorAttachments[0].view==rejected_source_rgb_attachment && !desc->depthStencilAttachment) {
        rejected_source_rgb=nullptr;
        ++rejected_source_rgb_count;
        return nullptr;
    }
    if (encoder==rejected_source_clear && desc && desc->colorAttachmentCount &&
        (desc->colorAttachments[0].view==rejected_source_clear_attachment ||
         (desc->colorAttachmentCount==1 && desc->colorAttachments[0].view==rejected_source_clear_integer)) &&
        desc->depthStencilAttachment &&
        desc->depthStencilAttachment->depthLoadOp==At1VkLoadOp_Clear) {
        rejected_source_clear=nullptr;
        ++rejected_source_clear_count;
        return nullptr;
    }
    if(desc && observed_sprite_storage_target && desc->orderedColor==observed_sprite_storage_target) {
        ++sprite_storage_passes;
        sprite_storage_attachment_passes+=bool(desc->colorAttachmentCount || desc->depthStencilAttachment || desc->orderedDepth);
    }
#ifndef AT1_NATIVE_PC_ONLY
    if (retained_drawable && desc && desc->colorAttachmentCount && desc->colorAttachments[0].view==retained_drawable)
        retained_pass_pixels.push_back(desc->renderArea[2] ? desc->renderArea[2]*desc->renderArea[3] :
            at1VkTextureGetWidth(retained_drawable)*at1VkTextureGetHeight(retained_drawable));
#endif
    observe_sprite_pass(desc);
    covered_field_pass=nullptr;
    if (measure_world && desc && desc->label.data) {
        const auto &label=desc->label;
        const auto name=label.length==AT1_VK_STRLEN ? std::string_view(label.data) : std::string_view(label.data,label.length);
        world_passes+=name=="native resident world" || name=="native HiP ordered feedback" ||
            name=="native World ordered feedback" || name=="native World ordered coverage" ||
            name=="native interlock depth publication";
        world_field_passes+=name=="native field gather" || name=="native ordered field resolve" ||
            name=="native ordered field fold" || name=="native ordered field";
        world_feedback_gathers+=name=="native World feedback gather";
        if (name=="native ordered field fold")
            world_fold_pixels+=std::uint64_t(desc->renderArea[2])*desc->renderArea[3];
    }
    if(capture_indirect_calls)captured_pass_encoder=encoder;
    const auto pass=source_field_begin_pass(encoder,desc);
    observe_raw_depth_pass(pass,desc);
    if (battle_gpu_work && pass) ++battle_gpu_work->passes;
    return pass;
}
extern "C" void __real_at1VkRenderPassDrawWithState(At1VkRenderPass,const At1VkRenderDrawState *,
        std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDrawWithState(At1VkRenderPass pass,const At1VkRenderDrawState *state,
        std::uint32_t vertices,std::uint32_t instances,std::uint32_t first,std::uint32_t base_instance) {
    battle_direct_draw(pass,vertices,instances);
    covered_field_draws+=pass && pass==covered_field_pass;
    world_raster_draws+=measure_world;
    witness_map_feedback_draw(state);
    if (captured_prepared_sizes && state && prepared_vertex_materials.contains(state->pipeline)) captured_prepared_sizes->push_back(vertices);
    if (captured_world_sizes && state && paired_repeat_modes.contains(state->pipeline))
        captured_world_sizes->push_back(vertices*instances);
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1VkRenderPassDrawWithState(pass,state,vertices,instances,first,base_instance);
}
extern "C" void __real_at1VkRenderPassDrawIndirectWithState(At1VkRenderPass,const At1VkRenderDrawState *,At1VkBuffer,std::uint64_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDrawIndirectWithState(At1VkRenderPass pass,const At1VkRenderDrawState *state,
        At1VkBuffer arguments,std::uint64_t offset,std::uint32_t count) {
    if (battle_gpu_work && pass) ++battle_gpu_work->indirect_calls;
    if(capture_indirect_calls)capture_indirect_calls->push_back({captured_pass_encoder,arguments,{},offset,0,count});
    world_raster_draws+=measure_world;
    witness_map_feedback_draw(state);
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1VkRenderPassDrawIndirectWithState(pass,state,arguments,offset,count);
}
extern "C" void __real_at1VkRenderPassDrawIndirectCountWithState(At1VkRenderPass,const At1VkRenderDrawState *,
        At1VkBuffer,std::uint64_t,At1VkBuffer,std::uint64_t,std::uint32_t);
extern "C" void __wrap_at1VkRenderPassDrawIndirectCountWithState(At1VkRenderPass pass,const At1VkRenderDrawState *state,
        At1VkBuffer arguments,std::uint64_t offset,At1VkBuffer counts,std::uint64_t count_offset,std::uint32_t capacity) {
    if (battle_gpu_work && pass) ++battle_gpu_work->indirect_calls;
    if(capture_indirect_calls)capture_indirect_calls->push_back({captured_pass_encoder,arguments,counts,offset,count_offset,capacity});
    world_raster_draws+=measure_world;
    witness_map_feedback_draw(state);
    pc_material_draws+=pc_track_materials && state && pc_material_pipelines.contains(state->pipeline);
    __real_at1VkRenderPassDrawIndirectCountWithState(pass,state,arguments,offset,counts,count_offset,capacity);
}
extern "C" At1VkRenderPipeline __real_at1VkDeviceCreateRenderPipeline(
    At1VkDevice,const At1VkRenderPipelineDescriptor *);
extern "C" At1VkRenderPipeline __wrap_at1VkDeviceCreateRenderPipeline(At1VkDevice device,
        const At1VkRenderPipelineDescriptor *desc) {
    if (ps2::renderer::gpu::hw::world_pso_test::refuse_creation(desc)) return nullptr;
    std::optional<bool> unlit;
    At1VkRenderPipelineDescriptor comparison{};
    At1VkFragmentState comparison_fragment{};
    const auto entry_name=[](At1VkStringView entry) {
        return entry.data ? std::string_view(entry.data,entry.length==AT1_VK_STRLEN ?
            std::strlen(entry.data) : entry.length) : std::string_view{};
    };
    if (check_unlit_triangles && desc && desc->vertex.entryPoint.data) {
        const auto name=entry_name(desc->vertex.entryPoint);
        if (name=="vs_world_unlit_model") unlit=false;
        if (name=="vs_world_indirect_unlit_model" || name=="vs_paired_world") unlit=true;
        if (unlit && reference_unlit_triangles && name!="vs_paired_world") {
            comparison=*desc;
            comparison.vertex.entryPoint={*unlit ? "vs_world_indirect_model" : "vs_world_model",AT1_VK_STRLEN};
            if (desc->fragment && entry_name(desc->fragment->entryPoint)=="fs_pc_repeat_modulate") {
                // The general vertex shader supplies the original setup index.
                // Read the reference material through that same interface.
                comparison_fragment=*desc->fragment;
                comparison_fragment.entryPoint={"fs_pc_dual_stock",AT1_VK_STRLEN};
                comparison.fragment=&comparison_fragment;
            }
            desc=&comparison;
        }
    }
    const auto pipeline=__real_at1VkDeviceCreateRenderPipeline(device,desc);
    if(pipeline) {
        const std::lock_guard lock(admission_mutex);
        if(admission_work)++admission_work->pipelines;
    }
    if(pipeline && desc && desc->fragment) {
        const auto name=entry_name(desc->fragment->entryPoint);
        static std::mutex pipeline_tracker;
        const std::lock_guard lock(pipeline_tracker);
        const bool prepared_vertex=entry_name(desc->vertex.entryPoint)=="vs_paired_world" &&
            desc->vertex.bufferCount==1 &&
            desc->vertex.buffers[0].arrayStride==sizeof(ps2::renderer::gpu::hw::PairedWorldVertex) &&
            desc->vertex.buffers[0].attributeCount==sizeof(ps2::renderer::gpu::hw::PairedWorldVertex)/16 &&
            std::ranges::all_of(std::span(desc->vertex.buffers[0].attributes,desc->vertex.buffers[0].attributeCount),[](const auto &attribute){
                return attribute.format==At1VkTextureFormat_RGBA32Uint;
            });
        if (prepared_vertex) prepared_vertex_programs.insert(pipeline);
        else prepared_vertex_programs.erase(pipeline);
        if ((name=="fs_pc_repeat_paired" || name=="fs_pc_repeat_attachment") &&
            (prepared_vertex || entry_name(desc->vertex.entryPoint)=="vs_world_indirect_unlit_model") &&
            desc->fragment->targetCount==2 && desc->fragment->targets[0].format==At1VkTextureFormat_RGBA8Unorm &&
            desc->fragment->targets[1].format==At1VkTextureFormat_R32Uint)
            paired_repeat_programs.insert(pipeline);
        else paired_repeat_programs.erase(pipeline);
        if (name=="fs_pc_repeat_attachment") repeat_attachment_programs.insert(pipeline);
        else repeat_attachment_programs.erase(pipeline);
        if (name=="fs_pc_repeat_modulate") repeat_modulate_pipelines.insert(pipeline);
        else repeat_modulate_pipelines.erase(pipeline);
        if (name=="fs_covered_unlit_repeat") covered_repeat_pipelines.insert(pipeline);
        else covered_repeat_pipelines.erase(pipeline);
        if (name=="fs_pc_unlit_dual_stock" || name=="fs_covered_unlit_stock" ||
            name=="fs_covered_unlit_repeat" || name=="fs_pc_repeat_modulate")
            stock_unlit_pipelines.insert(pipeline);
        else stock_unlit_pipelines.erase(pipeline);
        if (unlit) unlit_triangle_programs[pipeline]=*unlit;
        if(name.starts_with("fs_pc_")) {
            pc_material_pipelines.insert(pipeline);
        }
        else pc_material_pipelines.erase(pipeline);
    }
    return pipeline;
}
extern "C" At1VkRenderPipeline __real_at1VkCreateRasterMaterial(At1VkRenderPipeline,const At1VkRasterMaterialState *);
extern "C" At1VkRenderPipeline __wrap_at1VkCreateRasterMaterial(At1VkRenderPipeline program,
        const At1VkRasterMaterialState *state) {
    const auto material=__real_at1VkCreateRasterMaterial(program,state);
    if(material) {
        const std::lock_guard lock(admission_mutex);
        if(admission_work)++admission_work->raster_materials;
    }
    if (material && state && paired_repeat_programs.contains(program)) paired_repeat_modes[material]=state->parameters[1];
    else paired_repeat_modes.erase(material);
    if (material && state && repeat_attachment_programs.contains(program) && state->colorCount==2 &&
        !state->colors[0].blend) {
        const auto writes=unsigned(state->depthWriteEnabled!=0) |
            (unsigned(state->colors[1].writeMask!=0)<<1);
        opaque_repeat_attachment_masks[material]=writes;
    } else opaque_repeat_attachment_masks.erase(material);
    if (material && prepared_vertex_programs.contains(program)) prepared_vertex_materials.insert(material);
    else prepared_vertex_materials.erase(material);
    if (covered_repeat_pipelines.contains(program)) covered_repeat_pipelines.insert(material);
    else covered_repeat_pipelines.erase(material);
    if (repeat_modulate_pipelines.contains(program)) repeat_modulate_pipelines.insert(material);
    else repeat_modulate_pipelines.erase(material);
    if (stock_unlit_pipelines.contains(program)) stock_unlit_pipelines.insert(material);
    else stock_unlit_pipelines.erase(material);
    if (check_unlit_triangles) {
        const auto unlit=unlit_triangle_programs.find(program);
        if (unlit!=unlit_triangle_programs.end()) unlit_triangle_programs[material]=unlit->second;
    }
    if(pc_material_pipelines.contains(program))pc_material_pipelines.insert(material);
    else pc_material_pipelines.erase(material);
    return material;
}
#ifdef AT1_BENCH_VISIBILITY
namespace {
At1VkEncoder visibility_encoder{};
unsigned visibility_batches{};
}
#endif
extern "C" void __real_at1VkEncoderDispatch(At1VkEncoder,const At1VkComputeDispatch *,std::size_t,const At1VkComputeUse *,std::size_t);
extern "C" void __wrap_at1VkEncoderDispatch(At1VkEncoder encoder,const At1VkComputeDispatch *dispatches,std::size_t count,
                                              const At1VkComputeUse *uses,std::size_t use_count) {
    if (battle_gpu_work) for (const auto &dispatch:std::span(dispatches,count)) {
        ++battle_gpu_work->dispatches;
        const auto groups=std::uint64_t(dispatch.workgroups[0])*dispatch.workgroups[1]*dispatch.workgroups[2];
        battle_gpu_work->workgroups+=groups;
        if (dispatch.pipeline==ps2::renderer::gpu::hw::g_gpu.world_indirect_compute)
            battle_gpu_work->cull_workgroups+=groups;
    }
    if(measure_world) {
        world_compute_dispatches+=count;
        for (const auto &dispatch:std::span(dispatches,count))
            world_visibility_dispatches+=dispatch.pipeline==ps2::renderer::gpu::hw::g_gpu.world_indirect_compute;
    }
    if(measure_world && count && dispatches[0].pipeline==ps2::renderer::gpu::hw::g_gpu.world_indirect_compute)
        visibility_dependencies+=use_count;
#ifdef AT1_BENCH_VISIBILITY
    if(visibility_encoder && count && dispatches[0].pipeline==ps2::renderer::gpu::hw::g_gpu.world_indirect_compute) {
        for(unsigned i=0;i<visibility_batches;++i)
            __real_at1VkEncoderDispatch(visibility_encoder,dispatches,count,uses,use_count);
    }
#endif
    __real_at1VkEncoderDispatch(encoder,dispatches,count,uses,use_count);
}
namespace ps2::renderer::gpu::hw {
namespace {
#ifndef AT1_NATIVE_PC_ONLY
using live::OwnedScene;

void native_depth_owner_fixture() {
    using namespace live;
    constexpr unsigned width=64,height=4,pixels=width*height;
    auto target=make_gen(width,height,width,height);
    auto scratch=make_gen(width,height,width,height);
    const auto submit=[](At1VkEncoder encoder) {
        return submit_replay(encoder,"submit canonical depth fixture");
    };
    const auto depth_clear=[](At1VkEncoder encoder,At1VkTexture view,float value) {
        auto attachment=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        attachment.view=view;attachment.depthLoadOp=At1VkLoadOp_Clear;
        attachment.depthStoreOp=At1VkStoreOp_Store;attachment.depthClearValue=value;
        auto descriptor=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.depthStencilAttachment=&attachment;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&descriptor);
        need(pass,"clear canonical D32 without integer attachment");
        at1VkRenderPassEnd(pass);
    };
    const auto read=[&](At1VkEncoder encoder,SceneDepth &owner,At1VkTexture floating) {
        owner.ensure_integer(encoder,width,height,floating);
        const vulkan_test::Readback buffer(g_device,pixels*4);
        copy_to_buffer(encoder,owner.integer,buffer.get(),{width,height,1},{0,width*4,height});
        const auto producing=submit(encoder);
        std::array<unsigned,pixels> actual{};
        need(buffer.read(sizeof actual,actual.data(),producing),"read demanded integer depth export");
        return actual;
    };
    std::array<unsigned,pixels> color,raw,floating;
    color.fill(0xff563412u);raw.fill(7u);floating.fill(std::bit_cast<unsigned>(7.f/16777216.f));
    auto encoder=at1VkBeginEncoding(g_device);
    surface_resampler.restore(g_device,encoder,
        {target->color,target->depth_owner->integer,target->depth},width,height,color,raw,floating);
    target->depth_owner->native_clear();
    depth_clear(encoder,target->depth,1234.f/16777216.f);
    target->depth_owner->mark_native_depth_write(0xffffu,true);
    LOp draw{};draw.picture_layout=77;
    motion_begin_native(*target,draw);
    need(motion_snapshot_seed(encoder,*target),"retain native D32 prefix");
    need(!target->motion->seed->exact,"native D32 seed has no redundant raw image");
    target->depth_owner->ensure_integer(encoder,width,height,target->depth,{0,0,width/2,height});
    need(target->depth_owner->dirty_integer_==scene_snapshot_batch::Rect{width/2,0,width-width/2,height},
         "a partial raw reader leaves unobserved columns under D32 ownership");
    target->depth_owner->ensure_integer(encoder,width,height,target->depth,{width/2,0,width-width/2,height});
    need(!target->depth_owner->integer_pending(),"both raw read regions together reconcile the full extent");
    need(motion_snapshot_seed(encoder,*target),"retain synchronized native prefix");
    need(!target->motion->seed->exact &&
         target->motion->seed->authority==DepthAuthority::raster,
         "a synchronized quantized Z24 seed still needs only its raster plane");
    submit(encoder);

    // Poison the reusable raw backing. A replay whose integer value is
    // derived from its native seed must not observe this older allocation.
    raw.fill(0xfedcba98u);floating.fill(std::bit_cast<unsigned>(0xffffffu/16777216.f));
    encoder=at1VkBeginEncoding(g_device);
    surface_resampler.restore(g_device,encoder,
        {scratch->color,scratch->depth_owner->integer,scratch->depth},width,height,color,raw,floating);
    const auto output=::at1::vulkan_scene::VisualTarget::retain({77,width,height},77,
        target->color,target->depth,0xffffffu);
    need(bool(output) && record_motion_seed(encoder,*target->motion->seed,*output,*scratch->depth_owner),
         "restore canonical native prefix into reused raw storage");
    const auto restored=read(encoder,*scratch->depth_owner,output->views().depth);
    need(std::ranges::all_of(restored,[](unsigned value){return value==1234u;}),
         "canonical D32 prefix reconstructs every integer value independently of stale storage");

    // A legal imported pair can disagree even when every raw word fits 16
    // bits. Two bounded D32 writers must preserve the raw cells between them.
    raw.fill(7u);floating.fill(std::bit_cast<unsigned>(.375f));
    encoder=at1VkBeginEncoding(g_device);
    surface_resampler.restore(g_device,encoder,{nullptr,target->depth_owner->integer,target->depth},
        width,height,{},raw,floating);
    auto &independent=*target->depth_owner;
    independent.native_clear();independent.native_write(false,7u);
    independent.mark_native_depth_write(0xffffu,true,{0,0,1,1});
    independent.mark_native_depth_write(0xffffu,true,{width-1,0,1,1});
    independent.ensure_integer(encoder,width,height,target->depth,{1,0,width-2,1});
    need(independent.integer_pending() && !independent.raster_supplies_integer(),
         "a partial reader between independent writes cannot certify the full depth");
    const auto separate=read(encoder,independent,target->depth);
    for(unsigned i=0;i<pixels;++i)need(separate[i]==(i==0 || i==width-1 ? 0x600000u : 7u),
        "a full checkpoint export retains independent raw cells outside the written rectangles");

    // Outside native <=24-bit domains, unchanged saturated cells retain
    // their high raw bits. Changed cells must publish the new depth.
    raw.fill(0xfedcba98u);
    for(unsigned i=0;i<pixels;++i)
        floating[i]=std::bit_cast<unsigned>((i&1u ? 9.f : float(0xffffffu))/16777216.f);
    encoder=at1VkBeginEncoding(g_device);
    surface_resampler.restore(g_device,encoder,
        {target->color,target->depth_owner->integer,target->depth},width,height,color,raw,floating);
    target->depth_owner->native_clear();
    target->depth_owner->exact_float_view=true;
    target->depth_owner->z24_range=target->depth_owner->z16_range=false;
    target->depth_owner->mark_native_depth_write();
    const auto mixed=read(encoder,*target->depth_owner,target->depth);
    for(unsigned i=0;i<pixels;++i)
        need(mixed[i]==(i&1u ? 9u : 0xfedcba98u),"raw export preserves untouched saturated cells only");

    // An intervening authored group cannot erase the history of a changed
    // high-bit cell by returning its D32 value to the original saturation.
    encoder=at1VkBeginEncoding(g_device);
    depth_clear(encoder,target->depth,11.f/16777216.f);
    target->depth_owner->mark_native_depth_write();
    SceneAuthoredDepth next(*target->depth_owner,target->depth,width,height,true);
    next.before(encoder);
    depth_clear(encoder,target->depth,float(0xffffffu)/16777216.f);
    next.after();
    const auto changed=read(encoder,*target->depth_owner,target->depth);
    need(std::ranges::all_of(changed,[](unsigned value){return value==0xffffffu;}),
         "authored high-bit transition does not resurrect older integer values");
    // Two independent color banks share one Z identity. Reading the older
    // color may leave the newer one deferred; a surface read of that same
    // color must also publish the newest raw and floating depth.
    scene_reset(true);
    encoder=at1VkBeginEncoding(g_device);
    const auto recipe=[&](unsigned rgba,unsigned exact,float z,SeedRole role=SeedRole::attachment_tuple) {
        color.fill(rgba);raw.fill(exact);floating.fill(std::bit_cast<unsigned>(z));
        surface_resampler.restore(g_device,encoder,{scratch->color,scratch->depth_owner->integer,scratch->depth},
            width,height,color,raw,floating);
        auto &owner=*scratch->depth_owner;
        owner.authority=DepthAuthority::paired;
        owner.z16_range=owner.z24_range=owner.exact_float_view=false;
        motion_begin_native(*scratch,draw);
        need(motion_snapshot_seed(encoder,*scratch,role),"capture distinct source color, R32 and D32");
        return scratch->motion;
    };
    constexpr unsigned first_color=0xb12a40ff,second_color=0x7d902b34,poison_color=0xc00c00ff;
    constexpr unsigned second_raw=0xd3456789;
    constexpr float second_float=.375f;
    const auto first=recipe(first_color,0xabcdef12,.125f);
    const auto second=recipe(second_color,second_raw,second_float);
    const auto color_continuation=recipe(first_color,0xabcdef12,.125f,SeedRole::color_continuation);
    auto sibling=make_gen(width,height,width,height,false);
    sibling->depth_owner=target->depth_owner;sibling->depth=target->depth;
    color.fill(poison_color);
    surface_resampler.restore(g_device,encoder,{sibling->color,nullptr,nullptr},width,height,color,{},{});
    target->defer_visual(first);
    sibling->defer_visual(second);
    constexpr unsigned observations=16;
    const vulkan_test::Readback out(g_device,observations*pixels*4);
    const auto observe=[&](unsigned slot,At1VkTexture image,bool depth=false) {
        copy_to_buffer(encoder,image,out.get(),{width,height,1},{slot*pixels*4,width*4,height},
            depth ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_Undefined);
    };
    queue_visual_read(*target);
    scene_encode(encoder,~0u);
    observe(0,target->color);observe(1,sibling->color);
    queue_visual_read(*target,true);
    // The target's color is already resident. Its surface read still owes
    // the newer peer's ordered depth write and cannot run without an encoder.
    const auto depth_reader=LV.cursor;
    need(!scene_has_logical_prefix(~0u),"clean color exposed a pending shared-Z reader as CPU-only work");
    need(!scene_encode(nullptr,~0u) && LV.cursor==depth_reader && !scene_encoded_work() && sibling->visual_dirty,
         "encoder-free retirement consumed a pending shared-Z producer");
    scene_encode(encoder,~0u);
    observe(2,sibling->color);observe(3,target->depth_owner->integer);observe(4,target->depth,true);

    // A real depth-only clear must settle an older dirty color first. A
    // late color read then leaves the cleared shared depth intact.
    target->defer_visual(second);
    auto &overwrite=push_op(LOp::Draw,sibling.get());
    overwrite.clear_depth=overwrite.surface_layout.depth=true;
    queue_visual_read(*target);
    scene_prepare({});
    scene_encode(encoder,~0u);
    observe(5,target->color);observe(6,target->depth_owner->integer);

    // The newer peer owns shared Z. Its reader leaves the older color
    // continuation deferred, and the later color read preserves both Z planes.
    target->defer_visual(color_continuation);
    sibling->defer_visual(second);
    queue_visual_read(*sibling,true);
    scene_encode(encoder,~0u);
    need(target->visual_dirty,"shared depth reader painted an independent color continuation");
    queue_visual_read(*target);
    scene_encode(encoder,~0u);
    observe(7,target->color);observe(8,target->depth_owner->integer);observe(9,target->depth,true);

    // A masked Canvas bank's complete physical clear initializes Z once.
    // Rebuilding that bank's authored color after another writer must not
    // clear the working depth attachments again.
    auto &clear=push_op(LOp::Draw,target.get());
    clear.motion_clear=std::array<std::uint8_t,4>{4,25,66,87};
    clear.overwrite_canvas_bank=clear.surface_layout.depth=true;
    clear.picture_layout=77;
    scene_prepare({});
    scene_encode(encoder,~0u);
    sibling->defer_visual(second);
    queue_visual_read(*sibling,true);
    scene_encode(encoder,~0u);
    need(target->visual_dirty,"physical clear left an independent color recipe");
    queue_visual_read(*target);
    scene_encode(encoder,~0u);
    observe(10,target->color);observe(11,target->depth_owner->integer);observe(12,target->depth,true);
    auto private_bank=make_gen(width,height,width,height);
    const auto visual=::at1::vulkan_scene::VisualTarget::retain({77,width,height},private_bank->id,
        private_bank->color,private_bank->depth,0xffffffu);
    need(target->pending_visual->record_at(0,encoder,*visual),"sample independent output after the peer depth writer");
    observe(13,visual->color());
    visual_target_planes(*visual)->depth_owner->ensure_integer(encoder,width,height,visual->depth());
    observe(14,visual_target_planes(*visual)->depth_owner->integer);
    observe(15,visual->depth(),true);
    const auto producing=submit(encoder);
    scene_submitted();
    std::array<std::array<unsigned,pixels>,observations> results{};
    need(out.read(sizeof results,results.data(),producing),"read interleaved source bank results");
    const std::array expected{first_color,poison_color,second_color,second_raw,
        std::bit_cast<unsigned>(second_float),second_color,0u,
        first_color,second_raw,std::bit_cast<unsigned>(second_float),
        0x57421904u,second_raw,std::bit_cast<unsigned>(second_float),
        0x57421904u,0u,0u};
    for (unsigned i=0;i<observations;++i)
        need(std::ranges::all_of(results[i],[&](unsigned pixel){return pixel==expected[i];}),
             "late color and shared depth must retain their independent ordered pixels");
    // Unregistering the most recent color does not end the lifetime of
    // shared depth. The survivor's later read still observes that producer.
    sibling->defer_visual(first);
    LV.retired.push_back(std::move(sibling));
    scene_submitted();
    encoder=at1VkBeginEncoding(g_device);
    queue_visual_read(*target,true);
    scene_encode(encoder,~0u);
    const auto after_retirement=read(encoder,*target->depth_owner,target->depth);
    need(std::ranges::all_of(after_retirement,[](unsigned pixel){return pixel==0xabcdef12u;}),
         "retiring the last color writer lost a live sibling's depth");
    scene_submitted();
    std::cout<<"Native D32 owner: retained prefix, poisoned raw reuse, saturated history and explicit integer reads preserve depth.\n";
}

void persistent_world_source_fixture(bool native_images=false,unsigned depth_format=0x30u,bool reuse_visual=false) {
    using namespace live;
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr unsigned depth=32;
    constexpr Quad shape{2,2,18,17};
    constexpr float shift=24.f;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    hw::scene_reset(true);

    hw::scene_extent(width,height,width,height);
    auto state=gpu::state(0,PSMCT32,width,height);
    state.prim=3;
    state.ctx[0].zbuf=0x80|(std::uint64_t(depth_format&15u)<<24);
    state.ctx[0].test=0x50000; // Always Z; no blend, alpha test or texture.
    state.ctx[0].scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
    initialize_fixture_target(state);
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    for(unsigned i=0;i<3;++i) {
        geometry->vertices[i].local={float(shape.x+(i==1 ? shape.w : 0)),
            float(shape.y+(i==2 ? shape.h : 0)),float(depth),1.f};
        geometry->vertices[i].rgba=0x80808080u;
    }
    // The odd and even leg lengths keep pixel centers off the diagonal.
    // Derive every pixel directly from the authored triangle and color.
    using Pixels=std::array<unsigned,plane*3>;
    const auto paint_expected=[shape](Pixels &pixels,unsigned color,float offset,unsigned mask=0) {
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto dx=x+.5-shape.x-offset,dy=y+.5-shape.y;
            if (dx<0 || dy<0 || dx*shape.h+dy*shape.w>=shape.w*shape.h) continue;
            const auto at=y*width+x;
            pixels[at]=(pixels[at]&mask)|(color&~mask);
            pixels[at+plane]=depth;
            pixels[at+2*plane]=std::bit_cast<unsigned>(float(depth)/16777216.f);
        }
    };
    const auto expected_pose=[&](unsigned color,float offset,unsigned mask=0) {
        Pixels result{};
        paint_expected(result,color,offset,mask);
        return result;
    };
    const auto expect_pixels=[](const Pixels &actual,const Pixels &expected,const char *label) {
        const auto [pixel,reference]=std::mismatch(actual.begin(),actual.end(),expected.begin());
        if(pixel==actual.end())return;
        const auto at=unsigned(pixel-actual.begin());
        std::cerr<<label<<": plane="<<at/plane<<" x="<<at%width<<" y="<<(at%plane)/width
                 <<" actual=0x"<<std::hex<<*pixel<<" expected=0x"<<*reference<<std::dec<<'\n';
        need(false,label);
    };
    scene_source::WorldDraw source;
    source.instance=source.resource=77;source.lifetime=55;source.frame=1;
    source.geometry=geometry;source.prim=3;source.space=scene_source::WorldSpace::world;
    source.source.version=scene_source::qmap_version;source.source.kind=scene_source::actor_strip;
    source.source.camera.identity=source.source.camera.generation=source.source.camera.sample=1;
    source.source.camera.view=source.source.camera.projection=identity;
    source.tint=0x80000080u;

    const auto read=[&](At1VkEncoder encoder,const Gen &target,SceneDepth *visual_depth=nullptr) {
        auto &depth=visual_depth ? *visual_depth : *target.depth_owner;
        depth.ensure_integer(encoder,width,height,target.depth);
        std::array<unsigned,plane*3> pixels{};
        const vulkan_test::Readback output(g_device,sizeof pixels);
        copy_planes(encoder,output.get(),std::array{target.color,depth.integer,target.depth},width,height,2);
        flush_world_parameters();
        const auto commands=at1VkEncoderFinish(encoder);
        need(commands,"finish persistent source pixels");
        const auto prefix_receipt=hw::take_scene_prefix_receipt();
        const auto producing=at1VkSubmit(g_device,1,&commands);
        need(producing,"submit persistent source pixels");
        if (prefix_receipt)prefix_receipt->store(true,std::memory_order_release);
        at1VkCommandBufferRelease(commands);at1VkEncoderRelease(encoder);
        hw::scene_submitted();
        need(output.read(sizeof pixels,pixels.data(),producing),"read persistent source color and both Z planes");
        return pixels;
    };
    const auto submitted=[&] {
        need(bool(hw::scene_read_surface(SC.target().gen->color_resource)),
             "request resident World color and both depth planes");
        hw::scene_prepare();
        // Force every legal yield. Distinct command buffers must produce the
        // same RGBA and both depth planes as the authored triangle oracle.
        for(;;) {
            const auto encoder=at1VkBeginEncoding(g_device);
            if(hw::scene_encode(encoder,~0u,{},std::chrono::steady_clock::time_point::min()))
                return read(encoder,*SC.target().gen);
            if(hw::scene_encoded_work()) {
                auto receipt=hw::take_scene_prefix_receipt();
                const auto command=at1VkEncoderFinish(encoder);
                need(command && at1VkSubmit(g_device,1,&command),"submit partial source tape");
                at1VkCommandBufferRelease(command);
                if(receipt)receipt->store(true,std::memory_order_release);
            }
            at1VkEncoderRelease(encoder);
        }
    };
    const auto replayed=[&](const WorldInstance &node,bool verify_bounded_export=false) {
        auto target=make_gen(width,height,width,height);
        const auto paint=[&](bool bounded) {
            const auto encoder=at1VkBeginEncoding(g_device);
            At1VkRenderPassColorAttachment colors[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            colors[0].view=target->color;colors[1].view=target->depth_owner->integer;
            for(auto &color:colors) {color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;}
            auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=target->depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
            depth.depthClearValue=0.f;
            auto pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            pass.colorAttachmentCount=2;pass.colorAttachments=colors;pass.depthStencilAttachment=&depth;
            const auto clear=at1VkEncoderBeginRenderPass(encoder,&pass);
            at1VkRenderPassEnd(clear);
            if(depth_format==0x32u || depth_format==0x3au)target->depth_owner->native_clear();
            SceneRenderPass world;
            SceneBindings bindings;
            VisualWorldUploads uploads(g_device,encoder,0);
            need(record_world_instance(encoder,world,bindings,node,SampledWorld{node.source.object,node.source.object,node.source.object.source.camera},*target,
                    target->color,target->depth,false,world_model_uniform({node.source.object,node.source.object.source.camera}),uploads),"render a retained source pose");
            need(world.finish(),"finish retained source draw");
            if(bounded) {
                const auto &z=*target->depth_owner;
                need(z.integer_pending() && z.dirty_integer_.area()>0 &&
                     z.dirty_integer_.area()<plane/2,
                     "a visible World triangle must not schedule a full scissor integer-depth export");
            }
            return read(encoder,*target);
        };
        const auto pixels=paint(false);
        if(verify_bounded_export) {
            need(target->depth_owner->sampled_integer_,
                 "first native World paint must serve an actual integer-depth reader");
            // Reuse the same depth owner after an integer read. The paired
            // clear establishes both planes before the next World write.
            // Compare every pixel, including those outside the export.
            need(paint(true)==pixels,
                 "bounded World depth export preserves RGBA, exact R32 and D32");
        }
        return pixels;
    };
    if(reuse_visual) {
        {
            struct Clip final : scene_source::WorldUvAnimation {
                mutable unsigned evaluations{};
                std::array<std::uint32_t,2> sample(std::int64_t time) const override {
                    ++evaluations;
                    return {std::uint32_t(time),0};
                }
            };
            const auto clip=std::make_shared<Clip>();
            const auto expression=std::make_shared<scene_source::WorldUvExpression>();
            expression->frame=1;expression->literal_animation=clip;
            const auto value=std::make_shared<scene_source::WorldUvValue>(expression,expression->frame);
            const auto a=at1VkBeginEncoding(g_device),b=at1VkBeginEncoding(g_device);
            WorldUvSamples first,second;
            const auto left=sample_world_uv_value(a,value,10,first,{});
            const auto right=sample_world_uv_value(b,value,20,second,{});
            need(left && right && left!=right && sample_world_uv_value(a,value,10,first,{})==left &&
                 clip->evaluations==2,"overlapping recordings keep independent sampled UV operands");
            at1VkEncoderRelease(b);
            second.clear();
            need(sample_world_uv_value(a,value,10,first,{})==left && clip->evaluations==2,
                 "discarding another encoder preserves the first UV evaluation");
            at1VkEncoderRelease(a);
        }
        {
            OwnedScene::WorldSamples samples;
            WorldInstance mesh;
            auto &original=mesh.source.object;
            original.program=std::make_shared<const scene_source::WorldModelState>();
            const auto &camera=original.source.camera;
            for (unsigned i=0;i<128;++i)
                samples.append(mesh,{original,original,camera},mesh.program_state(),true);
            need(samples.entries.size()==128 && samples.cameras.size()==1 &&
                 samples.locals.empty() && samples.programs.empty(),"rigid meshes retain one exact camera");
            auto moved=original;
            moved.model[3][0]=3.f;
            moved.source.camera.eye[1]=-0.f;
            auto sampled=mesh.program_state();
            sampled.eye[0]=0.25f;
            samples.append(mesh,{moved,moved,moved.source.camera},sampled,false);
            samples.append(mesh,{moved,moved,moved.source.camera},sampled,false);
            need(samples.cameras.size()==2 && samples.programs.size()==1 &&
                 samples.matches(samples.entries.back(),{moved,moved,moved.source.camera}) &&
                 !samples.matches(samples.entries.back(),{original,original,moved.source.camera}) &&
                 !samples.matches(samples.entries.back(),{moved,moved,camera}),
                 "sampled local inputs and signed camera zero belong to the painted output");
            sampled.eye[0]=0.75f;
            samples.append(mesh,{moved,moved,moved.source.camera},sampled,false);
            need(samples.programs.size()==2 && samples.programs.front().eye[0]==0.25f,
                 "an animated program preserves its earlier sampled UV");
        }
        namespace visual=at1::vulkan_scene;
        auto channel=std::make_shared<scene_source::VisualWorldChannel>();
        visual_state::ObjectOwner owner;
        const auto publish=[&](std::int64_t time,bool cut=false) {
            const scene_source::VisualTime key{1,time};
            auto value=std::make_shared<const scene_source::VisualWorldState>(
                scene_source::VisualWorldState{key,owner.publish(source,key,cut),{},{}});
            channel->publish(value);
            return value;
        };
        source.visual=publish(100);
        source.visual_updates=channel;
        gpu::draw_world_geometry(state,source);
        const auto node=LV.ops.back().world;
        submitted();
        // Each recorder can hold the same source at a different viewport.
        // A following publication of identical parameters keeps each GPU lease.
        {
            WorldInstance copy=*node;
            const auto parameter_encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>(
                at1VkBeginEncoding(g_device),at1VkEncoderRelease);
            need(bool(parameter_encoder),"record the geometry binding for explicit pose parameters");
            admit_world_geometry(copy,parameter_encoder.get());
            Gen chart;
            chart.w=chart.logical_w=width;chart.h=chart.logical_h=height;chart.x_scale=1.f;
            const auto sample=[&](bool physical) {
                auto &preparation=copy.preparation(physical);
                std::optional<WorldDrawParameters> evaluated;
                const auto &pose=sampled_world_uniform(evaluated,copy,
                    {copy.source.object,copy.source.object,copy.source.object.source.camera},chart,physical);
                need(&pose==&preparation.state && pose.parameters[1]==float(chart.w),
                     "World recorder owns the held pose for its actual viewport");
                return world_source_parameters(copy,preparation).slice;
            };
            const auto display_pose=sample(false);
            chart.w=2*width;
            const auto source_pose=sample(true);
            need(display_pose.buffer && source_pose.buffer &&
                 (display_pose.buffer!=source_pose.buffer || display_pose.offset!=source_pose.offset) &&
                 copy.preparations.visual.state.parameters[1]==float(width),
                 "materializing the wider source preserves the display pose and its bytes");
            reset_world_preparation(copy);
            const auto source_again=sample(true);
            chart.w=width;
            const auto display_again=sample(false);
            need(display_again.buffer==display_pose.buffer && display_again.offset==display_pose.offset &&
                 source_again.buffer==source_pose.buffer && source_again.offset==source_pose.offset,
                 "equal republished poses retain each recorder's exact uniform slice");
        }
        const auto make_scene=[&] {
            auto scene=std::make_shared<OwnedScene>();
            scene->device=g_device;scene->continuity=1;
            scene->width=scene->logical_w=width;scene->height=scene->logical_h=height;scene->projection=1.f;
            scene->actions.emplace_back(OwnedScene::World{node});
            return scene;
        };
        // A physical reader first probes the submitted visual image. Its
        // authored animation differs, so it must replay with the same sampled
        // coefficients. Count the actual animation provider, not a mock of
        // the reuse decision, and verify RGBA8, R32Uint and D32 independently.
        {
            struct Clip final : scene_source::WorldAnimation {
                mutable unsigned evaluations{};
                scene_source::Matrix basis;
                float shift{};
                bool sample(std::int64_t time,unsigned,scene_source::Matrix &world,
                            scene_source::Matrix &normal) const override {
                    ++evaluations;
                    world=normal=basis;
                    if(time>=200)world[3][0]=shift;
                    return true;
                }
            };
            auto clip=std::make_shared<Clip>();
            clip->basis=identity;clip->shift=shift;
            auto animated=std::make_shared<WorldInstance>(*node);
            animated->source.object.animation=clip;
            reset_world_preparation(*animated);
            auto scene=make_scene();
            scene->source_time_ns=200;scene->layout_generation=77;
            scene->actions.front()=OwnedScene::World{animated};
            auto display=make_gen(width,height,width,height);
            const auto prior=visual::VisualTarget::retain({77,width,height},display->id,
                display->color,display->depth,0xffffffu);
            auto encoder=at1VkBeginEncoding(g_device);
            need(scene->record_at(100,encoder,*prior),"paint the earlier animation sample");
            expect_pixels(read(encoder,*display,visual_target_planes(*prior)->depth_owner.get()),
                expected_pose(source.tint,0),"earlier visual sample matches its authored triangle");
            scene->recording_submitted(*prior);
            auto bank=make_gen(width,height,width,height);
            bank->defer_visual(scene);
            clip->evaluations=0;
            encoder=at1VkBeginEncoding(g_device);
            materialize_visual_surface(encoder,*bank,true);
            need(clip->evaluations==1,
                 "failed source restore and physical replay share one animation observation");
            expect_pixels(read(encoder,*bank),expected_pose(source.tint,shift),
                "failed source restore paints every authored RGBA, R32 and D32 sample");

            // Several old targets can miss before one output is recorded.
            // Every comparison and that output consume the same observation.
            auto selected=scene->sample_at(200);
            clip->evaluations=0;
            need(!selected->reuse_recording(*scene,*prior) &&
                 !selected->reuse_recording(*scene,*prior),"two old images reject the moved animation");
            auto moved=make_gen(width,height,width,height);
            const auto current=visual::VisualTarget::retain({77,width,height},moved->id,
                moved->color,moved->depth,0xffffffu);
            encoder=at1VkBeginEncoding(g_device);
            need(selected->record_at(encoder,*current),"record the already observed visual sample");
            const auto work=selected->work();
            need(clip->evaluations==1 && work.world_requests==3 && work.world_evaluations==1 &&
                 work.retained_worlds==1,"two failed probes and replay evaluate one World once");
            expect_pixels(read(encoder,*moved,visual_target_planes(*current)->depth_owner.get()),
                expected_pose(source.tint,shift),"one observation supplies exact visual attachment pixels");
            scene->recording_submitted(*current);
            selected.reset();
            clip->evaluations=0;
            auto fresh=scene->sample_at(200);
            need(fresh->reuse_recording(*scene,*current).has_value() && clip->evaluations==1,
                 "another output at the same time starts a fresh numerical observation");
            fresh.reset();

            // Prefix selection also inspects World values. The opening is
            // read once for the exact key and borrowed by all eight draws.
            auto prefix=make_scene();
            prefix->layout_generation=77;
            prefix->actions.assign(8,OwnedScene::World{animated});
            auto physical=make_gen(width,height,width,height);
            const auto target=visual::VisualTarget::retain({77,width,height},physical->id,
                physical->color,physical->depth,0xffffffu);
            reset_physical_prefix();
            clip->evaluations=0;
            encoder=at1VkBeginEncoding(g_device);
            need(prefix->record(200,encoder,*target,physical.get()),"record the sampled physical World prefix");
            need(clip->evaluations==8,"prefix selection and raster evaluate each World exactly once");
            expect_pixels(read(encoder,*physical),expected_pose(source.tint,shift),
                "shared prefix observations preserve every physical attachment sample");
            reset_physical_prefix();
        }
        auto physical_scene=make_scene();
        for (unsigned i=1;i<8;++i)physical_scene->actions.emplace_back(OwnedScene::World{node});
        const auto physical_paint=[&](bool submit,const OwnedScene *scene=nullptr) {
            const auto target=make_gen(width,height,width,height);
            target->surface_layout.color_format=1;target->surface_layout.depth_format=depth_format;
            const auto window=visual::VisualTarget::retain({1,width,height},target->id,
                target->color,target->depth,0xffffffu);
            const auto encoder=at1VkBeginEncoding(g_device);
            const auto &tape=scene ? *scene : *physical_scene;
            need(window && tape.record(100,encoder,*window,target.get()),
                 "record a physical World prefix");
            if (submit)return read(encoder,*target);
            at1VkEncoderRelease(encoder);hw::scene_submitted();
            return std::array<unsigned,plane*3>{};
        };
        reset_physical_prefix();
        const auto full_planes=physical_paint(true);
        physical_paint(false);
        const auto abandoned=physical_prefix.published.load();
        need(physical_prefix.captures==1 && abandoned && !abandoned->submitted->load(),
             "abandoned capture cannot supply physical attachments");
        need(physical_paint(true)==full_planes && physical_prefix.captures==2 &&
             physical_prefix.published.load()!=abandoned && !abandoned->submitted->load(),
             "fresh recording of an abandoned prefix must reproduce all three planes");
        need(physical_paint(true)==full_planes && physical_prefix.restores==1,
             "replayed static World must reproduce RGBA and both depth planes on a different target");
        physical_scene->clear[3]=147;
        need(physical_paint(true)!=full_planes && physical_prefix.restores==1,
             "different starting alpha must invalidate all cached World planes");
        need(physical_prefix.previous && physical_prefix.previous->actions.empty(),
             "changing clear retains no speculative World operands");
        const auto replacement_planes=physical_paint(true);
        need(physical_prefix.captures==2 && physical_prefix.previous->end()==physical_scene->actions.size(),
             "a repeated opening resumes full prefix observation");
        need(physical_paint(true)==replacement_planes && physical_prefix.captures==3 &&
             physical_paint(true)==replacement_planes && physical_prefix.restores==2,
             "the stable replacement captures and restores all three planes");
        reset_physical_prefix();

        // A Screen writer between two four-draw World runs is part of the
        // attachment dependency, not a reason to discard the entire prefix.
        // Compare both Z planes as well as color, including a changed Screen
        // operand that must invalidate the submitted mixed capture.
        {
            auto mixed=make_scene();
            for(unsigned i=1;i<4;++i)mixed->actions.emplace_back(OwnedScene::World{node});
            OwnedScene::RasterSetup setup{};
            setup[0]=512u|2048u;setup[3]=PSMCT24;setup[6]=PSMZ16S;
            setup[7]=1u<<8;setup[23]=0xffffu;setup[32]=91;
            OwnedScene::Draw tile{};
            tile.run.look.zwrite=true;tile.run.look.mask=7;
            tile.run.shapes=1;tile.run.vertices=6;
            tile.run.scissor[2]=width;tile.run.scissor[3]=height;
            const auto v=[](float x,float y) {
                return Vtx{x,y,91.f/16777216.f,90,110,130,128,0,0,1,0,0};
            };
            const std::array corners{v(0,0),v(width/2,0),v(0,height/2),
                                     v(width/2,0),v(width/2,height/2),v(0,height/2)};
            mixed->hold_draw(tile,setup.data(),corners);
            for(unsigned i=0;i<4;++i)mixed->actions.emplace_back(OwnedScene::World{node});
            const auto cold=physical_paint(true,mixed.get());
            need(physical_paint(true,mixed.get())==cold && physical_prefix.captures==1,
                 "capture mixed Screen and World frontier");
            need(physical_paint(true,mixed.get())==cold && physical_prefix.restores==1,
                 "mixed prefix restores all three planes");
            auto changed=make_scene();
            for(unsigned i=1;i<4;++i)changed->actions.emplace_back(OwnedScene::World{node});
            auto altered=corners;
            for(auto &vertex:altered)vertex.r=31;
            changed->hold_draw(tile,setup.data(),altered);
            for(unsigned i=0;i<4;++i)changed->actions.emplace_back(OwnedScene::World{node});
            const auto changed_planes=physical_paint(true,changed.get());
            need(physical_prefix.restores==1,"changed intermediate Screen rejects mixed prefix");
            reset_physical_prefix();
            need(physical_paint(true,changed.get())==changed_planes,
                 "rejected mixed prefix reproduces cold color and depth");
            reset_physical_prefix();
        }

        // The second layer moves on every frame. Its old footprint must be
        // erased as well as its new footprint painted. All lower layers
        // blend, so drawing them twice over a restored image changes RGB.
        {
            constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0xeed200ull;
            constexpr std::array<unsigned,4> texels{0x80808080u,0x80607080u,0x80408080u,0x80808060u};
            gpu::publish_image({{image,0,0},2,2,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(texels.data()),sizeof texels}});
            auto field=gpu::state(0,PSMCT24,width,height);
            field.prim=5u|16u|64u; // Textured fan, source over, always write Z.
            auto &ctx=field.ctx[0];
            ctx.alpha=0x44;ctx.test=0x30000;ctx.zbuf=0x80|(10ull<<24);
            ctx.tex0=(320u*32u)|(1ull<<14)|(1ull<<26)|(1ull<<30)|(1ull<<34);
            ctx.tex1=0x60;
            scene_source::ImageSource field_image{image,0,0};
            scene_source::PaletteSource field_palette{};
            const auto fan=[&](unsigned layer,unsigned frame,Quad box,unsigned tint) {
                auto mesh=std::make_shared<scene_source::WorldGeometry>();
                mesh->revision=frame;mesh->count=4;mesh->topology=scene_source::WorldTopology::fan;
                for(unsigned i=0;i<4;++i) {
                    auto &v=mesh->vertices[i];
                    const float u=float(i==1 || i==2),t=float(i>=2);
                    v.local={float(box.x+u*box.w),float(box.y+t*box.h),float(30+layer),1.f};
                    v.uv={u,t};v.rgba=0x80808080u;
                }
                auto object=source;
                object.visual.reset();object.visual_updates.reset();
                object.instance=object.resource=500+layer;object.frame=frame;
                object.geometry=mesh;object.prim=field.prim;object.tint=tint;
                object.source.kind=scene_source::qmap_quad;
                object.image_source=field_image;object.palette_source=field_palette;
                gpu::draw_world_geometry(field,object);
                return OwnedScene::World{LV.ops.back().world};
            };
            const auto field_scene=[&](unsigned frame,Quad cloud) {
                auto scene=make_scene();
                scene->actions.front()=fan(0,frame,{0,0,width,height},0x78502060u);
                scene->actions.emplace_back(fan(1,frame,cloud,0x60807020u));
                for(unsigned layer=2;layer<10;++layer) {
                    const double inset=layer-2;
                    scene->actions.emplace_back(fan(layer,frame,{inset,16,width-2*inset,16},
                        0x40308010u+layer*0x050003u));
                }
                submitted();
                return scene;
            };
            const auto a=field_scene(1,{2,8,14,6});
            const auto b=field_scene(2,{21,1,14,6});
            const auto c=field_scene(3,{42,2,14,6});
            const auto cold=[&](const auto &scene) {
                reset_physical_prefix();
                return physical_paint(true,scene.get());
            };
            const auto expected_c=cold(c),expected_b=cold(b),expected_a=cold(a);
            constexpr unsigned old=10*width+6,latest=4*width+46,bottom=20*width+32;
            need(expected_a[old]!=expected_c[old] && expected_a[plane+old]==31 &&
                 expected_c[plane+old]==30 && expected_c[plane+latest]==31 &&
                 expected_a[plane+bottom]==39 && expected_a[bottom]==expected_c[bottom],
                 "moving field fan changes color and Z above a dense static background");
            expect_pixels(physical_paint(true,b.get()),expected_b,"capture moving field on second frame");
            expect_pixels(physical_paint(true,c.get()),expected_c,"restore unchanged field and repaint moving fan");
            need(physical_prefix.captures==1 && physical_prefix.restores==1,
                 "a moving second fan still permits one partial background restore");
            reset_physical_prefix();
            // A full indexed page shrunk 8:1. Level zero sees only the red
            // centers. Every footprint from level two on has 1/4 red, 3/4 blue.
            std::array<std::uint8_t,64*64> indices{};
            for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x)
                indices[y*64+x]=x%8>=2 && x%8<6 && y%8>=2 && y%8<6;
            const std::array<unsigned,256> palette{0x80ff0000u,0x800000ffu};
            field_image={image+1,0,0};
            field_palette={{image+2,0,0},0,256,0,0,scene_source::PaletteSource::Order::linear};
            gpu::publish_image({{image+1,0,0},64,64,PSMT8,indices});
            gpu::publish_image({{image+2,0,0},256,1,PSMCT32,
                {reinterpret_cast<const std::uint8_t *>(palette.data()),sizeof palette}});
            ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT8)<<20)|(6ull<<26)|(6ull<<30)|(1ull<<34);
            ctx.clamp=0;
            for(unsigned linear:{0u,1u}) {
                ctx.tex1=linear ? 0x60u : 0u;
                auto sample=make_scene();
                sample->actions.front()=fan(0,4+linear,{0,0,8,8},0x80808080u);
                submitted();
                const auto pixels=cold(sample);
                for(unsigned y=1;y<7;++y)for(unsigned x=1;x<7;++x) {
                    const auto i=y*width+x;
                    need((pixels[i]&0xffffffu)==(linear ? 0xbf0040u : 0xffu) && pixels[plane+i]==30,
                         "indexed STQ fan preserves point samples and uses generated mips for linear minification");
                }
            }
            reset_physical_prefix();
            gpu::retire_images(image+1);gpu::retire_images(image+2);
            gpu::retire_images(image);
        }

        auto room_source=source;
        room_source.source.kind=scene_source::qmap_quad;
        room_source.space=scene_source::WorldSpace::billboard;
        room_source.billboard={identity[0],identity[1],identity[2]};
        gpu::draw_world_geometry(state,room_source);
        auto room=make_scene();
        room->actions.assign(8,OwnedScene::World{LV.ops.back().world});
        submitted();
        const auto visual_target=make_gen(width,height,width,height);
        const auto room_window=visual::VisualTarget::retain({1,width,height},visual_target->id,
            visual_target->color,visual_target->depth,0xffffffu);
        const auto room_paint=[&](const OwnedScene &scene,const OwnedScene *prior=nullptr,std::int64_t time=100) {
            const auto encoder=at1VkBeginEncoding(g_device);
            need(prior ? scene.record_over(*prior,time,encoder,*room_window) : scene.record_at(time,encoder,*room_window),
                 "paint Qmap background");
            const auto pixels=read(encoder,*visual_target,visual_target_planes(*room_window)->depth_owner.get());
            scene.recording_submitted(*room_window);
            return pixels;
        };
        const auto room_planes=room_paint(*room);
        need(room_paint(*room)==room_planes && visual_model_prefix.captures==1,"capture held visual Qmap background");
        need(room_paint(*room)==room_planes && visual_model_prefix.restores==1,"restore Qmap color and both depth planes");

        const auto before_source=physical_prefix.restores;
        need(physical_paint(true,room.get())==room_planes && physical_prefix.restores==before_source+1 &&
             physical_prefix.captures==0,"first source read takes the submitted visual room on all three planes");

        auto actor=source;
        actor.visual.reset();actor.visual_updates.reset();
        actor.tint=0x80800000u;
        actor.model[3]={24,0,16,1};
        gpu::draw_world_geometry(state,actor);
        auto occupied=std::make_shared<OwnedScene>(*room);
        occupied->actions.emplace_back(OwnedScene::World{LV.ops.back().world});
        occupied->geometry_current=false;
        submitted();
        need(room_paint(*occupied,room.get())!=room_planes,"foreground actor must change visible samples");
        need(occupied->geometry==room->geometry && occupied->world_actions==room->world_actions+1,
             "a terminal World roster edit preserves the frozen raster plan but owns its actual count");
        const auto before=rgba_z_copy_bytes;
        measure_world=true;
        const auto vacated=room_paint(*room,occupied.get());
        measure_world=false;
        const auto bytes=rgba_z_copy_bytes-before;
        const auto damage=room->changed_bounds(*room_window);
        need(vacated==room_planes && bytes && bytes<plane*8 && damage &&
             (*damage)[2]<width && (*damage)[3]<height,
             "remove actor by repairing only its prior footprint in the background planes");
        reset_physical_prefix();
        need(physical_paint(true,room.get())==room_planes && physical_paint(true,room.get())==room_planes,
             "publish physical room after a cold transition");
        need(room_paint(*room)==room_planes && visual_model_prefix.restores==1 && visual_model_prefix.captures==0,
             "first visual sample takes the submitted physical room");
        reset_physical_prefix();

        // The visual recorder keeps the trailing Screen writer live while
        // restoring an interleaved World/Screen prefix. Its damage receipt
        // must include both positions when that trailing writer moves.
        {
            constexpr Quad middle{34,4,8,6},left{46,16,6,5},right{52,20,6,5};
            constexpr unsigned middle_color=0x00826e5au,tail_color=0x002f97c3u;
            const auto tile=[&](OwnedScene &scene,Quad box,unsigned color,unsigned z) {
                OwnedScene::RasterSetup setup{};
                setup[0]=512u|2048u;setup[3]=PSMCT24;setup[6]=PSMZ16S;
                setup[7]=1u<<8;setup[23]=0xffffu;setup[32]=z;
                OwnedScene::Draw draw{};
                draw.run.look.zwrite=true;draw.run.look.mask=7;
                draw.run.shapes=1;draw.run.vertices=6;
                draw.run.scissor[2]=width;draw.run.scissor[3]=height;
                const auto vertex=[&](float x,float y) {
                    return Vtx{x,y,float(z)/16777216.f,float(color&255u),float((color>>8)&255u),
                        float((color>>16)&255u),128,0,0,1,0,0};
                };
                const float x=box.x,y=box.y,r=x+box.w,b=y+box.h;
                const std::array corners{vertex(x,y),vertex(r,y),vertex(x,b),
                    vertex(r,y),vertex(r,b),vertex(x,b)};
                scene.hold_draw(draw,setup.data(),corners);
            };
            const auto mixed_scene=[&](Quad tail,unsigned color) {
                auto scene=make_scene();
                scene->actions.assign(4,room->actions.front());
                tile(*scene,middle,color,91);
                for(unsigned i=0;i<4;++i)scene->actions.push_back(room->actions.front());
                tile(*scene,tail,tail_color,123);
                return scene;
            };
            const auto expected=[&](Quad tail,unsigned color) {
                auto result=room_planes;
                // Both rectangles lie outside the authored World triangle.
                // Calculate their RGBA, integer Z and D32 independently of
                // the recorder's capture/restore and geometry-ordinal paths.
                const auto fill=[&](Quad box,unsigned rgb,unsigned z) {
                    for(unsigned y=box.y;y<box.y+box.h;++y)
                        for(unsigned x=box.x;x<box.x+box.w;++x) {
                            const auto at=y*width+x;
                            result[at]=(result[at]&0xff000000u)|rgb;
                            result[at+plane]=z;
                            result[at+2*plane]=std::bit_cast<unsigned>(float(z)/16777216.f);
                        }
                };
                fill(middle,color,91);fill(tail,tail_color,123);
                return result;
            };
            const auto first=mixed_scene(left,middle_color),moved=mixed_scene(right,middle_color);
            const auto first_pixels=expected(left,middle_color),moved_pixels=expected(right,middle_color);
            expect_pixels(room_paint(*first),first_pixels,"cold visual mixed prefix and live suffix");
            const auto discarded=at1VkBeginEncoding(g_device);
            need(first->record_at(100,discarded,*room_window),"record unsubmitted visual mixed prefix");
            const auto abandoned=visual_model_prefix.published.load();
            need(abandoned && visual_model_prefix.captures==1 && !abandoned->submitted->load(),
                 "unsubmitted visual mixed capture has no publication receipt");
            at1VkEncoderRelease(discarded);hw::scene_submitted();
            expect_pixels(room_paint(*first),first_pixels,"replace abandoned visual mixed capture");
            need(visual_model_prefix.captures==2 && !visual_model_prefix.restores &&
                 visual_model_prefix.published.load()!=abandoned && !abandoned->submitted->load(),
                 "abandoned visual mixed prefix cannot supply attachment pixels");
            expect_pixels(room_paint(*first),first_pixels,"restore visual mixed prefix and live suffix");
            need(visual_model_prefix.restores==1,"visual mixed prefix reaches its submitted restore path");
            expect_pixels(room_paint(*moved,first.get()),moved_pixels,"move Screen suffix after restored visual prefix");
            need(visual_model_prefix.restores==2,"moving trailing Screen preserves the mixed prefix");
            const auto changed=moved->changed_bounds(*room_window);
            need(changed && (*changed)[2]*(*changed)[3]<plane/2,
                 "mixed prefix publishes bounded trailing Screen damage");
            const auto [x,y,w,h]=*changed;
            for(unsigned i=0;i<plane;++i)if(i%width<x || i%width>=x+w || i/width<y || i/width>=y+h)
                for(unsigned p=0;p<3;++p)need(first_pixels[i+p*plane]==moved_pixels[i+p*plane],
                    "mixed-prefix damage encloses changed RGBA and both depth planes");
            const auto edited=mixed_scene(right,0x00826e1fu);
            expect_pixels(room_paint(*edited,moved.get()),expected(right,0x00826e1fu),
                          "changed intermediate Screen invalidates visual mixed prefix");
            need(visual_model_prefix.restores==2,"changed visual prefix cannot restore stale Screen pixels");
            reset_physical_prefix();
            expect_pixels(room_paint(*room),room_planes,"return from mixed visual prefix to ordinary room");
            reset_physical_prefix();
        }

        // A held World prefix also owns complete immutable depth. A
        // moving color-only Screen suffix needs only the color repair.
        {
            const auto colored=[&](unsigned x,bool depth) {
                auto composition=std::make_shared<OwnedScene>(*room);
                composition->geometry_current=false;
                OwnedScene::RasterSetup setup{};
                setup[0]=2048u | (depth ? 512u : 0u);
                setup[3]=PSMCT24;setup[6]=PSMZ16S;
                setup[7]=1u<<8;setup[23]=0xffffu;setup[32]=91;
                OwnedScene::Draw tile{};
                tile.run.look.zwrite=depth;tile.run.look.mask=7;
                tile.run.shapes=1;tile.run.vertices=6;
                tile.run.scissor[2]=width;tile.run.scissor[3]=height;
                const auto v=[](float x,float y) {
                    return Vtx{x,y,91.f/16777216.f,90,110,130,128,0,0,1,0,0};
                };
                const auto l=float(x),r=l+6;
                const std::array corners{v(l,16),v(r,16),v(l,21),v(r,16),v(r,21),v(l,21)};
                composition->hold_draw(tile,setup.data(),corners);
                return composition;
            };
            const auto left=colored(46,false),right=colored(52,false),writer=colored(52,true);
            const auto a=room_paint(*left),b=room_paint(*right),z=room_paint(*writer);
            need(a!=b && b!=z && std::equal(a.begin()+plane,a.end(),room_planes.begin()+plane) &&
                 std::equal(b.begin()+plane,b.end(),room_planes.begin()+plane),
                 "color-only World suffix leaves background depth intact");
            reset_physical_prefix();
            expect_pixels(room_paint(*left),a,"cold World prefix color suffix");
            expect_pixels(room_paint(*left),a,"capture complete World prefix");
            need(visual_model_prefix.captures==1,"capture exact World background");
            const auto measure=[&](const OwnedScene &next,const OwnedScene &prior,int time) {
                const auto begin=measured_seed_plane_bytes;
                measure_world=true;
                const auto pixels=room_paint(next,&prior,time);
                measure_world=false;
                auto bytes=measured_seed_plane_bytes;
                for(unsigned i=0;i<bytes.size();++i)bytes[i]-=begin[i];
                return std::pair{pixels,bytes};
            };
            const auto [moving,bytes]=measure(*right,*left,125);
            expect_pixels(moving,b,"World prefix restore moving color suffix");
            std::cout<<"[world-color-only-seed] color="<<bytes[0]<<" raw="<<bytes[1]<<" float="<<bytes[2]<<std::endl;
            need(visual_model_prefix.restores==1 && bytes[0] && !bytes[1] && !bytes[2],
                 "completed World prefix redrawing color does not restore depth");
            const auto [changed_z,writer_bytes]=measure(*writer,*right,150);
            expect_pixels(changed_z,z,"World prefix subsequent Z writer");
            need(writer_bytes[0] && !writer_bytes[1] && !writer_bytes[2],
                 "World prefix depth valid before a genuine writer");
            const auto [restored,restore_bytes]=measure(*left,*writer,175);
            expect_pixels(restored,a,"World prefix restores depth after a writer");
            need(restore_bytes[0] && restore_bytes[1] && restore_bytes[2],
                 "World prefix cannot retain changed depth");
            std::cout<<"[world-color-only-seed] after_writer="<<restore_bytes[0]<<","<<restore_bytes[1]<<","<<restore_bytes[2]<<'\n';
            reset_physical_prefix();
            expect_pixels(room_paint(*room),room_planes,"return to ordinary room after color-only suffix");
            reset_physical_prefix();
        }

        // Freeze the actual Qmap as source feedback, then move one World
        // actor over that input without a Field or World prefix in either tape.
        {
            const auto freeze=at1VkBeginEncoding(g_device);
            auto &z=*visual_target_planes(*room_window)->depth_owner;
            auto background=std::make_shared<OwnedScene::Seed>();
            need(background->prepare(g_device,{width,height,1},{{},false}),"allocate frozen input planes");
            z.ensure_integer(freeze,width,height,room_window->depth());
            copy_seed_attachments(freeze,{width,height,1},{{{room_window->color(),background->color},
                {z.integer,background->exact},{room_window->depth(),background->depth}}});
            background->exact_float_view=z.exact_float_view;
            background->z16_range=z.z16_range;background->z24_range=z.z24_range;
            background->authority=z.authority;
            read(freeze,*visual_target,&z);

            // A color-only moving suffix over the same immutable direct
            // seed should restore only color. Both exact depth representations
            // still belong to this completed output, even at an intermediate
            // sample. A following Z writer must still get the original depth.
            const auto colored=[&](unsigned x,bool depth,const std::shared_ptr<OwnedScene::Seed> &input={}) {
                auto composition=make_scene();
                composition->actions.clear();composition->seed=input ? input : background;
                OwnedScene::RasterSetup setup{};
                setup[0]=2048u | (depth ? 512u : 0u);
                setup[3]=PSMCT24;setup[6]=PSMZ16S;
                setup[7]=1u<<8;setup[23]=0xffffu;setup[32]=91;
                OwnedScene::Draw tile{};
                tile.run.look.zwrite=depth;tile.run.look.mask=7;
                tile.run.shapes=1;tile.run.vertices=6;
                tile.run.scissor[2]=width;tile.run.scissor[3]=height;
                const auto v=[](float x,float y) {
                    return Vtx{x,y,91.f/16777216.f,90,110,130,128,0,0,1,0,0};
                };
                const auto l=float(x),r=l+6;
                const std::array corners{v(l,16),v(r,16),v(l,21),v(r,16),v(r,21),v(l,21)};
                composition->hold_draw(tile,setup.data(),corners);
                return composition;
            };
            auto ink_left=colored(4,false),ink_right=colored(12,false),depth_right=colored(12,true);
            const auto ink_a=room_paint(*ink_left),ink_b=room_paint(*ink_right);
            const auto depth_b=room_paint(*depth_right);
            need(ink_a!=ink_b&&ink_b!=depth_b,"seeded color and depth writers produce distinct samples");
            need(std::equal(ink_a.begin()+plane,ink_a.end(),room_planes.begin()+plane) &&
                 std::equal(ink_b.begin()+plane,ink_b.end(),room_planes.begin()+plane),
                 "color-only seed retains exact raw and floating depth");
            const auto measure_seed=[&](const OwnedScene &next,const OwnedScene *prior,std::int64_t time) {
                const auto begin=measured_seed_plane_bytes;
                measure_world=true;
                const auto pixels=room_paint(next,prior,time);
                measure_world=false;
                auto bytes=measured_seed_plane_bytes;
                for(unsigned i=0;i<bytes.size();++i)bytes[i]-=begin[i];
                return std::pair{pixels,bytes};
            };
            need(room_paint(*ink_left)==ink_a,"paint first color-only suffix");
            const auto [ink_moved,color_bytes]=measure_seed(*ink_right,ink_left.get(),125);
            expect_pixels(ink_moved,ink_b,"moving color-only seed");
            std::cout<<"[visual-color-only-seed] color="<<color_bytes[0]<<" raw="<<color_bytes[1]
                     <<" float="<<color_bytes[2]<<std::endl;
            need(color_bytes[0] && !color_bytes[1] && !color_bytes[2],
                 "same direct seed at intermediate time restores only prior color footprint");
            const auto [depth_moved,depth_bytes]=measure_seed(*depth_right,ink_right.get(),150);
            expect_pixels(depth_moved,depth_b,"next Z writer starts from the still-current seed depth");
            need(depth_bytes[0] && !depth_bytes[1] && !depth_bytes[2],
                 "no seed depth transfers before a writer if its old contents are exact");
            const auto [ink_restored,restored_bytes]=measure_seed(*ink_left,depth_right.get(),175);
            expect_pixels(ink_restored,ink_a,"restore original color and Z after writer");
            need(restored_bytes[0] && restored_bytes[1] && restored_bytes[2],
                 "a previous depth writer cannot reuse the color-only seed proof");
            // A recycled backing version can never inherit a seed proof.
            ++background->revision;
            const auto [revised,revised_bytes]=measure_seed(*ink_right,ink_left.get(),200);
            expect_pixels(revised,ink_b,"changed seed revision retains exact samples");
            need(revised_bytes[0]>=plane*4u && revised_bytes[1]>=plane*4u && revised_bytes[2]>=plane*4u,
                 "changed seed revision forces whole seed restoration");
            std::cout<<"[visual-color-only-seed] after_writer="<<restored_bytes[0]<<","<<restored_bytes[1]
                     <<","<<restored_bytes[2]<<" changed_revision="<<revised_bytes[0]<<","<<revised_bytes[1]
                     <<","<<revised_bytes[2]<<'\n';

            // Exercise the alternate depth ownership modes as well. A
            // deferred uniform clear and a D32-derived raw plane both remain
            // valid after a color-only suffix, without inventing a raw writer.
            auto float_seed=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(background->color);
            at1VkTextureAddRef(background->depth);
            float_seed->color=background->color;float_seed->depth=background->depth;
            float_seed->authority=DepthAuthority::raster;
            auto constant_seed=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(background->color);constant_seed->color=background->color;
            constant_seed->known_depth=SeedDepthValue{13,true};
            constant_seed->exact_float_view=constant_seed->z16_range=constant_seed->z24_range=true;
            for(const auto &input:{float_seed,constant_seed}) {
                const auto l=colored(4,false,input),r=colored(12,false,input),w=colored(12,true,input);
                const auto cold_l=room_paint(*l),cold_r=room_paint(*r),cold_w=room_paint(*w);
                need(room_paint(*l)==cold_l,"initialize alternate seed color-only output");
                const auto [moved,bytes]=measure_seed(*r,l.get(),125);
                expect_pixels(moved,cold_r,"alternate seed preserves both depth planes");
                need(bytes[0] && !bytes[1] && !bytes[2],"alternate seed restores only color");
                const auto [writer,writer_bytes]=measure_seed(*w,r.get(),150);
                expect_pixels(writer,cold_w,"alternate seed remains exact for the next depth writer");
                need(writer_bytes[0] && !writer_bytes[1] && !writer_bytes[2],
                     "alternate seed needs no depth transfer before later writer");
                expect_pixels(room_paint(*l,w.get(),175),cold_l,"restore alternate seed after depth write");
            }

            auto moved=actor;
            moved.model[3][0]=6.f;
            gpu::draw_world_geometry(state,moved);
            const auto moving_node=LV.ops.back().world;
            submitted();
            auto left=make_scene(),right=make_scene();
            left->seed=right->seed=background;
            right->actions.back()=OwnedScene::World{moving_node};
            const auto exact_left=room_paint(*left);
            const auto draw=[&](const OwnedScene *prior) {
                const auto begin=rgba_z_copy_bytes;
                measure_world=true;
                const auto pixels=room_paint(*right,prior);
                measure_world=false;
                return std::pair{pixels,rgba_z_copy_bytes-begin};
            };
            const auto [exact_right,full_bytes]=draw(nullptr);
            need(exact_left!=exact_right && full_bytes>=plane*12,"full seeded pose must move across the background");
            need(room_paint(*left)==exact_left,"return to the first seeded pose");
            const auto [patched,patch_bytes]=draw(left.get());
            const auto changed=right->changed_bounds(*room_window);
            std::cout<<"[visual-source-seed] pixels="<<plane<<" full_copy_bytes="<<full_bytes
                     <<" over_copy_bytes="<<patch_bytes<<" exact="<<(patched==exact_right)<<'\n';
            need(patched==exact_right && patch_bytes<full_bytes && changed,
                 "repair the vacated actor and draw its new pose with fewer attachment transfers");
            const auto [x,y,w,h]=*changed;
            for(unsigned i=0;i<plane;++i)if(i%width<x || i%width>=x+w || i/width<y || i/width>=y+h)
                for(unsigned p=0;p<3;++p)need(exact_left[i+p*plane]==exact_right[i+p*plane],
                    "published damage must enclose every changed color and depth sample");

            // Each visual output owns all three planes. Give the second
            // output different Z and inspect both owners before any repair.
            const auto other=make_gen(width,height,width,height);
            const auto other_window=visual::VisualTarget::retain({1,width,height},other->id,
                other->color,other->depth,0xffffffu);
            auto foreign=make_scene();
            foreign->actions.clear();
            const auto paint_other=[&] {
                const auto recorder=at1VkBeginEncoding(g_device);
                need(foreign->record_at(100,recorder,*other_window),"paint independent raw depth on a second output");
                auto *planes=visual_target_planes(*other_window);
                need(planes && planes->depth_owner,"second output owns its raw-depth plane");
                return read(recorder,*other,planes->depth_owner.get());
            };
            const auto unchanged_first=[&](const Pixels &expected,const char *label) {
                const auto recorder=at1VkBeginEncoding(g_device);
                auto *planes=visual_target_planes(*room_window);
                need(planes && planes->depth_owner,"first output retains its raw-depth plane");
                expect_pixels(read(recorder,*visual_target,planes->depth_owner.get()),expected,label);
            };
            const auto foreign_pixels=paint_other();
            need(!std::equal(foreign_pixels.begin()+plane,foreign_pixels.begin()+2*plane,
                             exact_left.begin()+plane),"second output has distinct depth from the seed");
            unchanged_first(exact_right,"independent output preserves all planes before repairing the first actor");
            need(room_paint(*left,right.get())==exact_left,
                 "a second output cannot corrupt pixels beyond the current actor's repair rectangle");

            // A D32-only seed derives its complete raw plane on first use.
            // That raw plane remains with this output when a second slot
            // paints different depth outside the moving actor's footprint.
            auto derived=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(background->color);
            at1VkTextureAddRef(background->depth);
            derived->color=background->color;
            derived->depth=background->depth;
            derived->authority=DepthAuthority::raster;
            auto derived_scene=make_scene();
            derived_scene->seed=derived;
            const auto derived_pixels=room_paint(*derived_scene);
            auto foreign_depth=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(background->color);
            foreign_depth->color=background->color;
            foreign_depth->known_depth=SeedDepthValue{1234,true};
            foreign->seed=foreign_depth;
            const auto foreign_raw=paint_other();
            Pixels expected_foreign{};
            for(unsigned i=0;i<plane;++i) {
                expected_foreign[i]=room_planes[i];
                expected_foreign[i+plane]=1234;
                expected_foreign[i+2*plane]=std::bit_cast<unsigned>(1234.f/16777216.f);
            }
            expect_pixels(foreign_raw,expected_foreign,"second output owns the uniform seed on every plane");
            need(derived_pixels[plane]!=1234,"second output uses distinct depth outside the actor footprint");
            unchanged_first(derived_pixels,"independent output preserves every derived R32 sample before replay");
            need(room_paint(*derived_scene,derived_scene.get())==derived_pixels,
                 "reuse derived R32 outside the actor after another output paints different depth");
            std::cout<<"[visual-output-planes] pixels="<<plane<<" foreign_raw="<<foreign_raw[plane]
                     <<" foreign_float="<<foreign_raw[2*plane]<<" first_unchanged=1\n";

            // A source clear certifies uniform depth without allocating Z
            // snapshots. Change that input and compare its bounded clear
            // against the full restore, including the old actor position.
            auto uniform=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(background->color);
            uniform->color=background->color;
            uniform->known_depth=SeedDepthValue{13,true};
            uniform->exact_float_view=uniform->z16_range=uniform->z24_range=true;
            const auto prior_left=left;
            left=make_scene();right=make_scene();
            left->seed=right->seed=uniform;
            right->actions.back()=OwnedScene::World{moving_node};
            const auto replaced=room_paint(*left,prior_left.get());
            need(replaced!=exact_left && !left->changed_bounds(*room_window) && room_paint(*left)==replaced,
                 "a different frozen Z must replace the entire input even when RGBA aliases");
            const auto uniform_right=draw(nullptr);
            need(room_paint(*left)==replaced && draw(left.get()).first==uniform_right.first,
                 "bounded clears restore both uniform depth planes under a moving actor");
        }

        // A rapid turn changes both local part charts while the background
        // is retained. Compare the actual raster (RGBA, raw and float Z)
        // against independently recorded exact compositions on both sides
        // of the seal. The delayed image must not mix either endpoint.
        {
            const auto make_actor_scene=[&](bool turned) {
                auto composition=std::make_shared<OwnedScene>(*room);
                composition->continuity=913;
                composition->geometry_current=false;
                for(unsigned part=0;part<2;++part) {
                    auto body=actor;
                    body.resource=body.instance=901+part;
                    body.actor_local_revision=1+part+2*unsigned(turned);
                    body.birth_time={1,0};
                    body.model[3]={float(turned ? 5+part*28 : 23+part*16),
                        float(part*5),16,1};
                    body.tint=part ? 0x80008000u : 0x80800000u;
                    gpu::draw_world_geometry(state,body);
                    composition->actions.emplace_back(OwnedScene::World{LV.ops.back().world});
                    submitted();
                }
                return composition;
            };
            auto before=make_actor_scene(false),after=make_actor_scene(true);
            const auto exact_before=room_paint(*before,nullptr,150);
            const auto exact_after=room_paint(*after,nullptr,200);
            need(exact_before!=exact_after,"rapid HSE turn changes actual visible samples");
            auto saved_roster=std::move(LV.visual_roster);
            auto saved_canvas=std::move(LV.canvas_roster);
            const auto saved_chart=LV.visual_roster_chart;
            const auto saved_revision=LV.visual_roster_revision;
            LV.clear_visual_roster();LV.canvas_roster.clear();LV.visual_roster_chart={};LV.visual_roster_revision=0;
            before->publish_events(100);
            after->publish_events(200);
            need(room_paint(*before,nullptr,100)==exact_before,"first HSE composition must match the exact raster");
            need(room_paint(*after,before.get(),150)==exact_before,
                 "delayed HSE turn must preserve every old color and depth sample");
            need(room_paint(*after,after.get(),200)==exact_after,
                 "partial HSE repaint after a rapid turn must match the full new raster");
            LV.visual_roster=std::move(saved_roster);LV.canvas_roster=std::move(saved_canvas);
            LV.visual_roster_chart=saved_chart;LV.visual_roster_revision=saved_revision;
            reset_physical_prefix();
        }

        // A separate effect can draw before the field with identical matrices.
        // The displayed pick must follow the nominated shot, including on reuse.
        {
            const auto &field=node->source.object.source.camera;
            const auto inspect=[&](const scene_source::Camera &other,scene_source::CameraKey selected,bool usable) {
                auto mixed=make_scene();
                auto auxiliary=std::make_shared<WorldInstance>(*node);
                auxiliary->source.object.source.camera=other;
                reset_world_preparation(*auxiliary);
                mixed->actions.insert(mixed->actions.begin(),OwnedScene::World{auxiliary});
                visual_state::SceneSampleScope scope(nullptr,false,{},{},100,visual_state::SceneHistory::visual,selected);
                room_paint(*mixed);
                const auto recorded=mixed->recorded_sample(*room_window,100);
                const auto reused=mixed->reuse_recording(*mixed,*room_window,150);
                need(reused.has_value(),"mixed-camera paint must be reusable");
                for(const auto *sample:{&recorded,&*reused}) {
                    const auto &camera=sample->camera;
                    need(bool(camera)==usable && (!camera || (camera->identity==field.identity &&
                         camera->generation==field.generation && camera->source_sample==field.sample)),
                         "mixed scene lost the field camera or granted a stale pick");
                }
            };
            const scene_source::CameraKey key{field.identity,field.generation};
            auto other=field;
            other.identity=9;
            inspect(other,key,true);
            inspect(other,{field.identity,field.generation+1},false);
            inspect(other,{field.identity+1,field.generation},false);
            inspect(other,{},false);
            other=field;
            ++other.sample;
            other.view[3][0]+=2.f;
            inspect(other,key,false); // the selected shot itself disagrees
        }

        auto binding=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        binding.visibility=At1VkShaderStage_Fragment;
        binding.type=At1VkDescriptor_SampledImage;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        descriptor.entryCount=1;descriptor.entries=&binding;
        const auto layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&descriptor);
        need(layout,"create cached scene descriptor layout");
        const auto group=[&](At1VkTexture texture) {
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
            entry.textureView=texture;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=layout;desc.entryCount=1;desc.entries=&entry;
            return at1VkDeviceCreateDescriptorSet(g_device,&desc);
        };
        VisualSceneOutput output(g_device,2);
        auto installed=visual::VisualTarget::retain_source({77,width,height},1,SC.target().gen->color,0xffffffu);
        need(bool(installed),"keep the source layout separate from visual target");
        output.publish({},VisualPublication{.target=installed,.scene=make_scene()});
        std::uint64_t paint_serial{};
        const auto paint=[&](VisualSceneOutput::Slot &slot,std::int64_t time,bool reused,bool replace=false) {
            const vulkan_test::Readback buffer(g_device,plane*4);
            const auto encoder=at1VkBeginEncoding(g_device);
            const auto image=output.sample({&slot},{7,at1VkDeviceGetCompletedSubmissionIndex(g_device)},
                time,true,encoder,++paint_serial);
            need(image.reused==reused && image.recording.slot==&slot,"sample chooses the exact expected paint and target");
            if (reused && time==150)need(image.sample.camera.has_value(),"cached World pixels supply their sampled camera");
            copy_to_buffer(encoder,slot.target->color(),buffer.get(),{width,height,1},{0,width*4,height});
            const auto &recording=image.recording;
            if (replace) output.publish({},VisualPublication{.target=installed,.scene=make_scene()});
            const auto command=at1VkEncoderFinish(encoder);
            need(command,"finish visual sample");
            const auto index=at1VkSubmit(g_device,1,&command);
            need(index,"submit visual sample");
            output.submitted(recording,{7,index});
            if (replace) {
                need(slot.recording==recording.scene && slot.recording!=output.scene(),
                     "an admission after FIFO publication belongs to the recorded scene");
            }
            at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
            hw::scene_submitted();
            std::array<unsigned,plane> rgba{};
            need(buffer.read(sizeof rgba,rgba.data(),index),"read exact visual RGBA");
            return std::pair{index,rgba};
        };
        const auto reserve=[&](visual::VisualFence completed) {
            const auto reservation=output.reserve(completed,group);
            return reservation ? reservation->target : nullptr;
        };
        const auto matches=[&](const VisualSceneOutput::Slot &slot,std::int64_t time) {
            return slot.recording ? output.scene()->reuse_recording(*slot.recording,*slot.target,time) : std::nullopt;
        };
        auto *first=reserve({7,0});
        need(first,"reserve first visual target");
        const auto verify_bounds=[&](const auto &slot,const auto &pixels) {
            const auto proof=slot.recording->black_content_bounds(*slot.target);
            need(proof.has_value(),"rigid World triangle must have a bounded black border");
            const auto [left,top,w,h]=*proof;
            need(w<width && h<height,"small triangle must retain a proper subrectangle");
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
                if(x<left || y<top || x>=left+w || y>=top+h)
                    need(!(pixels[y*width+x]&0xffffffu),"outside the certified rectangle must be exactly black");
            return *proof;
        };
        const auto original=paint(*first,100,false,true);
        const auto first_bounds=verify_bounds(*first,original.second);
        const auto red=expected_pose(source.tint,0);
        need(std::equal(original.second.begin(),original.second.end(),red.begin()),"first painted scene matches triangle oracle");

        gpu::draw_world_geometry(state,source);
        const auto republished_node=LV.ops.back().world;
        need(republished_node!=node,"previous recording keeps its World instance leased");
        submitted();
        const auto republished=make_scene();
        republished->actions.front()=OwnedScene::World{republished_node};
        output.publish({},VisualPublication{.target=installed,.scene=republished});
        const auto repeated=paint(*first,150,true); // new publication, advancing time, no raster commands
        need(repeated.second==original.second,"cached image must be pixel-identical");
        const auto fresh=output.reserve({8,repeated.first},group);
        need(fresh && fresh->target!=first,"a stale queue epoch cannot overwrite a retained paint");
        const auto cancelled=at1VkBeginEncoding(g_device);
        const auto stale=output.sample(*fresh,{8,repeated.first},150,true,cancelled,++paint_serial);
        need(!stale.reused,"a stale queue epoch must never reuse scene pixels");
        at1VkEncoderRelease(cancelled);
        auto clipped=std::make_shared<WorldInstance>(*republished_node);
        --clipped->scissor[2];
        auto different_scissor=make_scene();
        different_scissor->actions.front()=OwnedScene::World{clipped};
        output.publish({},VisualPublication{.target=installed,.scene=different_scissor});
        need(!matches(*first,150),"changed World scissor needs fresh fragments");
        output.publish({},VisualPublication{.target=installed,.scene=make_scene()});

        // A live coefficient replacement at the same game time invalidates
        // previous pixels despite identical scene and material identity.
        source.model[3][0]=shift;source.tint=0x80008000u;
        publish(150,true);
        auto *next=reserve({7,original.first});
        need(next && next!=first,"new contents must not overwrite retention through the reused consumer");
        const auto changed=[&] {
            visual_state::SceneSampleScope display;
            need(!matches(*first,150),"same-time moving/recolored World must redraw");
            // The producer edits this exact key after the reuse comparison.
            // The pixels of this output must use the already observed green.
            source.tint=0x80800000u;
            publish(150,true);
            return paint(*next,150,false);
        }();
        need(!matches(*next,150),"the next output must see the new source color");
        source.tint=0x80008000u;
        publish(150,true);
        const auto moved_bounds=verify_bounds(*next,changed.second);
        need(moved_bounds[0]>first_bounds[0],"rigid bounds follow the sampled pose");
        const auto other_generation=visual::VisualTarget::retain(next->target->layout(),next->target->generation()+1,
            next->target->color(),next->target->depth(),0xffffffu);
        need(!output.scene()->black_content_bounds(*other_generation),"same texture with a new generation retires the proof");
        const auto green=expected_pose(source.tint,shift);
        need(std::equal(changed.second.begin(),changed.second.end(),green.begin()),"changed pose redraw matches triangle oracle");

        const auto elsewhere=make_gen(width,height,width,height);
        const auto offscreen=visual::VisualTarget::retain({77,width,height},99,elsewhere->color,elsewhere->depth,0xffffffu);
        const auto unrelated=at1VkBeginEncoding(g_device);
        need(bool(offscreen),"create offscreen target");
        // Source readers can materialize several independently sampled surfaces
        // before a single command buffer is submitted. Every pose allocation
        // in this interval is still owned by this encoder.
        const auto green_sample=output.scene()->recorded_sample(*next->target,150);
        constexpr unsigned poses=7;
        const vulkan_test::Readback pixels(g_device,poses*plane*4);
        for (unsigned sample=0;sample<poses;++sample) {
            source.tint=sample%2 ? 0x80008000u : 0x80800000u;
            publish(150,true);
            need(output.scene()->record_at(150,unrelated,*offscreen),"record the complete batch of offscreen poses");
            copy_to_buffer(unrelated,offscreen->color(),pixels.get(),{width,height,1},{sample*plane*4,width*4,height});
        }
        const auto offscreen_command=at1VkEncoderFinish(unrelated);
        const auto producing=offscreen_command ? at1VkSubmit(g_device,1,&offscreen_command) : 0;
        need(producing,"submit offscreen materialization");
        need(!output.scene()->reusable_recording(*offscreen),"a capture needs its own submission receipt");
        output.scene()->recording_submitted(*offscreen);
        at1VkCommandBufferRelease(offscreen_command);at1VkEncoderRelease(unrelated);hw::scene_submitted();
        std::array<std::array<unsigned,plane>,poses> materialized{};
        need(pixels.read(sizeof materialized,materialized.data(),producing),"read offscreen pose batch");
        const auto blue=expected_pose(0x80800000u,shift);
        for (unsigned sample=0;sample<poses;++sample) {
            const auto &values=materialized[sample];
            const auto &expected=sample%2 ? green : blue;
            need(std::equal(values.begin(),values.end(),expected.begin()),"each retained pose owns the bytes read by its draw");
        }
        need(!matches(*next,150),"a recording to an unrelated target cannot certify window pixels");
        const auto blue_sample=output.scene()->reuse_recording(*output.scene(),*offscreen,150);
        need(blue_sample && green_sample.content && blue_sample->content!=green_sample.content,
             "each target retains the World sample matching its verified pixels");
        source.tint=0x80008000u;
        publish(150,true);
        const auto still_green=matches(*next,150);
        need(still_green && still_green->content==green_sample.content &&
             verify_bounds(*next,changed.second)==moved_bounds,
             "an independent capture preserves the window's submitted World samples and black border");
        need(!output.scene()->reuse_recording(*output.scene(),*offscreen,150),
             "restoring the green window pose cannot reuse the blue capture");

        // The two frozen inputs carry different complete pictures, both with an unknown content hash.
        const auto frozen=[](At1VkTexture color) {
            auto seed=std::make_shared<OwnedScene::Seed>();
            at1VkTextureAddRef(color);
            seed->color=color;
            seed->known_depth=SeedDepthValue{0,true};
            return seed;
        };
        const auto seeded=[&](const auto &seed) {
            auto scene=make_scene();
            scene->actions.clear();
            scene->seed=seed;
            return scene;
        };
        const auto first_seed=frozen(first->target->color());
        output.publish({},VisualPublication{.target=installed,.scene=seeded(first_seed)});
        const auto background=paint(*next,150,false);
        need(background.second==original.second,"frozen source supplies every output pixel");
        need(!output.scene()->black_content_bounds(*next->target),"seed can color pixels anywhere on the target");
        output.publish({},VisualPublication{.target=installed,.scene=seeded(first_seed)});
        need(paint(*next,200,true).second==original.second,"reusing the same frozen input preserves the image");
        output.publish({},VisualPublication{.target=installed,.scene=seeded(frozen(offscreen->color()))});
        need(!matches(*next,200),"a replacement frozen input requires rasterization");
        const auto replacement=paint(*next,200,false);
        need(replacement.second==materialized.back() &&
             std::equal(replacement.second.begin(),replacement.second.end(),blue.begin()),
             "the blue capture supplies every pixel of the replacement frozen source");

        // Two ordinary present targets retain independent complete paints.
        // A returning scene can read its first target after the other one
        // was submitted, even if that other target is still in flight.
        auto solid=[&](std::uint8_t red) {
            auto scene=make_scene();
            scene->actions.clear();
            scene->clear={red,0,0,255};
            return scene;
        };
        output.publish({},VisualPublication{.target=installed,.scene=solid(19)});
        const auto dark=paint(*first,250,false);
        output.publish({},VisualPublication{.target=installed,.scene=solid(227)});
        const auto light=paint(*next,250,false);
        need(dark.second!=light.second,"different complete paints must be observable");
        output.publish({},VisualPublication{.target=installed,.scene=solid(19)});
        need(paint(*first,300,true).second==dark.second,
             "returning paint reused the wrong slot or replayed a complete scene");

        // A same-size layout cut begins a new composition. The old publication
        // owns its earlier pose, including while the new chart is sampled.
        auto old_chart=make_scene();
        old_chart->layout_generation=77;
        old_chart->publish_events(150);
        auto new_chart=solid(19);
        new_chart->layout_generation=78;
        new_chart->publish_events(200);
        output.publish({},VisualPublication{.target=visual::VisualTarget::retain_source({78,width,height},2,SC.target().gen->color,0xffffffu),
            .scene=new_chart});
        auto *after_cut=reserve({7,light.first});
        need(after_cut && paint(*after_cut,150,false).second==dark.second,"prior chart World geometry cannot enter the new composition");
        const auto wrong_chart=at1VkBeginEncoding(g_device);
        bool rejected=false;
        try {old_chart->record_at(150,wrong_chart,*after_cut->target);}
        catch(const std::exception &error) {
            rejected=std::string_view(error.what()).find("Output layout generation")!=std::string_view::npos;
        }
        at1VkEncoderRelease(wrong_chart);
        need(rejected,"a retained World scene identifies its own chart before recording");

        for(unsigned rate:{60u,120u,240u}) {
            output.reset();
            constexpr std::int64_t tick=16'666'668;
            const auto steps=rate/60;
            auto terrain=std::make_shared<WorldInstance>(*node);
            auto &object=terrain->source.object;
            auto camera=object.source.camera;
            camera.time={1,0};
            camera.axes={identity[0],identity[1],identity[2]};
            camera.eye={0,0,0,1};camera.bias_zoom={0,0,1,0};
            visual_state::CameraOwner author;
            author.publish(camera);
            const auto earlier=author.seal(1);
            ++camera.sample;camera.time.time_ns=tick;
            camera.eye[0]=-16.f;camera.view[3][0]=16.f;
            author.publish(camera);
            object.visual=std::make_shared<const scene_source::VisualWorldState>(
                scene_source::VisualWorldState{{1,0},{},{},earlier.curve,earlier.channel});
            object.visual_updates.reset();
            auto motion=make_scene();
            motion->actions.front()=OwnedScene::World{terrain};
            motion->camera_sources={earlier};
            output.publish({},VisualPublication{.target=installed,.scene=motion});
            auto *slot=reserve({7,at1VkDeviceGetCompletedSubmissionIndex(g_device)});
            need(slot,"allocate visual output for the sealed camera trajectory");
            bool revised=false;
            for(unsigned step=0;step<=steps;++step) {
                const auto time=tick*step/steps;
                if(time>tick/2 && !revised) {
                    // This edit is a discrete event at the original timestamp.
                    // It may not pull an already emitted intermediate view back.
                    ++camera.sample;
                    camera.eye[0]=-10.f;camera.view[3][0]=10.f;
                    author.publish(camera);
                    revised=true;
                }
                const auto seal=revised ? author.seal(tick) : earlier;
                visual_state::SceneSampleScope viewing(nullptr,false,{&seal,1},{},time);
                const auto frame=paint(*slot,time,false);
                const auto expected=expected_pose(object.tint,step==steps ? 10.f : float(16*step)/steps);
                if(!std::equal(frame.second.begin(),frame.second.end(),expected.begin()))
                    throw std::runtime_error("World pixels differ from the sealed camera at "+std::to_string(rate)+
                        " FPS, sample "+std::to_string(step));
            }
        }
        output.reset();
        at1VkDescriptorSetLayoutRelease(layout);
        std::puts("PASS scene reuse, layout changes and sealed World camera pixels at 60, 120 and 240 FPS sample times.");
        return;
    }
    if(native_images) {
        // Exercise the source-resource receiver and WorldMaterial encoder.
        // Each source ID supplies its immutable pixel and palette versions.
        constexpr unsigned image_bp=320u*32u,palette_bp=328u*32u;
        constexpr unsigned original=0x80315273u,updated=0x806b2517u;
        const auto upload=[&](unsigned bp,unsigned format,unsigned w,unsigned h,
                              const void *bytes,std::size_t count,unsigned part,unsigned bank=0) {
            gpu::publish_image({{0xadeae0,part,bank},w,h,format,
                {static_cast<const std::uint8_t *>(bytes),count}});
        };
        for(bool indexed:{false,true}) {
            gpu::wait_idle();hw::scene_reset(true);reset_native_images();
            hw::scene_extent(width,height,width,height);initialize_fixture_target(state);
            state.ctx[0].tex0=(image_bp+32u)|(1ull<<14)|(std::uint64_t(indexed?PSMT8:PSMCT32)<<20)|
                (1ull<<26)|(1ull<<30)|(1ull<<34)|(std::uint64_t(palette_bp+32u)<<37);
            state.prim=source.prim=3u|16u;
            source.image_source={0xadeae0,0,0};
            source.palette_source={};
            source.frame=1;source.model=identity;source.tint=0x80808080u;
            source.source.camera.view=source.source.camera.projection=identity;
            source.source.camera.sample=1;
            const auto replace=[&](unsigned color,unsigned bank) {
                if(indexed) {
                    const std::array<std::uint8_t,4> indices{};
                    upload(image_bp,PSMT8,2,2,indices.data(),indices.size(),0);
                    const std::array<unsigned,256> entries=[&] {
                        std::array<unsigned,256> value{};value.fill(color);return value;
                    }();
                    upload(palette_bp,PSMCT32,16,16,entries.data(),sizeof entries,1,bank);
                    source.palette_source={{0xadeae0,1,bank},0,256,0,0,
                        scene_source::PaletteSource::Order::index8};
                } else {
                    const std::array<unsigned,4> texels{color,color,color,color};
                    upload(image_bp,PSMCT32,2,2,texels.data(),sizeof texels,0);
                }
            };
            replace(original,0);
            if(indexed) {
                // An independent inherited palette cannot replace the
                // explicit palette bank selected by this World material.
                std::array<unsigned,256> decoy;decoy.fill(0x80e11ab7u);
                gpu::publish_image({{0xadeae0+320u,1,0},16,16,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(decoy.data()),sizeof decoy}});
                need(gpu::select_palette({{0xadeae0+320u,1,0},0,256,0,0,scene_source::PaletteSource::Order::index8}),"select independent palette");
            }
            std::vector<std::shared_ptr<const WorldInstance>> held;
            std::vector<Pixels> previous_poses;
            for(unsigned frame=0;frame<4;++frame) {
                const auto offset=frame%2 ? shift : 0.f;
                source.source.camera.view[3][0]=offset;
                ++source.source.camera.sample;++source.frame;
                gpu::draw_world_geometry(state,source);
                held.push_back(LV.ops.back().world);
                submitted();
                previous_poses.push_back(expected_pose(original,offset));
                expect_pixels(replayed(*held.back(),frame==0 && depth_format!=0x30u),previous_poses.back(),
                              "native World image follows its camera and exact Z on the covered samples");
                for(unsigned prior=0;prior+1<held.size();++prior)
                    need(replayed(*held[prior])==previous_poses[prior],"camera update changed a retained native World pose");
            }
            replace(updated,1);
            ++source.frame;++source.source.camera.sample;
            gpu::draw_world_geometry(state,source);
            const auto changed=LV.ops.back().world;
            submitted();
            const auto current=expected_pose(updated,source.source.camera.view[3][0]);
            need(replayed(*changed)==current,
                 "WorldMaterial did not consume the new native image or palette revision");
            ps2::state::Writer saved_images;
            gpu::image_state(saved_images);
            const auto saved_source=source;
            gpu::retire_images(source.image_source.object);
            hw::scene_world_retire_range(std::uint32_t(source.resource),1);
            for(unsigned prior=0;prior<held.size();++prior)
                need(replayed(*held[prior])==previous_poses[prior],
                     "retired World pose lost its original image, palette, raw Z or float Z");
            replace(0x80edcba9u,2);
            // A new World instance after state replacement resolves the
            // restored resource values independently of retired GPU materials.
            gpu::wait_idle();hw::scene_reset(true);reset_native_images();
            hw::scene_reset(true);hw::scene_extent(width,height,width,height);initialize_fixture_target(state);
            ps2::state::Reader restore_images(saved_images.out.data(),saved_images.out.size());
            gpu::image_state(restore_images);
            source=saved_source;source.instance+=1000;++source.frame;++source.source.camera.sample;
            gpu::draw_world_geometry(state,source);
            const auto restored=LV.ops.back().world;
            submitted();
            need(replayed(*restored)==current,"native registry restore lost the image or selected palette bank");
        }
        std::puts("Native World images: camera-only reuse, explicit palette banks, held poses and native registry restore preserve RGBA/raw/float Z.");
        return;
    }
    gpu::draw_world_geometry(state,source);
    const auto held=LV.ops.back().world; // An older source endpoint remains in use.
    need(bool(held),"published world draw");
    const auto original_pose=expected_pose(source.tint,0);
    auto latest=original_pose;
    source.model[3][0]=shift;source.tint=0x80008000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift);
    expect_pixels(submitted(),latest,"two queued poses of one instance preserve both colors and depths");
    source.tint=0x80800000u;++source.frame;
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift);
    need(submitted()==latest,"a later instance update changes only its current pose");
    for(unsigned frame=0;frame<3;++frame) {
        ++source.frame;
        gpu::draw_world_geometry(state,source);
        need(submitted()==latest,"unchanged resident source preserves every attachment pixel");
    }
    source.tint=0x80808080u;++source.frame;
    state.ctx[0].frame|=0xffull<<32; // New material preserves the previous red channel.
    gpu::draw_world_geometry(state,source);
    paint_expected(latest,source.tint,shift,0xffu);
    need(submitted()==latest,
         "resident material revision preserves its channel mask and unrelated pixels");

    // The presenter retains both endpoints while the next source is
    // admitted. Keep that overlap through several retirements, plus the
    // independently held first pose above, and replay every old endpoint.

    std::array<std::shared_ptr<const OwnedScene>,2> endpoints;
    std::array<Pixels,2> endpoint_pixels{};
    const auto world_node=[](const OwnedScene &scene) {
        for(const auto &action:scene.actions)
            if(const auto *world=std::get_if<OwnedScene::World>(&action))return world->object;
        throw std::runtime_error("published scene lost its world instance");
    };
    constexpr std::array tints{0x80000080u,0x80008000u,0x80800000u,0x80808080u};
    for(unsigned frame=0;frame<12;++frame) {
        source.resource=frame<6 ? 177 : 178;
        source.model[3][0]=frame%2 ? shift : 0.f;
        source.tint=tints[frame%tints.size()];
        ++source.frame;
        const auto mask=frame%3==1 ? 0xffu : 0u;
        state.ctx[0].frame=(state.ctx[0].frame&0xffffffffull)|(std::uint64_t(mask)<<32);
        gpu::draw_world_geometry(state,source);
        // Establish the same ordered native tape that a source-owned clear
        // starts. The real encoder captures this admitted World action.
        auto &draw=LV.ops.back();
        draw.picture_layout=77;
        motion_begin_native(*draw.g,draw);
        submitted();
        need(bool(SC.target().gen->motion),"source captured its native motion tape");
        std::shared_ptr<const OwnedScene> next=std::move(SC.target().gen->motion);
        SC.target().gen->motion.reset();
        const auto current=expected_pose(source.tint,source.model[3][0],mask);
        expect_pixels(replayed(*world_node(*next)),current,
                      "captured pose uses its current transform, material and both depths");
        if(frame==6) hw::scene_world_retire_range(177,1);
        for(unsigned endpoint=0;endpoint<endpoints.size();++endpoint) if(endpoints[endpoint])
            need(replayed(*world_node(*endpoints[endpoint]))==endpoint_pixels[endpoint],
                 "both retained endpoints stay pixel exact across reuse, material replacement and resource retirement");
        endpoints[frame%endpoints.size()]=std::move(next);
        endpoint_pixels[frame%endpoints.size()]=current;
    }

    hw::scene_world_retire_range(77,1);
    hw::scene_world_retire_range(177,2);
    need(replayed(*held)==original_pose,
         "held pose keeps its original pixels and GPU resources after later draws and retirement");
    std::puts("Persistent World source: queued poses, cycling captured endpoints and an older held pose preserve exact color/raw/float depth.");
}

// A run of overlapping destination readers must preserve the two observed
// prefixes without rasterizing every intermediate prefix on the GPU.
void retained_feedback_prefix_pixels(bool mixed_depth=false,unsigned width=w,unsigned height=h,
                                     At1VkBuffer resident_output={},bool capture=true,bool equal_depth=false) {
    using namespace live;
    constexpr unsigned count=32;
    const auto pixels=std::size_t(width)*height, plane_bytes=pixels*sizeof(unsigned);
    scene_position(0);
    scene_reset(true);
    scene_extent(width,height,w,h);
    initialize_fixture_target(gpu::state(0,PSMCT32));
    const auto stamp=[mixed_depth,equal_depth](unsigned i) {
        if(mixed_depth) {
            // An ordinary opaque draw between feedback groups writes well
            // outside their rectangles. Switching scopes must keep that ink.
            if (i%8==0) return Stamp{43,27,0xff004500u|i,0x1300u+i,0};
            // Each row ends with a strict tie rejection over an earlier Z
            // writer. The lower rows preserve saturated 32-bit integer Z.
            const auto row=i%4,step=i/4,base=row>=2 ? 0xf1234500u : 0x1200u;
            const auto alpha=step%4==0 ? 0x81000000u : 0x21000000u;
            return Stamp{4,3+row*9,alpha|0x431200u|i,base+(step+1)/2,1u+row%3,step%2==0};
        }
        // Odd stamps pass alpha and write color/Z. Even stamps fail alpha
        // and replace color alone. Every triangle overlaps its predecessor.
        return Stamp{4,5,(i%2 ? 0x80000000u : 0x20000000u)|0x00101800u|i,equal_depth ? 100u : 100+i,1};
    };
    for(unsigned i=1;i<=count;++i) triangle(stamp(i),mixed_depth ? 1+(i-1)/(count/2) : i);
    scene_prepare();
    const auto encoder=at1VkBeginEncoding(g_device);
    scene_encode(encoder,0); // initialize the source's physical planes
    LOp start{};
    start.picture_layout=authored_scene::layout.load();
    motion_begin_native(*SC.target().gen,start);

    const auto out=resident_output ? resident_output :
        gpu::make_buffer(6ull*plane_bytes,At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
    const auto first_draw=world_raster_draws,first_depth_copy=world_depth_copies;
    measure_world=true;
    const auto encode_start=std::chrono::steady_clock::now();
    for(unsigned checkpoint=0;checkpoint<2;++checkpoint) {
        scene_encode(encoder,mixed_depth ? checkpoint+1 : (checkpoint+1)*count/2);
        if(capture) copy_native_planes(encoder,out,3ull*plane_bytes*checkpoint,width,height);
        else materialize_native_planes(encoder,width,height);
    }
    measure_world=false;
    const auto draws=world_raster_draws-first_draw;
    const auto command=at1VkEncoderFinish(encoder);
    const auto submit_start=std::chrono::steady_clock::now();
    const auto sequence=at1VkSubmit(g_device,1,&command);
    need(command && sequence,"submit overlapping feedback readers");
    if (width!=w || height!=h) {
        need(at1VkDevicePoll(g_device,true,&sequence),"wait for both QHD checkpoints");
        const auto completed=std::chrono::steady_clock::now();
        using Milliseconds=std::chrono::duration<double,std::milli>;
        std::cout<<"feedback extent="<<width<<'x'<<height<<" readback_bytes="<<(capture ? 6*plane_bytes : 0)
                 <<" encode_ms="<<Milliseconds(submit_start-encode_start).count()
                 <<" submit_to_fence_ms="<<Milliseconds(completed-submit_start).count()<<'\n';
    }
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    scene_submitted();
    std::cout<<"Retained feedback: "<<count<<" overlapping draws, two RGBA/Z checkpoints, "
             <<draws<<" Vulkan draw calls, "<<world_depth_copies-first_depth_copy<<" depth snapshots\n";
    // Two sampled prefixes and split coverage can cost several draws per
    // input. Replaying the entire growing prefix per primitive is quadratic.
    need(draws<=count*6,"feedback submission work exceeded the linear draw budget");
    if(!mixed_depth && !equal_depth)
        need(draws<=4,"each observed solid prefix has only one surviving color and one depth writer");
    if(!capture) return;
    std::vector<unsigned> data(6*pixels);
    need(vulkan_test::capture_buffer(g_device,out,6*plane_bytes,data.data()),"read both ordered feedback checkpoints");
    if(!resident_output) at1VkBufferRelease(out);
    for(unsigned checkpoint=0;checkpoint<2;++checkpoint) {
        const auto last=(checkpoint+1)*count/2;
        for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            unsigned color=0,z=0;
            for(unsigned i=1;i<=last;++i) {
                const auto s=stamp(i);
                const auto dx=(2ll*x+1)*w-2ll*s.x*width;
                const auto dy=(2ll*y+1)*h-2ll*s.y*height;
                if (dx<0 || dy<0 || dx*leg_y*height+dy*leg_x*width>=2ll*leg_x*leg_y*width*height ||
                    s.z<z || (s.z==z && s.greater)) continue;
                if((s.color>>24)>=64) {color=s.color;z=s.z;}
                else if(s.afail==1) color=s.color;
                else if(s.afail==2) z=s.z;
                else color=(color&0xff000000u)|(s.color&0xffffffu);
            }
            const auto at=checkpoint*3*pixels+y*width+x;
            const auto depth=std::bit_cast<unsigned>(float(std::min(z,0xffffffu))/16777216.f);
            if (data[at]!=color || data[at+pixels]!=z || data[at+2*pixels]!=depth) {
                std::cerr<<"feedback checkpoint "<<last<<" pixel "<<x<<','<<y
                         <<" actual RGBA, integer Z, D32 "<<std::hex<<data[at]<<' '<<data[at+pixels]<<' '
                         <<data[at+2*pixels]<<" expected "<<color<<' '<<z<<' '<<depth<<std::dec<<'\n';
                throw std::runtime_error("ordered feedback pixel mismatch");
            }
        }
    }
}

void repeated_feedback_qhd(bool capture_each_frame,bool equal_depth=false) {
    constexpr unsigned width=2560,height=1440;
    const auto out=gpu::make_buffer(6ull*width*height*sizeof(unsigned),At1VkBufferUsage_CopyDst|At1VkBufferUsage_CopySrc);
    need(bool(out),"allocate the reusable QHD checkpoint buffer");
    for(unsigned frame=0;frame<6;++frame) {
        // The initial and final frame check all six planes against the CPU
        // oracle, including when the middle frames measure just rendering.
        const bool capture=capture_each_frame || frame==0 || frame==5;
        std::cout<<"QHD iteration "<<frame<<'\n';
        retained_feedback_prefix_pixels(false,width,height,out,capture,equal_depth);
    }
    at1VkBufferRelease(out);
}

void partial_replay_snapshot_pixels() {
    using namespace live;
    constexpr unsigned width=3200,height=1800;
    constexpr unsigned rgba=0x76543210u,raw_z=0xfedcba98u;
    hw::scene_extent(width,height,width,height);
    auto source=make_gen(width,height,width,height);
    prepare_replay_resources(width,height);
    need(bool(source),"allocate the replay fixture");

    const auto module=at1VkLoadShaderProgram(g_device,At1VkShaderProgram_FixtureReplayRead);
    auto desc=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    desc.compute.module=module;desc.compute.entryPoint={"sample",6};
    const vulkan_test::NativePipelineLayout owner(g_device,{{
        vulkan_test::binding(0,At1VkDescriptor_SampledImage),
        vulkan_test::binding(1,At1VkDescriptor_SampledImage),
        vulkan_test::binding(2,At1VkDescriptor_StorageBuffer)}});
    desc.layout=owner.value;
    const auto pipeline=at1VkDeviceCreateComputePipeline(g_device,&desc);
    need(module && pipeline,"compile the replay pixel reader");
    const auto layout=owner.groups[0];
    using Pixel=std::array<unsigned,2>;
    using Readback=std::array<Pixel,4>;
    const auto result=gpu::make_buffer(sizeof(Readback),At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc);
    At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    for(unsigned i=0;i<std::size(entries);i++) entries[i].binding=i;
    const auto initialize=at1VkBeginEncoding(g_device);
    auto &feedback=replay_feedback(false,width,height);
    const std::array snapshots{feedback.image(initialize,feedback.color,At1VkTextureFormat_RGBA8Unorm),
                               feedback.image(initialize,feedback.depth,At1VkTextureFormat_R32Uint)};
    entries[0].textureView=snapshots[0];
    entries[1].textureView=snapshots[1];
    entries[2].buffer=result;entries[2].size=sizeof(Readback);
    auto binds=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    binds.layout=layout;binds.entryCount=std::size(entries);binds.entries=entries;
    const auto group=at1VkDeviceCreateDescriptorSet(g_device,&binds);
    need(group,"bind the real private replay snapshots");
    submit_replay(initialize,"initialize private replay fixture allocations");

    const Pixel copied{rgba,raw_z},untouched{0xa1b2c3d4u,0x13579bdfu};
    auto layout_bytes=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout_bytes.bytesPerRow=sizeof(std::uint32_t);layout_bytes.rowsPerImage=1;
    const At1VkExtent3D pixel{1,1,1};
    const std::array observed{std::array{17u,11u},std::array{23u,37u},
                              std::array{18u,11u},std::array{3199u,1799u}};
    for(const auto point:observed)for(unsigned plane=0;plane<snapshots.size();++plane) {
        auto destination=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture=snapshots[plane];destination.origin={point[0],point[1],0};
        at1VkUploadTexture(g_device,&destination,&untouched[plane],sizeof(untouched[plane]),
                               &layout_bytes,&pixel);
    }

    const auto run=[&](unsigned x,unsigned y,std::optional<Pixel> new_source) {
        const auto encoder=at1VkBeginEncoding(g_device);
        if(new_source) {
            At1VkRenderPassColorAttachment planes[]{
                AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            planes[0].view=source->color;
            const auto code=(*new_source)[0];
            const auto byte=[code](unsigned shift) { return double((code>>shift)&255u)/255.; };
            planes[0].clearValue={byte(0),byte(8),byte(16),byte(24)};
            planes[1].view=source->depth_owner->integer;
            planes[1].clearValue={double((*new_source)[1]),0,0,0};
            for(auto &plane:planes) {
                plane.loadOp=At1VkLoadOp_Clear;plane.storeOp=At1VkStoreOp_Store;
            }
            auto pass_desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            pass_desc.colorAttachmentCount=2;pass_desc.colorAttachments=planes;pass_desc.snapshotFeedback=true;
            const auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);
            need(pass,"write the reference color and exact Z planes");
            at1VkRenderPassEnd(pass);
        }
        copy_snapshot_box(encoder,{x,y,1,1},source->color,snapshots[0],
                          source->depth_owner->integer,snapshots[1]);
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline;
        dispatch.sets[0]={group,0,nullptr};
        dispatch.workgroups[0]=1;
        dispatch.workgroups[1]=1;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=snapshots[0]}, {.image=snapshots[1]},
            {.buffer=result,.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));

        submit_replay(encoder,"submit partial replay and readback");
        Readback pixels{};
        need(vulkan_test::capture_buffer(g_device,result,sizeof pixels,pixels.data()),"read the replay pixel results");
        return pixels;
    };

    need(run(17,11,copied)==Readback{copied,untouched,untouched,untouched},
         "first partial replay copy did not preserve payload and untouched RGBA/Z sentinels");
    need(run(23,37,std::nullopt)==Readback{copied,copied,untouched,untouched},
         "next partial replay copy lost prior coverage or changed untouched RGBA/Z");
    const Pixel changed{0xf6281bbeu,0xc3ac77ebu};
    need(run(17,11,changed)==Readback{changed,copied,untouched,untouched},
         "later color and exact Z writes must reach the next copy without altering unrequested pixels");
    at1VkDescriptorSetRelease(group);at1VkBufferRelease(result);
    at1VkComputePipelineRelease(pipeline);at1VkShaderModuleRelease(module);
    std::puts("PASS 3200x1800 private replay snapshots: partial RGBA/R32Uint copies preserve nonzero untouched sentinels across submissions.");
}

void viewport_gradient_pixels() {
    constexpr unsigned logical_w=640,logical_h=448;
    constexpr unsigned background=0xff203870;
    const auto render=[=](unsigned width,unsigned height,float scale,bool viewport) {
        gpu::wait_idle();scene_reset(true);
        scene_extent(width,height,logical_w,logical_h,scale!=1.f,scale);
        auto state=gpu::state(0,PSMCT24,logical_w,logical_h);
        const auto clear=gpu::make_sprite({0,0,logical_w,logical_h},background);
        gpu::queue_state(state,clear,0);
        state.prim=3u|8u|64u; // Gouraud triangles, source-over
        state.ctx[0].alpha=0x44;
        std::array<Vertex,4> corners{};
        constexpr std::array rgba{0x28c89696u,0x1ec86464u,0u,0u};
        for(unsigned i=0;i<4;++i) {
            auto &v=corners[i];
            v.x=(i&1u)*logical_w*16;v.y=(i>>1)*logical_h*16;
            v.r=rgba[i];v.g=rgba[i]>>8;v.b=rgba[i]>>16;v.a=rgba[i]>>24;v.q=1.f;
        }
        ++g_setup_generation;
        const auto projection=viewport ? screen_source::Projection::viewport : screen_source::Projection::scene;
        for(unsigned i=0;i<2;++i)gpu::draw(state,corners.data()+i,3,{},0,nullptr,projection);
        auto &batch=gpu::detail::g_batch;
        gpu::hw::scene_batch(gpu::detail::scene_input(batch),batch.mip_selection);
        gpu::detail::reset_batch();
        scene_prepare();
        const vulkan_test::Readback output(g_device,std::uint64_t(width)*height*4);
        const auto encoder=at1VkBeginEncoding(g_device);
        gpu::copy_scene_color(encoder,output.get(),width*4);
        const auto producing=submit_replay(encoder,"submit display-space map gradient");
        scene_submitted();
        std::vector<unsigned> pixels(std::size_t(width)*height);
        need(output.read(pixels.size()*4,pixels.data(),producing),"read authored gradient");
        return pixels;
    };
    for(const auto &[width,height,scale]:{std::tuple{640u,360u,.75f},std::tuple{560u,360u,6.f/7.f}}) {
        const auto unprojected=render(width,height,1.f,false);
        need(render(width,height,1.f,true)==unprojected,"classic rendering must not change");
        const auto wide=render(width,height,scale,true);
        const auto ordinary=render(width,height,scale,false);
        if (wide!=unprojected) {
            const auto [a,b]=std::mismatch(wide.begin(),wide.end(),unprojected.begin());
            std::fprintf(stderr,"gradient %ux%u scale=%g first difference pixel=%zu actual=%08x expected=%08x control=%08x first=[%08x,%08x,%08x]\n",
                width,height,scale,std::size_t(a-wide.begin()),*a,*b,ordinary[a-wide.begin()],wide.front(),unprojected.front(),ordinary.front());
        }
        need(wide==unprojected,"viewport gradient must cover the same colors on the whole drawable");
        need((ordinary[0]&0xffffffu)==(background&0xffffffu) &&
             (wide[0]&0xffffffu)!=(background&0xffffffu) && wide[width-1]!=ordinary[width-1],
             "both side bands must receive the gradient only for a viewport author");
    }
    std::puts("PASS authored display gradient at 16:9 and 14:9, with camera-space control.");
}

void recycled_color_scratch_fixture(unsigned width,unsigned height,bool two_snapshots) {
    using namespace live;
    constexpr unsigned rgb0=0x4f32a175, rgb1=0xc84d12e9, rgb2=0x8276df13;
    constexpr unsigned raw_z=0x9ab34121;
    constexpr unsigned logical_w=640,logical_h=448;
    hw::scene_reset(true);
    hw::scene_extent(width,height,logical_w,logical_h,true);
    auto gen=make_gen(width,height,logical_w,logical_h);
    auto other=make_gen(width,height,logical_w,logical_h);
    need(gen && gen->depth_owner && other && other->depth_owner,"native backing for recycle fixture");
    if(two_snapshots) make_source_snapshot(*gen);
    need(!two_snapshots || gen->source_snapshot,"frozen source allocation");
    const auto seed=[](Gen &target,std::array<unsigned,2> colors,unsigned depth) {
        auto write=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        auto row=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        const At1VkExtent3D row_size{2,1,1},pixel_size{1,1,1};
        write.texture=target.color;
        row.bytesPerRow=sizeof colors;row.rowsPerImage=1;
        at1VkUploadTexture(g_device,&write,colors.data(),sizeof colors,&row,&row_size);
        write.texture=target.depth_owner->integer;
        row.bytesPerRow=sizeof depth;
        at1VkUploadTexture(g_device,&write,&depth,sizeof depth,&row,&pixel_size);
    };

    const auto module=at1VkLoadShaderProgram(g_device,At1VkShaderProgram_FixtureRecycleRead);
    auto pipeline_desc=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.compute.module=module;pipeline_desc.compute.entryPoint={"recycle_check",13};
    const vulkan_test::NativePipelineLayout owner(g_device,{{
        vulkan_test::binding(0,At1VkDescriptor_SampledImage),
        vulkan_test::binding(1,At1VkDescriptor_SampledImage),
        vulkan_test::binding(2,At1VkDescriptor_SampledImage),
        vulkan_test::binding(3,At1VkDescriptor_StorageBuffer)}});
    pipeline_desc.layout=owner.value;
    const auto pipeline=at1VkDeviceCreateComputePipeline(g_device,&pipeline_desc);
    const auto layout=owner.groups[0];
    const auto record=[&](At1VkEncoder encoder,Gen &target,At1VkTexture frozen) {
        auto &copy=push_op(LOp::Copy,&target);
        copy.rect[2]=2;copy.rect[3]=1;
        scene_encode(encoder,~0u);
        const auto *shadow=scene_shadow(target,false);
        need(shadow,"destination copied by scene recording");
        const auto read=gpu::make_buffer(3*sizeof(unsigned),At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc);
        At1VkDescriptorSetEntry entries[4];
        for(unsigned i=0;i<4;++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=shadow->texture;
        entries[1].textureView=frozen ? frozen : shadow->texture;
        entries[2].textureView=target.depth_owner->integer;
        entries[3].buffer=read;entries[3].size=AT1_VK_WHOLE_SIZE;
        auto group_desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        group_desc.layout=layout;group_desc.entryCount=4;group_desc.entries=entries;
        const auto group=at1VkDeviceCreateDescriptorSet(g_device,&group_desc);
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline;
        dispatch.sets[0]={group,0,nullptr};
        dispatch.workgroups[0]=1;
        dispatch.workgroups[1]=1;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=shadow->texture}, {.image=frozen}, {.image=target.depth_owner->integer},
            {.buffer=read,.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));

        at1VkDescriptorSetRelease(group);
        return read;
    };
    const auto submit=[](At1VkEncoder encoder) {
        const auto commands=at1VkEncoderFinish(encoder);
        need(commands,"finish destination shadow commands");
        at1VkEncoderRelease(encoder);
        scene_submitted();
        at1VkSubmit(g_device,1,&commands);
        at1VkCommandBufferRelease(commands);
    };

    seed(*gen,{rgb0,rgb1},raw_z);
    seed(*other,{rgb1,rgb2},raw_z+1);
    auto encoder=at1VkBeginEncoding(g_device);
    if (two_snapshots) {
        auto &copy=push_op(LOp::SourceCopy,gen.get());
        copy.rect[0]=1;copy.rect[2]=copy.rect[3]=1;
    }
    const auto a=record(encoder,*gen,gen->source_snapshot);
    const auto b=record(encoder,*other,gen->source_snapshot);
    LV.retired.push_back(std::move(gen));
    submit(encoder);

    // Queue the next publication before waiting for the previous GPU reads.
    auto next=make_gen(width,height,logical_w,logical_h);
    need(bool(next),"native color target admitted after retirement");
    seed(*next,{rgb2,rgb0},raw_z+2);
    encoder=at1VkBeginEncoding(g_device);
    if(two_snapshots) {
        make_source_snapshot(*next);
        need(next->source_snapshot,"new frozen source uses handed-off storage");
        auto &copy=push_op(LOp::SourceCopy,next.get());
        copy.rect[0]=1;copy.rect[2]=copy.rect[3]=1;
    }
    const auto c=record(encoder,*next,next->source_snapshot);
    submit(encoder);

    at1VkComputePipelineRelease(pipeline);at1VkShaderModuleRelease(module);
    const std::array buffers{a,b,c};
    const std::array expected{std::array{rgb0,rgb1,raw_z},std::array{rgb1,two_snapshots ? rgb1 : rgb2,raw_z+1},
                              std::array{rgb2,rgb0,raw_z+2}};
    for (unsigned i=0;i<buffers.size();++i) {
        std::array<unsigned,3> words{};
        need(vulkan_test::capture_buffer(g_device,buffers[i],sizeof words,words.data()) && words==expected[i],
             "alternating targets changed destination color, frozen source color or Z");
        at1VkBufferRelease(buffers[i]);
    }
    std::cout<<"PASS retained color and depth reads at "<<width<<"x"<<height<<std::endl;
}

void split_z16s_seed_fixture() {
    using namespace live;
    constexpr unsigned w=64,h=8,layout=411;
    constexpr unsigned pixels=w*h,color_bytes=pixels*4;
    using Target=::at1::vulkan_scene::VisualTarget;
    const At1VkExtent3D extent{w,h,1};
    hw::scene_reset(true);
    hw::scene_extent(w,h,w,h);

    auto source=make_gen(w,h,w,h);
    auto &z=*source->depth_owner;
    const auto texture=[&](At1VkTextureFormat format,At1VkTextureUsage usage) {
        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size=extent;desc.format=format;desc.usage=usage;
        return std::shared_ptr<std::remove_pointer_t<At1VkTexture>>(at1VkDeviceCreateTexture(g_device,&desc),at1VkTextureRelease);
    };
    const auto output_color=texture(At1VkTextureFormat_RGBA8Unorm,
        At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding);
    const auto output_depth=texture(At1VkTextureFormat_Depth32Float,
        At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst);
    const auto output=Target::retain({layout,w,h},991,output_color.get(),output_depth.get(),0xffffff,source->x_scale);
    const auto scratch=&ensure_visual_target_planes(*output);
    need(bool(output) && scratch,"exclusive replay target");

    const auto submit=[&](At1VkEncoder enc,bool handoff=true) {
        const auto producing=submit_replay(enc);
        if(handoff) scene_submitted();
        return producing;
    };
    using Image=std::array<unsigned,pixels>;
    struct Captured {
        std::shared_ptr<OwnedScene::Seed> seed;
        Image rgba,raw,depth;
    };
    const auto capture=[&](unsigned tag,std::optional<SeedDepthValue> known,bool stale=false,bool admitted=true) {
        Captured c;
        const auto raw=known ? known->raw : 342u;
        // Deliberately keep independent fixed-function float Z in raw-only
        // mode. A wrong attempt to derive both planes changes this value.
        const auto float_z=known && known->float_known ? float(raw)/16777216.f : 0.375f;
        for(unsigned i=0;i<pixels;++i) {
            // Distinct stored alpha survives the CT24 RGB overwrite and
            // must travel in the prefix RGBA copy even for known Z.
            c.rgba[i]=(tag*0x1e2c31u&0xffffffu)|((17u+53u*i)&255u)<<24;
            c.raw[i]=known ? raw : raw+i;
            c.depth[i]=std::bit_cast<unsigned>(float_z);
        }
        const auto write=[&](At1VkTexture dst,const Image &data) {
            auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;to.texture=dst;
            auto rows=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=w*4;rows.rowsPerImage=h;
            at1VkUploadTexture(g_device,&to,data.data(),sizeof data,&rows,&extent);
        };
        write(source->color,c.rgba);write(z.integer,c.raw);
        const auto enc=at1VkBeginEncoding(g_device);
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=z.texture;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
        depth.depthClearValue=float_z;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&depth;
        const auto pass=at1VkEncoderBeginRenderPass(enc,&desc);
        at1VkRenderPassEnd(pass);

        LOp draw{};draw.picture_layout=layout;draw.motion_epoch=LV.motion_epoch;
        ++z.motion_revision;
        z.seed_depth_prefix={{LV.motion_epoch,layout},z.motion_revision-unsigned(stale),known};
        motion_begin_native(*source,draw);
        const bool captured=motion_snapshot_seed(enc,*source);
        need(captured==admitted,"bounded seed capture");
        if (!captured) {
            submit(enc);
            return c;
        }
        c.seed=std::exchange(source->motion->seed,{});
        need(c.seed->color,
            "default/known seed planes follow current revision");
        submit(enc);
        return c;
    };
    const auto replay=[&](const Captured &c) {
        const auto enc=at1VkBeginEncoding(g_device);
        need(record_motion_seed(enc,*c.seed,*output,*scratch->depth_owner),"record exact split seed");
        scratch->depth_owner->ensure_integer(enc,w,h,output->views().depth);
        const vulkan_test::Readback values(g_device,3ull*color_bytes);
        const std::array planes{output->color(),scratch->depth_owner->integer,output->depth()};
        copy_planes(enc,values.get(),planes,w,h,2);
        const auto producing=submit(enc,false);
        std::array<Image,3> result{};
        need(values.read(sizeof result,result.data(),producing) &&
             result==std::array{c.rgba,c.raw,c.depth},"every replayed seed RGBA/raw/float bit exact");
    };
    auto unknown=capture(1,{});
    const auto endpoint=capture(2,SeedDepthValue{517,true});
    const auto unused=capture(3,SeedDepthValue{109,false});
    std::vector<Captured> future;
    for (unsigned i=1;i<6u;++i)
        future.push_back(capture(10+i,SeedDepthValue{std::uint16_t(200+i),true}));
    const auto overflow=capture(4,SeedDepthValue{63,true},true);
    replay(overflow);
    replay(unknown); replay(endpoint);
    // This endpoint had no reader before the pool filled. Its first reader
    // still sees the original raw and independently copied float Z.
    replay(unused);
    replay(future.back());
    unknown.seed.reset();
    auto pair=capture(5,SeedDepthValue{0,true});

    replay(pair); pair.seed.reset();
    auto raw=capture(6,SeedDepthValue{51,false});
    replay(raw);
    raw.seed.reset();
    const auto full=capture(7,{});
    replay(full);
    replay(endpoint); replay(unused);

    std::puts("split Z16S seed: exact unknown/pair/raw transitions, unclaimed old endpoints and CT24 alpha");
}

void seed_pool_fixture() {

    const auto submit=[](At1VkEncoder encoder) {
        const auto producing=submit_replay(encoder);
        hw::scene_submitted();
        return producing;
    };
    const auto begin_prefix=[&](At1VkEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout,bool admitted=true) {
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        At1VkRenderPassColorAttachment cs[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        cs[0].view=g.color; cs[0].clearValue={double(token&255)/255,0,0,1};
        cs[1].view=g.depth_owner->integer; cs[1].clearValue={double(token),0,0,0};
        for (auto &c:cs) { c.loadOp=At1VkLoadOp_Clear; c.storeOp=At1VkStoreOp_Store; }
        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=g.depth; z.depthLoadOp=At1VkLoadOp_Clear; z.depthStoreOp=At1VkStoreOp_Store;
        z.depthClearValue=float(token&15)/16.f;
        desc.colorAttachments=cs; desc.colorAttachmentCount=2; desc.depthStencilAttachment=&z;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
        at1VkRenderPassEnd(pass);
        live::LOp op{};
        op.g=&g; op.after=1; op.picture=token; op.picture_layout=layout;
        op.motion_epoch=live::LV.motion_epoch;
        g.motion_clean_color=g.depth_owner->motion_clean_z={op.motion_epoch,layout};
        live::motion_prefix_before_draw(encoder,op);
        const bool captured=g.motion && g.motion->seed;
        need(captured==admitted,"bounded production prefix");
        // The retained seed itself is the complete, drawable composition.
        return op;
    };
    const auto capture=[&](At1VkEncoder encoder,live::Gen &g,unsigned token,std::uint64_t layout) {
        const auto lease=std::make_shared<int>();
        g.sealed_color=lease;
        const auto op=begin_prefix(encoder,g,token,layout);
        live::publish_visual_scene(op);
        auto frame=hw::take_visual_scene(token,layout,std::int64_t(token)*16'666'666);
        need(frame && frame->scene && frame->target,"real sealed native endpoint");
        return std::move(*frame);
    };
    const auto seed=[](const auto &frame) -> const OwnedScene::Seed & {
        return *static_cast<const OwnedScene &>(*frame.scene).seed;
    };
    {
        using namespace live;
        constexpr unsigned w=64,h=8,words=w*h;
        hw::scene_extent(w,h,w,h);
        auto abandoned=make_gen(w,h,w,h), retained=make_gen(w,h,w,h);
        const auto encoder=at1VkBeginEncoding(g_device);
        begin_prefix(encoder,*abandoned,17,51);
        auto &history=*abandoned->motion;
        const auto sealed=capture(encoder,*retained,18,52); // move the seed pool to the next chart

        constexpr unsigned plane_bytes=words*sizeof(unsigned);
        const vulkan_test::Readback read(g_device,6ull*plane_bytes);
        unsigned plane=0;
        const auto read_plane=[&](At1VkTexture texture,At1VkTextureAspect aspect=At1VkTextureAspect_All) {
            copy_to_buffer(encoder,texture,read.get(),{w,h,1},{std::uint64_t(plane_bytes)*plane++,w*4,h},aspect);
        };
        const auto read_seed=[&](const OwnedScene::Seed &value) {
            read_plane(value.color);
            read_plane(value.exact);
            read_plane(value.depth,At1VkTextureAspect_DepthOnly);
        };
        read_seed(*history.seed);
        LV.retired.push_back(std::move(abandoned));
        // Match async source handoff: end the host tape before finishing the
        // queued encoder. Its commands have already bound the old planes.
        hw::scene_submitted();
        const auto reused=make_gen(w,h,w,h);
        need(bool(reused),
             "motion retirement preserves recycled color and depth backing");
        // The presentation consumer can take or record the independently
        // sealed recipe after recycling the abandoned generation.
        read_seed(seed(sealed));
        const auto producing=submit(encoder);

        std::array<unsigned,6*words> pixels{};
        need(read.read(sizeof pixels,pixels.data(),producing),"read motion planes across recycle handoff");
        const std::array expected{0xff000011u,17u,std::bit_cast<unsigned>(1.f/16),
                                  0xff000012u,18u,std::bit_cast<unsigned>(2.f/16)};
        for (unsigned i=0;i<expected.size();++i)
            need(std::ranges::all_of(std::span(pixels).subspan(i*words,words),
                [&](unsigned value) { return value==expected[i]; }),"recycled motion planes changed pixels");
        std::cout<<"recycled motion history covered "<<4*plane_bytes
                 <<" logical bytes; all old and independently sealed RGBA/raw/float Z pixels exact\n";
    }
    {
        auto a=live::make_gen(64,8,64,8), b=live::make_gen(64,8,64,8), c=live::make_gen(64,8,64,8);
        auto enc=at1VkBeginEncoding(g_device);
        std::optional left=capture(enc,*a,17,53);
        const auto right=capture(enc,*b,18,53);
            submit(enc);
        // Hold the old left while a third endpoint captures, then enqueue a
        // reader of every old plane. Drop it and overwrite on the next submit
        // without waiting for GPU completion of that reader.
        enc=at1VkBeginEncoding(g_device);
        std::optional third=capture(enc,*c,19,53);
        const vulkan_test::Readback read(g_device,64*8*4*3);
        copy_planes(enc,read.get(),std::array{seed(*left).color,seed(*left).exact,seed(*left).depth},64,8,2);
        submit(enc);
        left.reset();
        enc=at1VkBeginEncoding(g_device);
        // Fill the transport lookahead alongside the two visible endpoints.
        std::vector<VisualPublication> queued;
        unsigned next=20;
        for (unsigned i=3;i<6u+2;++i)
            queued.push_back(capture(enc,*a,next++,53));
        std::optional pending=capture(enc,*a,next++,53);

        pending.reset();
        // This capture has not reached scene_submitted: even without a CPU
        // lease its encoder may still need this storage.
        const auto extra=capture(enc,*a,next++,53);
        need(bool(extra.target),"capture the next picture while earlier pictures are still queued");
        const auto producing=submit(enc);
        std::array<unsigned,64*8*3> pixels{};
        need(read.read(sizeof pixels,pixels.data(),producing),"read exact old prefix");
        const std::array expected{0xff000011u,17u,std::bit_cast<unsigned>(1.f/16)};
        for (unsigned i=0;i<expected.size();++i)
            need(std::ranges::all_of(std::span(pixels).subspan(i*64*8,64*8),
                [=](unsigned value) { return value==expected[i]; }),
                "retirement changed the old RGBA, integer Z or float Z plane");
        third.reset();
        queued.clear();
        enc=at1VkBeginEncoding(g_device);
        capture(enc,*c,next,54);
        submit(enc);
    }

}

void scene_fork_liveness_fixture() {
    enum class Case { opaque, rebound, prefix, rgb24, depth };
    constexpr unsigned width=64,height=32,plane=width*height;
    constexpr unsigned old_color=0x9a32170du,next_color=0x3e456789u,old_z=123,rect_z=234,world_z=345;
    constexpr Quad depth_rect{4,4,8,8};
    constexpr std::array<scene_source::Vector,3> depth_triangle{{
        {24,4,world_z,1}, {42,4,world_z,1}, {24,16,world_z,1}
    }};
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    const auto finish=[](At1VkEncoder encoder) {
        const auto producing=submit_replay(encoder,"submit fork fixture");
        scene_submitted();
        return producing;
    };
    const auto encode=[](At1VkEncoder encoder,unsigned upto=~0u) {
        scene_encode(encoder,upto);
    };
    const auto select=[](unsigned picture) {
        need(scene_picture({fixture_color,width,height,picture},true).width==width,"select fork source");
        auto picture_texture=scene_seal_texture();
        need(bool(picture_texture),"retain fork source");
        return picture_texture;
    };
    const auto emit=[](const State &state,const Quad &quad,unsigned color,unsigned z,unsigned at) {
        auto sprite=make_sprite(quad,color);
        for(auto &vertex:sprite) {vertex.a=color>>24;vertex.z=z;}
        scene_position(at);queue_state(state,sprite,at);
    };
    const auto copy_plane=[](At1VkEncoder encoder,At1VkBuffer output,At1VkTexture texture,
                             unsigned slot,bool depth=false) {
        copy_to_buffer(encoder,texture,output,{width,height,1},{slot*plane*4ull,width*4,height},
            depth ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_Undefined);
    };
    for(constexpr bool capture=true;const auto mode:{Case::opaque,Case::rebound,Case::prefix,Case::rgb24,Case::depth}) {
        scene_reset(true);
        scene_surface_bindings({});
        scene_extent(width,height,width,height);

        auto seed=gpu::state(0,PSMCT32,width,height);
        seed.ctx[0].zbuf=0x80u;seed.ctx[0].test=0x30000u;
        emit(seed,{0,0,width,height},old_color,old_z,0);
        const auto held=select(21);
        scene_prepare({});
        const auto initial=at1VkBeginEncoding(g_device);
        encode(initial);finish(initial);
        scene_extent(width,height,width,height);
        scene_position(1);

        if(mode==Case::opaque) {
            // A present owns this exact color. Its generation is no longer
            // writable; refusing that old writer must not create a new bank.
            need(!scene_append(held.generation,std::make_shared<unsigned>(1),
                +[](At1VkEncoder,std::span<const void *const>) noexcept {std::terminate();}),
                "refuse an authored writer whose color is held for presentation");
            need(!scene_attachment(width+1,height).color && !scene_attachment(width,height+1).depth,
                "an authored writer for a different logical chart acquired the held source");
            need(!scene_attachment(width,height,fixture_color,fixture_depth+1).color &&
                 !scene_attachment(width,height,fixture_color+1,fixture_depth).depth,
                "authored group acquired another source color or depth");
            const auto still_held=scene_read_color(fixture_color);
            need(still_held.generation==held.generation && still_held.color==held.color,
                "refusing authored work must preserve the existing color owner");
        }

        auto next=seed;
        next.ctx[0].zbuf|=1ull<<32;next.ctx[0].test=0;
        if(mode==Case::rebound)next.ctx[0].native_depth+=32;
        if(mode==Case::prefix)
            need(bool(scene_attachment_for_color(fixture_color).color),"open a distinct preserving prefix");
        if(mode==Case::rgb24) {
            auto image=std::make_shared<const std::vector<std::uint32_t>>(plane,next_color&0xffffffu);
            scene_surface_rgb24(fixture_color,width,height,std::move(image));
        } else if(mode==Case::depth) {
            auto depth=seed;
            depth.ctx[0].frame|=0xffffffffull<<32;
            emit(depth,depth_rect,next_color,rect_z,1);
            auto world_geometry=std::make_shared<scene_source::WorldGeometry>();
            world_geometry->revision=1;world_geometry->count=depth_triangle.size();
            world_geometry->topology=scene_source::WorldTopology::triangles;
            for (unsigned i=0;i<depth_triangle.size();++i)
                world_geometry->vertices[i].local=depth_triangle[i];
            scene_source::WorldDraw world;
            world.lifetime=1;world.resource=2;world.instance=3;world.frame=22;
            world.prim=3;world.geometry=std::move(world_geometry);world.space=scene_source::WorldSpace::world;
            world.source.version=scene_source::qmap_version;world.source.kind=scene_source::qmap_quad;
            auto &camera=world.source.camera;
            camera.identity=camera.generation=camera.sample=1;
            camera.view=camera.projection=identity;
            auto setup=compiled_material(depth,3).setup;
            SceneWorldDraw draw;
            draw.object=std::move(world);draw.setup=setup;
            draw.color_resource=fixture_color;draw.depth_resource=fixture_depth;
            draw.width=width;draw.height=height;
            scene_world_draw(std::move(draw));
        } else {
            emit(next,{0,0,width,height},next_color,0,mode==Case::prefix ? 2 : 1);
        }
        const auto selected=select(22);
        const auto current=scene_read_surface(fixture_color);
        need(bool(current),"select the updated source for color and depth readback");
        scene_prepare({});
        const auto encoder=at1VkBeginEncoding(g_device);
        const vulkan_test::Readback output(g_device,5*plane*4);
        if(mode==Case::prefix) {
            encode(encoder,1);
            copy_plane(encoder,output.get(),selected.color,4);
        }
        encode(encoder);
        scene_export_depth(encoder,fixture_color);
        copy_plane(encoder,output.get(),held.color,0);
        copy_plane(encoder,output.get(),selected.color,1);
        copy_plane(encoder,output.get(),scene_read_surface(fixture_color).integer,2);
        copy_plane(encoder,output.get(),current.depth,3,true);
        const auto producing=finish(encoder);
        std::array<unsigned,5*plane> pixels{};
        need(output.read(sizeof pixels,pixels.data(),producing),"read held and overwritten images and exact depth");
        const auto check=[&](unsigned slot,unsigned expected) {
            need(std::ranges::all_of(std::span(pixels).subspan(slot*plane,plane),
                 [&](unsigned word){return word==expected;}),"scene fork corrupted a complete plane");
        };
        check(0,old_color);
        check(1,mode==Case::depth ? old_color : mode==Case::rgb24 ?
            (old_color&0xff000000u)|(next_color&0xffffffu) : next_color);
        if(mode==Case::prefix)check(4,old_color);
        if(mode==Case::depth) {
            const auto &origin=depth_triangle[0];
            const auto dx=depth_triangle[1][0]-origin[0],dy=depth_triangle[2][1]-origin[1];
            for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
                const double cx=x+.5,cy=y+.5;
                const auto tx=cx-origin[0],ty=cy-origin[1];
                const bool triangle=tx>=0 && ty>=0 && tx*dy+ty*dx<dx*dy;
                const bool rectangle=cx>=depth_rect.x && cx<depth_rect.x+depth_rect.w &&
                    cy>=depth_rect.y && cy<depth_rect.y+depth_rect.h;
                const auto z=triangle ? world_z : rectangle ? rect_z : old_z;
                const auto point=y*width+x;
                need(pixels[2*plane+point]==z && pixels[3*plane+point]==std::bit_cast<unsigned>(float(z)/16777216.f),
                     "depth-only raster and World must change only their covered pixels");
            }
        } else {
            const auto z=mode==Case::rebound ? 0u : old_z;
            check(2,z);check(3,std::bit_cast<unsigned>(float(z)/16777216.f));
        }
    }
    enum class ScreenCase { full, clipped, prefix, following, cleared, restored_zero, restored_flat };
    constexpr unsigned clip_left=9,clip_top=7,clip_right=width-5,clip_bottom=height-6;
    constexpr unsigned follow_color=0x1101feffu,follow_z=0u;
    const auto color_at=[](unsigned x,unsigned y) {
        const auto alpha=(73*x+91*y+17)&255u;
        return (alpha<<24)|(0x291e00u+(y<<8)+x);
    };
    const auto z_at=[](unsigned x,unsigned y) { return old_z+3*x+17*y; };
    const auto z_bits=[](unsigned z) { return std::bit_cast<unsigned>(float(z)/16777216.f); };
    struct PrefixRead {
        decltype(copy_plane) copy;
        At1VkBuffer output;
        std::array<At1VkTexture,3> planes;
    };
    for(constexpr bool capture=true;auto mode:{ScreenCase::full,ScreenCase::clipped,ScreenCase::prefix,
            ScreenCase::following,ScreenCase::cleared,ScreenCase::restored_zero,ScreenCase::restored_flat}) {
        // Use the entire Z16 and byte RGB range in the consecutive-writer
        // case. Its second sprite must use the ordinary material layout.
        const unsigned screen_color=mode==ScreenCase::following ? 0x7f00ff80u : next_color;
        const bool initialized=mode==ScreenCase::cleared;
        const auto restored_color=[&](unsigned x,unsigned y) {
            const auto rgba=color_at(x,y);
            return mode==ScreenCase::restored_flat ? (rgba&0xffffffu)|0xb1000000u : rgba;
        };
        const unsigned screen_z=initialized || mode==ScreenCase::restored_zero || mode==ScreenCase::restored_flat ? 0u :
            mode==ScreenCase::following ? 0xffffu : 0x345u;
        scene_reset(true);
        scene_extent(width,height,width,height);
        scene_surface_bindings({SceneSurfaceBinding{fixture_color,fixture_depth,PSMCT24,PSMZ16S,width,height},{}});
        if (!initialized) {
            SceneSurfaceValue seed;
            seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
            seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=seed.exact_float=1;
            for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
                seed.color.push_back(restored_color(x,y));
                seed.integer.push_back(z_at(x,y));
                seed.depth.push_back(z_bits(z_at(x,y)));
            }
            scene_restore_surface_values({std::move(seed)});
        }

        auto draw=gpu::state(0,PSMCT24,width,height);
        draw.ctx[0].zbuf=0x80u|(std::uint64_t(PSMZ16S&15u)<<24);
        draw.ctx[0].test=0x30000u; // depth test always passes and writes
        initialize_fixture_target(draw);
        const auto held=select(21);
        scene_prepare({});
        const auto initial=at1VkBeginEncoding(g_device);
        encode(initial);finish(initial);
        scene_extent(width,height,width,height);

        constexpr unsigned planes=7;
        const vulkan_test::Readback output(g_device,planes*plane*4);
        if(mode==ScreenCase::clipped) {
            draw.ctx[0].scissor=clip_left|(std::uint64_t(clip_right-1)<<16)|
                (std::uint64_t(clip_top)<<32)|(std::uint64_t(clip_bottom-1)<<48);
        }
        if(mode==ScreenCase::prefix) {
            scene_position(1);
            const auto attachment=scene_attachment_for_color(fixture_color);
            need(bool(attachment.color),"open the CT24 prefix for an ordered reader");
            std::shared_ptr<PrefixRead> read;
            {
                const auto source=scene_read_surface(fixture_color);
                need(bool(source),"borrow the prefix planes");
                // The authored operation uses the active generation at its
                // position. Release the temporary present lease before the draw.
                read=std::make_shared<PrefixRead>(PrefixRead{copy_plane,output.get(),
                    {source.color.color,source.integer,source.depth}});
            }
            need(scene_append(attachment.generation,std::move(read),
                +[](At1VkEncoder encoder,std::span<const void *const> work) noexcept {
                    for(auto entry:work) {
                        const auto &read=*static_cast<const PrefixRead *>(entry);
                        for(unsigned i=0;i<read.planes.size();++i)
                            read.copy(encoder,read.output,read.planes[i],4+i,i==2);
                    }
                },SceneDepthAccess::read_only),"record the ordered CT24 prefix read");
        }

        emit(draw,{0,0,width,height},screen_color,screen_z,mode==ScreenCase::prefix ? 2 : 1);
        if(mode==ScreenCase::following)
            emit(draw,{clip_left,clip_top,clip_right-clip_left,clip_bottom-clip_top},follow_color,follow_z,1);
        const auto selected=select(22);
        const auto current=scene_read_surface(fixture_color);
        need(bool(current),"select CT24 Screen color and depth");
        scene_prepare({});
        const auto encoder=at1VkBeginEncoding(g_device);
        const auto previous_trace=std::exchange(tail_trace::source_frame,mode==ScreenCase::following ? 23u : 22u);
        encode(encoder);
        tail_trace::source_frame=previous_trace;
        scene_export_depth(encoder,fixture_color);
        copy_plane(encoder,output.get(),held.color,0);
        copy_plane(encoder,output.get(),selected.color,1);
        copy_plane(encoder,output.get(),current.integer,2);
        copy_plane(encoder,output.get(),current.depth,3,true);
        const auto producing=finish(encoder);

        std::array<unsigned,planes*plane> pixels{};
        need(output.read(sizeof pixels,pixels.data(),producing),"read CT24 Screen, retained source and prefix checkpoints");
        for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            const unsigned i=y*width+x;
            const auto original=initialized ? 0u : restored_color(x,y);
            const bool inside=x>=clip_left && x<clip_right && y>=clip_top && y<clip_bottom;
            const bool covered=mode!=ScreenCase::clipped || inside;
            const bool following=mode==ScreenCase::following && inside;
            const auto rgb=following ? follow_color : screen_color;
            const auto expected=covered ? (original&0xff000000u)|(rgb&0xffffffu) : original;
            const auto z=following ? follow_z : covered ? screen_z : z_at(x,y);
            need(pixels[i]==original,"later present changed the held CT24 source");
            need(pixels[plane+i]==expected,"CT24 Screen coverage changed RGB or stored alpha");
            need(pixels[2*plane+i]==z && pixels[3*plane+i]==z_bits(z),"CT24 Screen changed either Z plane");
            if(mode==ScreenCase::prefix)
                need(pixels[4*plane+i]==original && pixels[5*plane+i]==z_at(x,y) &&
                     pixels[6*plane+i]==z_bits(z_at(x,y)),"earlier CT24 reader did not see the original planes");
        }
    }

    {
        using namespace live;
        scene_reset(true);
        scene_extent(width,height,width,height);
        auto rgba=gpu::state(0,PSMCT32,width,height);
        rgba.ctx[0].zbuf=0x80u|(1ull<<32);
        initialize_fixture_target(rgba);
        const auto prior=color_lease(*SC.target().gen);
        auto *old=SC.target().gen.get();
        const auto layout=authored_scene::layout.load();
        constexpr std::int64_t source_ns=1234;
        const auto encoder=at1VkBeginEncoding(g_device);
        encode(encoder);
        LOp begin{};
        begin.picture_layout=layout;
        begin.motion_clear=std::array<std::uint8_t,4>{0x0d,0x17,0x32,0x9a};
        motion_begin_native(*old,begin);
        old->defer_visual(old->motion);
        old->motion->source_time_ns=source_ns;
        old->requires_visual_scene=true;
        const vulkan_test::Readback output(g_device,4*plane*4);
        emit(rgba,depth_rect,next_color,0,1);
        const auto bank=SC.target().gen.get();
        need(bank!=old && bank->depth_owner==old->depth_owner,"start a new display generation sharing source depth");
        // Give both physical colors known values before the pending rectangle is published.
        const auto poison=[&](Gen &g,unsigned red) {
            auto a=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            a.view=g.color;a.clearValue={red/255.,0,0,1};a.loadOp=At1VkLoadOp_Clear;a.storeOp=At1VkStoreOp_Store;
            auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachments=&a;desc.colorAttachmentCount=1;
            at1VkRenderPassEnd(at1VkEncoderBeginRenderPass(encoder,&desc));
        };
        poison(*old,1);poison(*bank,2);
        std::array<std::unique_ptr<Gen>,2> displayed;
        for(unsigned i=0;i<displayed.size();++i) {
            const unsigned picture=41+i;
            need(scene_picture({fixture_color,width,height,picture},false).width==width,"select discrete display bank");
            const auto lease=scene_seal_texture();
            need(bool(lease),"retain discrete display bank");
            encode(encoder);
            auto frame=take_visual_scene(picture,layout,source_ns+17'000'000*(i+1));
            need(frame && frame->fixed_sample_ns==source_ns,"keep the authored time on a discrete display");
            displayed[i]=make_gen(width,height,width,height);
            const auto window=::at1::vulkan_scene::VisualTarget::retain({layout,width,height},displayed[i]->id,
                displayed[i]->color,displayed[i]->depth,0xffffffu);
            need(window && frame->scene->record_at(*frame->fixed_sample_ns,encoder,*window),"paint the selected discrete recipe");
            copy_plane(encoder,output.get(),displayed[i]->color,i);
        }
        copy_plane(encoder,output.get(),old->color,2);
        copy_plane(encoder,output.get(),bank->color,3);
        const auto producing=finish(encoder);
        std::array<unsigned,4*plane> pixels{};
        need(output.read(sizeof pixels,pixels.data(),producing),"read two discrete samples and both source generations");
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const unsigned i=y*width+x;
            const bool inside=x>=depth_rect.x && x<depth_rect.x+depth_rect.w &&
                y>=depth_rect.y && y<depth_rect.y+depth_rect.h;
            const auto expected=inside ? next_color : old_color;
            need(pixels[i]==expected && pixels[plane+i]==expected,"discrete display samples the retained rectangle and clear");
            need(pixels[2*plane+i]==0xff000001u && pixels[3*plane+i]==0xff000002u,
                 "displaying a dirty recipe wrote an unused physical color");
        }
    }

    // At a battle cut the motion publication can disappear while a bank
    // still owns either a deferred composition or the exact rasterized color.
    // Both must be selectable without inventing motion or dropping pixels.
    {
        using namespace live;
        scene_reset(true);
        scene_extent(width,height,width,height);
        auto bank=make_gen(width,height,width,height);
        auto presented=make_gen(width,height,width,height);
        const auto lease=color_lease(*bank);
        need(bool(lease),"hold the selected battle color generation");
        const auto layout=authored_scene::layout.load();
        const auto encoder=at1VkBeginEncoding(g_device);
        constexpr std::int64_t source_ns=1234;
        LOp seal{};
        seal.g=bank.get();seal.picture=71;seal.picture_layout=layout;seal.motion_epoch=LV.motion_epoch;
        seal.motion_clear=std::array<std::uint8_t,4>{0x0d,0x17,0x32,0x9a};
        motion_begin_native(*bank,seal);
        bank->motion->source_time_ns=source_ns;
        bank->defer_visual(bank->motion);
        bank->requires_visual_scene=true;
        // A shared-depth write revokes the motion tape, not the pending color.
        bank->motion.reset();
        seal.source_live_bank=true;
        publish_visual_scene(seal);
        auto continuing=take_visual_scene(seal.picture,seal.picture_layout,source_ns+17'000'000);
        need(continuing && continuing->scene && !continuing->fixed_sample_ns,
             "an immutable deferred recipe remains independently sampleable in its own chart");
        materialize_visual_surface(encoder,*bank,true);
        ++seal.picture;
        seal.source_live_bank=false;
        publish_visual_scene(seal);
        auto resolved=take_visual_scene(seal.picture,seal.picture_layout,source_ns+17'000'000);
        need(resolved && resolved->scene==continuing->scene && !resolved->fixed_sample_ns,
             "a physical read of the same tape does not switch the output to authored time");
        publish_visual_scene({});
        ++seal.picture;
        publish_visual_scene(seal);
        auto dormant=take_visual_scene(seal.picture,seal.picture_layout,source_ns+34'000'000);
        need(dormant && dormant->fixed_sample_ns==source_ns,
             "an unrelated selection does not authorize a dormant bank's live trajectory");
        bank->defer_visual(bank->pending_visual);
        // A later layout can select this old color without changing the
        // coordinate chart that owns its pending geometry.
        ++seal.picture;
        ++seal.picture_layout;
        publish_visual_scene(seal);
        need(!take_visual_scene(seal.picture+1,seal.picture_layout,source_ns),"reject the wrong display token");
        auto deferred=take_visual_scene(seal.picture,seal.picture_layout,source_ns+17'000'000);
        need(deferred && deferred->scene && deferred->target->layout().generation==layout && deferred->fixed_sample_ns==source_ns &&
             !deferred->source_pixels_current,"sample the still-owned deferred picture at its authored time");
        const auto target=::at1::vulkan_scene::VisualTarget::retain({layout,width,height},presented->id,
            presented->color,presented->depth,0xffffffu);
        need(target && deferred->scene->record_at(*deferred->fixed_sample_ns,encoder,*target),
             "render deferred battle pixels");
        materialize_visual_surface(encoder,*bank,true);
        // The physical writer has consumed the recipe; the old requirement
        // survives the bank turn, but presentation now owns exact color.
        const auto deferred_owner=bank->pending_visual;
        bank->pending_visual.reset();bank->published_scene.reset();
        for(const bool continuous:{true,false}) {
            ++seal.picture;
            seal.motion_epoch=continuous ? LV.motion_epoch : 0;
            publish_visual_scene(seal);
            auto physical=take_visual_scene(seal.picture,seal.picture_layout,source_ns+34'000'000);
            need(physical && !physical->scene && physical->source_pixels_current &&
                 physical->target && physical->target->color()==bank->color &&
                 physical->target->generation()==bank->id && !physical->fixed_sample_ns,
                 "publish exact physical color without motion in either scanout mode");
        }
        // A missing producer cannot mark a physical bank dirty.
        bool rejected=false;
        try { bank->defer_visual({}); }
        catch (const std::runtime_error &) { rejected=true; }
        need(rejected && !bank->visual_dirty && !bank->pending_visual,"reject a missing producer without changing ownership");

        // Inject a lost owner to exercise the scanout boundary independently.
        ++seal.picture;
        bank->defer_visual(deferred_owner);
        bank->pending_visual.reset();
        rejected=false;
        try { publish_visual_scene(seal); }
        catch (const std::runtime_error &) { rejected=true; }
        need(rejected,"reject a dirty surface with no authored composition");

        rejected=false;
        try { materialize_visual_surface(encoder,*bank,true); }
        catch (const std::runtime_error &) { rejected=true; }
        need(rejected,"reject a physical read when the deferred composition is missing");
        // The rejected operations must not prevent a later valid read and seal.
        bank->pending_visual=deferred_owner;
        materialize_visual_surface(encoder,*bank,true);
        publish_visual_scene(seal);
        auto recovered=take_visual_scene(seal.picture,seal.picture_layout,source_ns+34'000'000);
        need(recovered && !recovered->scene && recovered->source_pixels_current,
             "publish the recovered bank as exact physical color");
        const vulkan_test::Readback output(g_device,2*plane*4);
        copy_plane(encoder,output.get(),presented->color,0);
        copy_plane(encoder,output.get(),bank->color,1);
        const auto producing=finish(encoder);
        std::array<unsigned,2*plane> pixels{};
        need(output.read(sizeof pixels,pixels.data(),producing),"read deferred and exact physical battle images");
        need(std::ranges::all_of(pixels,[&](unsigned pixel){return pixel==old_color;}),
             "battle bank owner transition must preserve every RGBA pixel");
    }

    std::puts("PASS SceneFork: full and clipped CT24 Screen preserve stored alpha, both Z planes, ordered readers, held color and battle scanout ownership");
}

void scene_fork_recycled_color_fixture() {
    using namespace live;
    constexpr unsigned width=3200,height=1800,logical_w=640,logical_h=448;
    constexpr std::array<unsigned,4> colors{0x4f32a175,0xc84d12e9,0x8276df13,0x71abcde0};
    scene_reset(true);
    scene_extent(width,height,logical_w,logical_h);
    SC.writer=&native_targets[fixture_color];
    SC.target().gen=make_gen(width,height,logical_w,logical_h);
    need(SC.target().gen && SC.target().gen->depth_owner,"allocate QHD125 source attachments");
    SC.target().gen->color_resource=fixture_color;
    SC.target().valid=true;
    const auto write=[](At1VkTexture texture,unsigned color) {
        auto dst=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture=texture;
        const At1VkTexelCopyBufferLayout layout{0,4,1};
        const At1VkExtent3D pixel{1,1,1};
        at1VkUploadTexture(g_device,&dst,&color,sizeof color,&layout,&pixel);
    };
    const auto submit=[](At1VkEncoder encoder) {
        const auto producing=submit_replay(encoder,"submit recycled color fixture");
        scene_submitted();
        return producing;
    };
    const auto fork=[&] {
        const auto next=writable_scene(SC.target().gen.get(),SceneForkReason::world_color);
        need(bool(next),"publish the updated source");
        return next->color;
    };
    const auto finish=[&] {
        scene_prepare({});
        const auto encoder=at1VkBeginEncoding(g_device);
        scene_encode(encoder,~0u);
        submit(encoder);
    };

    write(SC.target().gen->color,colors[0]);
    const auto present=scene_read_color(fixture_color);
    need(bool(present),"hold the first published color");
    auto recorded=::at1::vulkan_scene::VisualTarget::retain_source(
        {77,width,height},SC.target().gen->id,SC.target().gen->color,0xffffffu,SC.target().gen->x_scale);
    need(bool(recorded),"retain a historical physical paint for the old generation");
    std::weak_ptr<const ::at1::vulkan_scene::VisualTarget> old_recording=recorded;
    SC.target().gen->source_paint.recording=std::move(recorded);
    const auto second=fork();
    finish();
    need(old_recording.expired(),
         "a spare backing must release the retired recording and keep only live reader leases");
    need(bool(present),"releasing a retired recipe must preserve the independent display reader");
    write(second,colors[1]);
    auto alias=scene_read_color(fixture_color);
    need(bool(alias),"hold the second color as a readback alias");
    const auto third=fork();
    finish();
    write(third,colors[2]);
    const auto delayed=scene_read_color(fixture_color);
    alias={};
    const auto fourth=fork();
    finish();
    write(fourth,colors[3]);

    const vulkan_test::Readback output(g_device,3*sizeof(unsigned));
    const auto encoder=at1VkBeginEncoding(g_device);
    const At1VkExtent3D pixel{1,1,1};
    const std::array images{present.color,delayed.color,fourth};
    for (unsigned i=0;i<images.size();++i) {
        copy_to_buffer(encoder,images[i],output.get(),pixel,{i*sizeof(unsigned),256,1});
    }
    const auto producing=submit(encoder);
    std::array<unsigned,3> result{};
    need(output.read(sizeof result,result.data(),producing),"read retired and reused color bytes");
    need(result==std::array{colors[0],colors[2],colors[3]},"updating color changed a retained picture");
    std::puts("PASS QHD125: updating an image preserves the pixels of both retained pictures.");
}

#include "portrait_dialogue_vulkan.inc"
#include "projected_dialogue_ink.inc"
#include "native_display_resource_pixels.inc"
#include "native_surface_feedback_pixels.inc"
#include "native_surface_liveness_pixels.inc"
#include "native_source_image_pixels.inc"
#include "native_source_sprite_pixels.inc"
#include "native_surface_capture_pixels.inc"
#endif // AT1_NATIVE_PC_ONLY
#include "../materials/native_pc_materials_pixels.inc"
#include "../materials/native_ct24_sprite_pixels.inc"
#include "../materials/native_source_seed_pixels.inc"
#include "native_output_depth_pixels.inc"
#include "native_raw_depth_pixels.inc"
#ifndef AT1_NATIVE_PC_ONLY
#include "native_depth_replacement_pixels.inc"
#include "native_canvas_overwrite_pixels.inc"
#endif
#include "../textures/world_resource_demand_vulkan.inc"
#include "native_source_depth_pixels.inc"
#include "source_resize_demand_vulkan.inc"
#include "../materials/battle_effects_bench.inc"
#ifndef AT1_NATIVE_PC_ONLY
#include "../materials/native_pc_batching_pixels.inc"
#include "../materials/native_pc_geometry_pixels.inc"
#include "../materials/native_pc_depth_domain_pixels.inc"
#include "../materials/native_pc_transition_pixels.inc"
#include "../materials/native_world_program_admission.inc"
#include "../materials/native_world_coverage_admission.inc"
#include "../materials/native_world_geometry_admission.inc"
#if defined(CLOCK_THREAD_CPUTIME_ID)
#include "visual_roster_bench.inc"
#endif
#include "../materials/native_pc_translation_pixels.inc"
#include "scene_sample_execution.inc"
#include "scene_observation_math.inc"
#endif

} // namespace
} // namespace ps2::renderer::gpu::hw

#ifndef AT1_NATIVE_PC_ONLY
#include "../textures/resident_texture_alias_vulkan.cpp"
#include "../geometry/world_uv_endpoint_vulkan.inc"

static void recycled_color_scratch() {
    ps2::renderer::gpu::hw::recycled_color_scratch_fixture(2400, 1350, true);
    ps2::renderer::gpu::hw::recycled_color_scratch_fixture(3200, 1800, false);
}
#endif

namespace {
using namespace ps2::renderer::gpu;
namespace pc = hw::pc_material_test;
struct PixelFixture { std::string_view name; void (*run)(); };
constexpr PixelFixture pixel_fixtures[]{
    {"native-pc-atlas-coverage", [] {
        pc::atlas_framebuffer_only_coverage();
        pc::clipped_direct_field_coverage();
    }},
    {"native-map-interlock", [] { pc::map_ordered_feedback(false); }},
    {"native-map-feedback-bench", [] { pc::map_ordered_feedback(true); }},
    {"native-ct24-sprite-interlock", pc::ct24_sprite_interlock_pixels},
    {"screen-fogged-ordered-color", pc::fogged_screen_ordered_color},
    {"native-screen-disjoint-fb-only", pc::screen_disjoint_fb_only},
    {"native-source-seed-receipt", pc::source_seed_receipt},
    {"native-output-depth-ownership", pc::output_depth_ownership_pixels},
    {"native-raw-depth-demand", pc::raw_depth_demand_pixels},
    {"native-world-resource-demand", pc::world_resource_demand},
    {"native-source-depth-demand", pc::source_depth_test::demand},
    {"native-latest-color-demand", pc::source_depth_test::latest_color},
    {"native-source-depth-lifetime", pc::source_depth_test::lifetime},
    {"source-resize-demand", pc::source_resize_test::demand},
    {"native-hip-snapshot-bounds", pc::hip_snapshot_bounds},
    {"native-qmap-raster-depth", pc::qmap_raster_depth},
    {"native-pc-point-masks", pc::point_mask_pixels},
    {"native-screen-damage", [] {
        for (auto fixture : {pc::DamageFixture::Canvas, pc::DamageFixture::Screen, pc::DamageFixture::DistantScreen})
            pc::canvas_damage_pixels(fixture);
    }},
    {"native-field-chart", pc::precomposed_field_planes},
    {"native-pc-materials", [] {
        pc::pixels();
        pc::precomposed_field_planes();
        pc::overbright();
        pc::texture_motion();
        pc::atlas_framebuffer_only_coverage();
        pc::clipped_direct_field_coverage();
        pc::qmap_raster_depth();
    }},
    {"hip-fade-bench", [] { pc::hip_fade_bench(false, false, false); }},
    {"hip-held-bench", [] { pc::hip_fade_bench(true, false, false); }},
    {"hip-visual-held-bench", [] { pc::hip_fade_bench(true, true, false); }},
    {"hip-visual-faded-prefix", [] { pc::hip_fade_bench(true, true, true); }},
    {"hip-visual-sampled-held-bench", [] { pc::hip_fade_bench(true, true, false, true); }},
    {"hip-visual-sampled-fade-bench", [] { pc::hip_fade_bench(false, true, false, true); }},
    {"field-bounds-bench", pc::field_bounds_bench},
    {"field-coverage-bench", [] { pc::field_coverage_bench(false, false); }},
    {"field-coverage-moving", [] { pc::field_coverage_bench(true, false); }},
    {"field-coverage-masks", [] { pc::field_coverage_bench(false, true); }},
    {"native-pc-field-local-feedback", pc::field_local_feedback_pixels},
    {"native-field-extrapolated-feedback", pc::field_feedback_extrapolated_pixels},
    {"native-interlock-depth-publication", pc::interlock_depth_publication_pixels},
    {"native-pc-rectangle-feedback", pc::rectangle_feedback_pixels},
#ifndef AT1_NATIVE_PC_ONLY
    {"native-pc-batching", hw::pc_batching_test::pixels},
    {"native-pc-indirect", pc::indirect_pixels},
    {"native-pc-sections", pc::indirect_sections_pixels},
    {"native-pc-depth-domain", [] {
        pc::depth_domain();
        pc::authored_uv_during_camera_motion();
        pc::flat_screen_depth_before_world();
        pc::narrow_depth_pixels();
        pc::filtered_coverage_pixels();
    }},
    {"native-pc-transitions", hw::pc_transition_test::coverage_motion},
    {"native-world-program-admission", hw::pc_program_admission_test::pixels},
    {"native-world-coverage-admission", hw::pc_coverage_admission_test::pixels},
    {"native-world-geometry-admission", hw::pc_geometry_admission_test::pixels},
    {"native-pc-translation", [] {
        hw::pc_translation_test::instance_motion();
        // Inspect the device while its final public owner is still live.
        // Cached source descriptors must retire through the same shutdown
        // as the scenes that recorded them, before Vulkan-layer teardown.
        retiring_fixture_device=g_device;
        observed_device_releases=0;
        shutdown();
        retiring_fixture_device=nullptr;
        need(observed_device_releases==1,"observe the rendered device's explicit shutdown exactly once");
        const auto &n=retired_fixture_resources;
        std::printf("Renderer shutdown resources: buffers=%zu textures=%zu views=%zu sets=%zu set_layouts=%zu render=%zu compute=%zu layouts=%zu shaders=%zu encoders=%zu\n",
            n.buffers,n.textures,n.textureViews,n.descriptorSets,n.descriptorSetLayouts,
            n.renderPipelines,n.computePipelines,n.pipelineLayouts,n.shaderModules,n.encoders);
        // Upload pages and recycled command pools belong to Device itself;
        // DeviceRelease drains/destroys them after this observation.
        need(!n.textures && !n.textureViews && !n.descriptorSets && !n.descriptorSetLayouts &&
             !n.renderPipelines && !n.computePipelines && !n.pipelineLayouts && !n.shaderModules,
             "renderer shutdown must retire scene images, descriptors and pipelines before device release");
        need(init(nullptr),"reinitialize the renderer after retiring source descriptors");
        hw::pc_translation_test::shared_actor_placement();
        std::puts("PASS source descriptor lifetime: handoff, shutdown and reinitialization preserve actor pixels without retained scene resources.");
    }},
    {"projected-dialogue-ink", hw::projected_dialogue_ink},
    {"resident-materials", resident_material_pixels},
    {"battle-party-layout", hw::battle_party_pixels},
    {"qhd-portrait-dialogue", hw::qhd_portrait_dialogue_pixels},
    {"retained-pointer-geometry", hw::retained_pointer_geometry_pixels},
    {"scheduled-pointer-geometry", [] { hw::scheduled_pointer_geometry_pixels(false); }},
    {"scheduled-pointer-wide", [] { hw::scheduled_pointer_geometry_pixels(true); }},
    {"scene-fork-recycled-color", hw::scene_fork_recycled_color_fixture},
    {"scene-fork-liveness", hw::scene_fork_liveness_fixture},
    {"retained-feedback-qhd-ties", [] { hw::repeated_feedback_qhd(false, true); }},
    {"retained-feedback-qhd", [] { hw::retained_feedback_prefix_pixels(false, 2560, 1440); }},
    {"retained-feedback-qhd-resident", [] { hw::repeated_feedback_qhd(true); }},
    {"retained-feedback-qhd-render", [] { hw::repeated_feedback_qhd(false); }},
    {"retained-feedback-prefix", [] {
        hw::retained_feedback_prefix_pixels();
        hw::retained_feedback_prefix_pixels(true);
        retained_screen_overwrite_pixels();
    }},
    {"visual-scene-reuse", [] { hw::persistent_world_source_fixture(false, 0x30u, true); }},
    {"scene-sample-execution", hw::scene_sample_test::execution_pixels},
    {"scene-observation-math", hw::scene_observation_test::run},
    {"world-persistent-source", [] { hw::persistent_world_source_fixture(); }},
    {"world-native-images", [] {
        for (unsigned format : {0x30u, 0x32u, 0x3au}) hw::persistent_world_source_fixture(true, format);
    }},
    {"native-surface-feedback", [] { hw::native_surface_feedback_pixels(false); }},
    {"screen-feedback-bench", [] { hw::native_surface_feedback_pixels(true); }},
    {"native-display-surfaces", hw::native_display_resource_pixels},
    {"world-source-images", hw::native_source_image_pixels},
    {"scheduled-picture", scheduled_picture_pixels},
    {"world-uv-endpoints", [] {
        world_uv_endpoint_parity(g_device);
        std::fputs("[uv-endpoints] fixture resources released, shutting down\n", stderr);
    }},
    {"native-viewport-gradient", hw::viewport_gradient_pixels},
    {"native-source-sprites", [] {
        staged_source_during_visual_submit();
        hw::native_source_sprite_pixels();
        pc::opaque_screen_depth();
        pc::screen_level_zero_pixels();
        pc::retained_canvas_backdrop_pixels();
        hw::native_canvas_overwrite_pixels();
    }},
    {"native-surface-capture", hw::native_surface_capture_pixels},
    {"native-surface-capture-2x", hw::native_surface_capture_pixels},
    {"native-depth-owner", hw::native_depth_owner_fixture},
    {"native-surface-liveness", hw::native_surface_liveness_pixels},
    {"native-depth-replacement", hw::native_depth_replacement_pixels},
    {"native-canvas-physical-overwrite", hw::native_canvas_overwrite_pixels},
    {"authored-depth", hw::pc_geometry_test::authored_depth},
    {"world-floor-clip", hw::pc_geometry_test::floor_clips},
    {"world-panorama-camera-switch", hw::pc_geometry_test::panorama_camera_switch},
    {"recycled-motion-history", hw::seed_pool_fixture},
    {"partial-replay-snapshots", hw::partial_replay_snapshot_pixels},
    {"split-z16s-seed", hw::split_z16s_seed_fixture},
    {"recycled-color-scratch", recycled_color_scratch},
#endif
};
} // namespace

int main(int argc,char **argv) try {
    if(argc==2 && std::string_view(argv[1])=="--list-pixels") {
        for(const auto &fixture:pixel_fixtures)std::cout<<fixture.name<<'\n';
        return 0;
    }
    // Match the production host's explicit GPU lifetime, including early
    // returns and exceptions. Lazy Vulkan-layer globals can be destroyed
    // before an atexit callback, so GPU teardown must precede process exit.
    struct RendererLifetime {
        ~RendererLifetime() { ps2::renderer::gpu::shutdown(); }
    } renderer_lifetime;
    struct InterlockWitness {
        ~InterlockWitness() { std::printf("INTERLOCK_DRAW_WITNESS storage_draws=%llu\n",
            static_cast<unsigned long long>(interlock_storage_draws)); }
    } interlock_witness;
    using namespace ps2::renderer::gpu;
    namespace pc = hw::pc_material_test;
    const std::string_view mode = argc > 1 ? argv[1] : "";
#if defined(CLOCK_THREAD_CPUTIME_ID) && !defined(AT1_NATIVE_PC_ONLY)
    if(argc==5 && mode=="visual-roster-bench") {
        hw::visual_roster_bench(std::stoul(argv[2]),std::stoul(argv[3]),std::stoul(argv[4]));
        return 0;
    }
#endif
    if (argc==2) {
        if(mode=="native-pc-limited-storage")limited_world_caps=LimitedWorldCaps::storage_buffers;
        if(mode=="native-pc-no-dynamic-storage")limited_world_caps=LimitedWorldCaps::dynamic_storage;
        if(mode=="native-pc-no-indirect")limited_world_caps=LimitedWorldCaps::indirect_feature;
        if(mode=="native-pc-indirect-minimum")limited_world_caps=LimitedWorldCaps::indirect_minimum;
        reference_unlit_triangles=mode=="native-unlit-triangles-reference";
        check_unlit_triangles=reference_unlit_triangles || mode=="native-unlit-triangles";
        namespace pso=hw::world_pso_test;
        if(mode=="native-program-closure")return pso::exercise(false);
        if(mode=="native-program-immutable-color")return pso::exercise(true);
        if(mode=="native-program-init-failure")return pso::required_failure();
    }
    need(init(nullptr),"headless renderer initialization");
    if (mode=="native-interlock-capabilities") {
        auto info=AT1_VK_DEVICE_INFO_INIT;
        need(at1VkDeviceGetInfo(g_device,&info)==At1VkStatus_Success,"query benchmark device identity");
        std::printf("INTERLOCK_CAPS device_type=%u vendor_id=%u device_id=%u api_version=%u interlock=%u local_read=%u map_pipeline=%u field_pipeline=%u screen_pipeline=%u\n",
            unsigned(info.deviceType),info.vendorID,info.deviceID,info.apiVersion,
            unsigned(at1VkDeviceHasOrderedFragmentInterlock(g_device)),unsigned(hw::g_gpu.map_ordered_local),
            unsigned(bool(hw::g_gpu.map_ordered_pipeline)),unsigned(bool(hw::g_gpu.field_feedback_ordered)),unsigned(bool(hw::g_gpu.field_ordered)));
        return 0;
    }
    if (check_unlit_triangles) {
        pc::unlit_triangle_planes();
        return 0;
    }
    if(limited_world_caps!=LimitedWorldCaps::none) {
        need(__real_at1VkDeviceHasFeature(g_device,At1VkFeatureName_IndirectFirstInstance),
             "limited-device fixture requires an indirect-capable backing device");
        pc::limited_device_pixels();
        return 0;
    }
    if (argc==4 && (mode=="battle-effects-work" ||
                    mode=="battle-effects-work-control")) {
        pc::battle_effects_bench(argv[2],argv[3],0,0,true,
            mode=="battle-effects-work-control");
        return 0;
    }
    if ((argc==4 || argc==6) && mode=="battle-effects-bench") {
        const auto warmup=argc==6 ? std::stoul(argv[4]) : 0ul;
        const auto samples=argc==6 ? std::stoul(argv[5]) : 0ul;
        need(argc==4 || (warmup && warmup<=20 && samples && samples<=100),"bounded battle benchmark sample counts");
        pc::battle_effects_bench(argv[2],argv[3],warmup,samples);
        return 0;
    }
    if (argc==3 && mode=="native-pc-world-pixels") {
        const auto instances=unsigned(std::stoul(argv[2]));
        need(instances && instances<=2200,"bounded World mesh count");
        pc::benchmark(0,0,instances,true);
        return 0;
    }
    if (argc >= 2 && argc <= 5 && mode == "native-pc-world-bench") {
        const auto warmup=argc>2 ? unsigned(std::stoul(argv[2])) : 1u;
        const auto samples=argc>3 ? unsigned(std::stoul(argv[3])) : 3u;
        need(warmup && warmup<=20 && samples && samples<=100,"bounded World benchmark sample counts");
        const auto instances=argc>4 ? unsigned(std::stoul(argv[4])) : 32u;
        need(instances && instances<=2200,"bounded World mesh count");
        pc::benchmark(warmup,samples,instances);
        return 0;
    }
#ifndef AT1_NATIVE_PC_ONLY
    if (argc == 3 && mode == "native-draw-sample") {
        pc::draw_sample_telemetry(std::stoul(argv[2]));
        return 0;
    }
    if (argc == 3 && (mode == "native-draw-frame" || mode == "native-draw-physical")) {
        pc::draw_frame_telemetry(std::stoul(argv[2]),mode == "native-draw-physical");
        return 0;
    }
    if (argc == 2) {
        if (mode == "native-cold-states") return cold_states();
        if (mode == "authored-batch") return authored_batch();
        if (mode == "authored-capacity") return authored_capacity();
    }
#endif
    if (argc == 2) {
        const auto fixture = std::ranges::find(pixel_fixtures, mode, &PixelFixture::name);
        if (fixture != std::end(pixel_fixtures)) {
            fixture->run();
            return 0;
        }
    }
#ifndef AT1_NATIVE_PC_ONLY
    if (argc != 1) throw std::invalid_argument(std::string("unknown fixture or invalid arguments: ") + argv[1]);
    hw::split_z16s_seed_fixture();
    recycled_color_scratch();
    pc::pixels();
    pc::overbright();
    pc::texture_motion();
    hw::pc_geometry_test::floor_clips();
    hw::pc_geometry_test::authored_depth();
    pc::depth_domain();
    pc::flat_screen_depth_before_world();
    hw::pc_transition_test::coverage_motion();
    hw::pc_translation_test::instance_motion();
    hw::persistent_world_source_fixture(true);
    hw::persistent_world_source_fixture();
    hw::native_display_resource_pixels();
    hw::native_surface_feedback_pixels();
    hw::native_source_image_pixels();
    hw::native_surface_capture_pixels();
    hw::seed_pool_fixture();
    return 0;
#else
    throw std::runtime_error("expected native-pc-materials or native-pc-world-bench");
#endif
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
