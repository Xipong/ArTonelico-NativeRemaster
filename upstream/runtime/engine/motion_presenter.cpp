#include "at1/motion_presenter.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace at1::wgpu_scene {
namespace {
std::uint64_t motion_owner_id() noexcept {
    static std::atomic<std::uint64_t> next{0};
    auto value=next.load(std::memory_order_relaxed);
    constexpr auto max=std::numeric_limits<std::uint64_t>::max();
    while (value!=max) {
        if (next.compare_exchange_weak(value,value+1,std::memory_order_relaxed)) return value+1;
    }
    return 0;
}

bool same_layout(const HeldSceneTarget &a, const HeldSceneTarget &b) noexcept {
    return a.layout()==b.layout() && a.views().depth_max==b.views().depth_max &&
        a.views().x_scale==b.views().x_scale;
}

} // namespace

HeldSceneTarget::HeldSceneTarget(PoseTarget layout, std::uint64_t generation, WGPUTexture color,
        WGPUTexture depth, std::uint32_t depth_max, float x_scale)
    : layout_(layout), generation_(generation), color_(color), depth_(depth), views_{
        nullptr,nullptr,nullptr,layout.width,layout.height,depth_max,x_scale} {
    wgpuTextureAddRef(color_);
    wgpuTextureAddRef(depth_);
    views_.color=wgpuTextureCreateView(color_,nullptr);
    views_.depth=wgpuTextureCreateView(depth_,nullptr);
}

HeldSceneTarget::~HeldSceneTarget() {
    if (views_.color) wgpuTextureViewRelease(views_.color);
    if (views_.depth) wgpuTextureViewRelease(views_.depth);
    wgpuTextureRelease(color_);
    wgpuTextureRelease(depth_);
}

HeldSceneTarget::Lease HeldSceneTarget::retain(PoseTarget layout, std::uint64_t generation,
        WGPUTexture color, WGPUTexture depth, std::uint32_t depth_max, float x_scale) try {
    const auto matches=[&](WGPUTexture tex,WGPUTextureFormat format) {
        if (!tex) return false;
        // wgpu-native reports the descriptor's sentinel for default 2D.
        const auto dimension=wgpuTextureGetDimension(tex);
        return wgpuTextureGetFormat(tex)==format && wgpuTextureGetWidth(tex)==layout.width &&
            wgpuTextureGetHeight(tex)==layout.height &&
            (dimension==WGPUTextureDimension_2D || dimension==WGPUTextureDimension_Undefined) &&
            wgpuTextureGetDepthOrArrayLayers(tex)==1 && wgpuTextureGetMipLevelCount(tex)==1 &&
            wgpuTextureGetSampleCount(tex)==1 && (wgpuTextureGetUsage(tex)&WGPUTextureUsage_RenderAttachment);
    };
    if (!layout.generation || !layout.width || !layout.height || !generation || !depth_max ||
        !std::isfinite(x_scale) || x_scale<=0 || !matches(color,Painter::color_format) ||
        !matches(depth,Painter::depth_format)) return {};
    auto lease=Lease(new HeldSceneTarget(layout,generation,color,depth,depth_max,x_scale));
    return lease->views_.color && lease->views_.depth ? lease : Lease{};
} catch (const std::bad_alloc &) { return {}; }

bool HeldSceneTarget::disjoint(const HeldSceneTarget &other) const noexcept {
    // Formats differ, so there is no possible color↔depth alias.
    return color_!=other.color_ && depth_!=other.depth_ && generation_!=other.generation_;
}

MotionPresenter::MotionPresenter(WGPUDevice device) : playback_(device,0), owner_(motion_owner_id()) {}

void MotionPresenter::retire() noexcept {
    slots_={};
    last_recorded_=last_claimed_=0;
}

void MotionPresenter::reset() noexcept {
    retire();
    left_=right_={};
    midpoint_due_=midpoint_expires_=0;
    left_replay_.reset();
    right_replay_.reset();
    playback_.reset();
}

bool MotionPresenter::admit_source(const MotionSource &source, bool replay) noexcept {
    if (!owner_ || !source.target || !source.token || !source.sealed.epoch || !source.sealed.index ||
        source.deadline_ns<0 || source.produced_ns<0 || source.timeline.time_ns<0) {
        reset();
        return false;
    }
    if (!right_.target) return true;
    const bool same_epoch=source.timeline.epoch==right_.timeline.epoch;
    if (source.timeline.epoch<right_.timeline.epoch ||
        (same_epoch && (source.token<=right_.token || source.timeline.time_ns<=right_.timeline.time_ns))) {
        // A duplicate/rewound receipt within the same timeline cannot seed a pair.
        reset();
        return false;
    }
    if (!same_epoch || source.token-right_.token!=1 || source.deadline_ns<=right_.deadline_ns ||
        source.timeline.time_ns-right_.timeline.time_ns>scene_motion::nominal_pair_limit_ns ||
        source.sealed.epoch!=right_.sealed.epoch || source.sealed.index<=right_.sealed.index ||
        !source.target->disjoint(*right_.target) || bool(right_replay_)!=replay) reset();
    return true;
}

void MotionPresenter::advance_source(const MotionSource &source) noexcept {
    retire();
    left_=std::move(right_);
    right_=source;
    midpoint_due_=midpoint_expires_=0;
}

ScenePlayback::SourceTicket MotionPresenter::publish(const MotionSource &source, const EffectRenderer &renderer,
        const AuthoredPose &pose, const effect_author::Group &group, hse_source::Opacity opacity) {
    if (!admit_source(source,false)) return {};
    if (source.token!=pose.tick || source.timeline.time_ns!=pose.time_ns || source.target->layout()!=pose.target) {
        reset();
        return {};
    }
    const auto ticket=playback_.publish_authored(renderer,pose,group,source.target->views(),opacity);
    if (!ticket) {
        reset();
        return {};
    }
    advance_source(source);
    return ticket;
}

bool MotionPresenter::publish(const MotionSource &source, MotionReplay::Lease replay, bool link_previous) {
    if (!replay) {
        reset();
        return false;
    }
    if (!admit_source(source,true)) return false;
    const bool moves=link_previous && right_replay_ && same_layout(*right_.target,*source.target) && right_replay_->moves_to(*replay);
    advance_source(source);
    left_replay_=moves ? std::move(right_replay_) : MotionReplay::Lease{};
    right_replay_=std::move(replay);
    return true;
}

bool MotionPresenter::paired() const noexcept {
    return left_.target && right_.target && (left_replay_ || playback_.pair_);
}

bool MotionPresenter::arm_midpoint(std::int64_t ready,std::int64_t due,std::int64_t expires) noexcept {
    if (!paired() || !left_.produced_ns || right_.produced_ns<=left_.produced_ns ||
        right_.produced_ns-left_.produced_ns>scene_motion::measured_pair_limit_ns || last_recorded_ ||
        midpoint_due_ || ready<right_.produced_ns || ready-right_.produced_ns>scene_motion::measured_pair_limit_ns ||
        due<=ready || due<=left_.deadline_ns || expires<=due || expires>right_.deadline_ns ||
        expires-ready>right_.produced_ns-left_.produced_ns) return false;
    midpoint_due_=due;
    midpoint_expires_=expires;
    return true;
}


bool MotionPresenter::window_valid(const MotionSlot &slot, bool prepare) const noexcept {
    if (!slot.ordinal || slot.ordinal>slots_.size() || !slot.spare ||
        !paired() || !slot.held || *slot.held!=right_ ||
        slot.completed.epoch!=right_.sealed.epoch ||
        (!prepare && (!left_.sealed.reached_by(slot.completed) || !right_.sealed.reached_by(slot.completed))) ||
        slot.shown_token!=left_.token || slot.shown_ns<(midpoint_due_ ? left_.produced_ns : left_.deadline_ns) ||
        slot.shown_ns>=slot.deadline_ns || slot.now_ns<slot.shown_ns ||
        slot.deadline_ns>=slot.expires_ns || slot.now_ns>=slot.expires_ns) return false;
    if (midpoint_due_) {
        if (slot.ordinal!=1 || slot.deadline_ns!=midpoint_due_ || slot.expires_ns!=midpoint_expires_ ||
            (prepare && slot.now_ns>=slot.deadline_ns)) return false;
        if (prepare) return slot.deadline_ns-slot.now_ns<=slot.lead_ns;
    } else if (slot.expires_ns>right_.deadline_ns ||
               right_.deadline_ns-left_.deadline_ns>scene_motion::nominal_pair_limit_ns) return false;
    if (slot.now_ns>=slot.deadline_ns) return true;
    // Reserve no more than one window of lead, and only after the real source
    // presentation succeeded. Both subtractions are on nonnegative times.
    return prepare && slot.deadline_ns-slot.now_ns<=std::min(slot.lead_ns,
                                                          slot.expires_ns-slot.deadline_ns);
}

bool MotionPresenter::eligible(const MotionSlot &slot) const noexcept {
    if (!window_valid(slot,false) || slot.ordinal<last_claimed_) return false;
    const auto &entry=slots_[slot.ordinal-1];
    return !entry.expired && (!last_recorded_ || entry.matches(slot));
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, const EffectRenderer &renderer,
        WGPUCommandEncoder encoder, HeldSceneTarget::Lease output) {
    return try_record(slot,&renderer,encoder,std::move(output));
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, WGPUCommandEncoder encoder,
        HeldSceneTarget::Lease output) {
    return try_record(slot,nullptr,encoder,std::move(output));
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, const EffectRenderer *renderer,
        WGPUCommandEncoder encoder, HeldSceneTarget::Lease output) {
    if (!encoder || !window_valid(slot,true) || slot.ordinal<=last_recorded_ ||
        (last_recorded_ && slot.deadline_ns<slots_[last_recorded_-1].expires_ns) ||
        next_serial_==std::numeric_limits<std::uint64_t>::max() ||
        !output || !same_layout(*output,*right_.target) || !output->disjoint(*left_.target) ||
        !output->disjoint(*right_.target) || std::ranges::any_of(slots_,[&](const auto &old) {
            return old.bank && !output->disjoint(*old.bank);
        })) return {};
    const auto sample=scene_motion::sample_at(left_.timeline,right_.timeline,
                                            left_.deadline_ns,right_.deadline_ns,slot.deadline_ns);
    if (!sample || sample->offset_ns<=0 || sample->offset_ns>=sample->span_ns) return {};
    if (left_replay_) {
        if (!left_replay_->record_to(*right_replay_,*sample,encoder,*output)) return {};
    } else if (!renderer || !playback_.record_authored_sample(*renderer,encoder,output->layout(),output->views(),
                                                             *sample)) return {};
    last_recorded_=slot.ordinal;
    const MotionRecording recording{++next_serial_,owner_};
    slots_[last_recorded_-1]={std::move(output),recording,{},slot.deadline_ns,slot.expires_ns,false,{},*sample};
    if (left_replay_) slots_[last_recorded_-1].camera=left_replay_->camera_at(*right_replay_,*sample);
    return recording;
}

bool MotionPresenter::submitted(MotionRecording recording, MotionFence fence) noexcept {
    if (!recording || recording.owner!=owner_) return false;
    const auto it=std::ranges::find(slots_,recording,&PendingSlot::recording);
    if (it==slots_.end() || it->expired || it->submitted.index) return false;
    if (fence==MotionFence{}) { it->expired=true; return false; } // worker explicitly canceled
    if (fence.epoch!=right_.sealed.epoch || fence.index<=right_.sealed.index) return false;
    // Callbacks may arrive out of order. Validate against the actual queue
    // indices of neighbors, not against the order in which receipts arrive.
    for (auto other=slots_.begin(); other!=slots_.end(); ++other) {
        if (!other->submitted.index || other==it) continue;
        if (other<it ? other->submitted.index>=fence.index : other->submitted.index<=fence.index)
            return false;
    }
    it->submitted=fence;
    return true;
}

bool MotionPresenter::ready(const MotionSlot &slot) const noexcept {
    if (slot.ordinal<=last_claimed_ || !eligible(slot)) return false;
    const auto &entry=slots_[slot.ordinal-1];
    return entry.matches(slot) && entry.submitted.reached_by(slot.completed);
}

HeldSceneTarget::Lease MotionPresenter::take_ready(const MotionSlot &slot) noexcept {
    return take(slot,{});
}

HeldSceneTarget::Lease MotionPresenter::take_ordered(const MotionSlot &slot, MotionFence tail) noexcept {
    if (!tail.index || tail.epoch!=slot.completed.epoch || tail.index<=slot.completed.index) return {};
    return take(slot,tail);
}

HeldSceneTarget::Lease MotionPresenter::take(const MotionSlot &slot, MotionFence exact_tail) noexcept {
    if (!slot.ordinal || slot.ordinal>slots_.size() || !slot.held || *slot.held!=right_) return {};
    auto &entry=slots_[slot.ordinal-1];
    if (!entry.matches(slot)) return {};
    // Expiry retires only this receipt, not its bank or the next slot.
    if (slot.now_ns>=entry.expires_ns) entry.expired=true;
    if (exact_tail.index) {
        if (slot.ordinal<=last_claimed_ || !eligible(slot) || entry.submitted!=exact_tail) return {};
    } else if (!ready(slot)) return {};
    last_claimed_=slot.ordinal;
    return entry.bank;
}

std::optional<MotionCamera> MotionPresenter::claimed_camera(const MotionSlot &slot) const noexcept {
    if (!slot.ordinal || slot.ordinal!=last_claimed_ || slot.ordinal>slots_.size() ||
        !slot.held || *slot.held!=right_) return {};
    const auto &entry=slots_[slot.ordinal-1];
    if (!entry.matches(slot) || entry.expired || !entry.submitted.reached_by(slot.completed)) return {};
    return entry.camera;
}

std::optional<scene_motion::Sample> MotionPresenter::claimed_sample(const MotionSlot &slot) const noexcept {
    if (!slot.ordinal || slot.ordinal!=last_claimed_ || slot.ordinal>slots_.size() ||
        !slot.held || *slot.held!=right_) return {};
    const auto &entry=slots_[slot.ordinal-1];
    if (!entry.matches(slot) || entry.expired) return {};
    return entry.sample;
}

} // namespace at1::wgpu_scene
