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

bool texture_matches(At1HalTexture texture,PoseTarget layout,At1HalTextureFormat format) {
    return texture && at1HalTextureGetFormat(texture)==format &&
        at1HalTextureGetWidth(texture)==layout.width && at1HalTextureGetHeight(texture)==layout.height &&
        at1HalTextureGetDepthOrArrayLayers(texture)==1 && at1HalTextureGetMipLevelCount(texture)==1 &&
        at1HalTextureGetSampleCount(texture)==1 && (at1HalTextureGetUsage(texture)&At1HalTextureUsage_RenderAttachment);
}

bool valid_target(PoseTarget layout,std::uint64_t generation,At1HalTexture color,
                  std::uint32_t depth_max,float x_scale) {
    return layout.generation && layout.width && layout.height && generation && depth_max &&
        std::isfinite(x_scale) && x_scale>0 && texture_matches(color,layout,Painter::color_format);
}

} // namespace

HeldSceneTarget::HeldSceneTarget(PoseTarget layout, std::uint64_t generation, At1HalTexture color,
        At1HalTexture depth, std::uint32_t depth_max, float x_scale)
    : layout_(layout), generation_(generation), color_(color), depth_(depth), views_{
        nullptr,nullptr,nullptr,layout.width,layout.height,depth_max,x_scale} {
    at1HalTextureAddRef(color_);
    if (depth_) {
        at1HalTextureAddRef(depth_);
        views_.color=at1HalTextureCreateView(color_,nullptr);
        views_.depth=at1HalTextureCreateView(depth_,nullptr);
    }
}

HeldSceneTarget::~HeldSceneTarget() {
    if (views_.color) at1HalTextureViewRelease(views_.color);
    if (views_.depth) at1HalTextureViewRelease(views_.depth);
    at1HalTextureRelease(color_);
    if (depth_) at1HalTextureRelease(depth_);
}

HeldSceneTarget::Lease HeldSceneTarget::retain(PoseTarget layout, std::uint64_t generation,
        At1HalTexture color, At1HalTexture depth, std::uint32_t depth_max, float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale) ||
        !texture_matches(depth,layout,Painter::depth_format)) return {};
    auto lease=Lease(new HeldSceneTarget(layout,generation,color,depth,depth_max,x_scale));
    return lease->views_.color && lease->views_.depth ? lease : Lease{};
} catch (const std::bad_alloc &) { return {}; }

HeldSceneTarget::Lease HeldSceneTarget::retain_source(PoseTarget layout,std::uint64_t generation,
        At1HalTexture color,std::uint32_t depth_max,float x_scale) try {
    if (!valid_target(layout,generation,color,depth_max,x_scale)) return {};
    return Lease(new HeldSceneTarget(layout,generation,color,nullptr,depth_max,x_scale));
} catch (const std::bad_alloc &) { return {}; }

bool HeldSceneTarget::disjoint(const HeldSceneTarget &other) const noexcept {
    // Formats differ, so there is no possible color↔depth alias.
    return color_!=other.color_ && (!depth_ || !other.depth_ || depth_!=other.depth_) &&
        generation_!=other.generation_;
}

MotionPresenter::MotionPresenter(At1HalDevice device) : playback_(device,0), owner_(motion_owner_id()) {}

void MotionPresenter::retire() noexcept {
    slots_={};
    last_recorded_=last_claimed_=0;
}

void MotionPresenter::reset() noexcept {
    retire();
    left_=right_={};
    midpoint_due_=midpoint_expires_=0;
    left_scene_.reset();
    right_scene_.reset();
    playback_.reset();
}

bool MotionPresenter::admit_source(const MotionSource &source, bool scene) noexcept {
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
    const auto gap=same_epoch ? source.token-right_.token : 0;
    const bool adjacent=gap==1 && source.held==decltype(source.held){};
    bool held_world=scene && gap>1 && gap<=source.held.size()+1;
    auto time=right_.timeline.time_ns,deadline=right_.deadline_ns;
    for (unsigned i=0;i<source.held.size();++i) {
        const auto &held=source.held[i];
        if (i+1>=gap) { held_world &= held==HeldWorldSource{}; continue; }
        held_world &= held.token==right_.token+i+1 && held.color==right_.target->color() &&
            held.timeline.epoch==right_.timeline.epoch && time<held.timeline.time_ns &&
            held.timeline.time_ns<source.timeline.time_ns && deadline<held.deadline_ns &&
            held.deadline_ns<source.deadline_ns;
        time=held.timeline.time_ns;deadline=held.deadline_ns;
    }
    // Native recipes own independent retained geometry and depth prefixes.
    // Their source targets are immutable color leases, so a depth-only
    // source may share the same color. Writable authored endpoints and every
    // optional output retain the stricter disjoint attachment contract.
    const bool immutable_sources=scene && !source.target->depth() && !right_.target->depth();
    if (!same_epoch || (!adjacent && !held_world) || source.deadline_ns<=right_.deadline_ns ||
        source.timeline.time_ns-right_.timeline.time_ns>scene_motion::nominal_pair_limit_ns ||
        source.sealed.epoch!=right_.sealed.epoch || source.sealed.index<=right_.sealed.index ||
        (!immutable_sources && !source.target->disjoint(*right_.target)) || bool(right_scene_)!=scene) reset();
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

bool MotionPresenter::publish(const MotionSource &source, MotionScene::Lease scene, bool link_previous) {
    if (!scene) {
        reset();
        return false;
    }
    if (!admit_source(source,true)) return false;
    const bool moves=link_previous && right_scene_ && same_layout(*right_.target,*source.target) && right_scene_->moves_to(*scene);
    advance_source(source);
    left_scene_=moves ? std::move(right_scene_) : MotionScene::Lease{};
    right_scene_=std::move(scene);
    return true;
}

bool MotionPresenter::paired() const noexcept {
    return left_.target && right_.target && (left_scene_ || playback_.pair_);
}

bool MotionPresenter::arm_midpoint(std::int64_t ready,std::int64_t due,std::int64_t expires) noexcept {
    if (!paired() || right_.held[0] || !left_.produced_ns || right_.produced_ns<=left_.produced_ns ||
        right_.produced_ns-left_.produced_ns>scene_motion::measured_pair_limit_ns || last_recorded_ ||
        midpoint_due_ || ready<right_.produced_ns || ready-right_.produced_ns>scene_motion::measured_pair_limit_ns ||
        due<=ready || due<=left_.deadline_ns || expires<=due || expires>right_.deadline_ns ||
        expires-ready>right_.produced_ns-left_.produced_ns) return false;
    midpoint_due_=due;
    midpoint_expires_=expires;
    return true;
}


std::int64_t reserved_held_lookahead_ns(const MotionSource &left,const MotionSource &right,
                                      std::int64_t deadline,unsigned ordinal,unsigned hz) noexcept {
    constexpr auto transport_limit=1'000'000'000ll/scene_motion::nominal_source_rate_hz;
    if (!hz || hz>scene_motion::max_rate_hz || hz%scene_motion::nominal_source_rate_hz)
        return held_record_limit_ns;
    auto previous_deadline=left.deadline_ns,previous_time=left.timeline.time_ns;
    for (unsigned i=0;i<right.held.size();++i) {
        const auto &held=right.held[i];
        if (!held || held.token!=left.token+i+1 || held.timeline.epoch!=left.timeline.epoch ||
            previous_deadline<0 || previous_time<0 || held.deadline_ns<=previous_deadline ||
            held.timeline.time_ns<=previous_time) return held_record_limit_ns;
        if (held.deadline_ns==deadline && ordinal==(i+1)*hz/scene_motion::nominal_source_rate_hz) {
            const auto span=std::min({deadline-previous_deadline,held.timeline.time_ns-previous_time,
                                      std::int64_t(transport_limit)});
            return std::max(held_record_limit_ns,span);
        }
        previous_deadline=held.deadline_ns;previous_time=held.timeline.time_ns;
    }
    return held_record_limit_ns;
}

bool MotionPresenter::window_valid(const MotionSlot &slot, bool prepare) const noexcept {
    const auto limit=right_.held[0] ? (right_.token-left_.token)*scene_motion::max_rate_hz/scene_motion::nominal_source_rate_hz-1
                                   : scene_motion::max_single_source_slots;
    if (!slot.ordinal || slot.ordinal>limit || !slot.spare ||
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
    // Start bounded CPU preparation only after the actual A presentation.
    // A certified held pair can prepare a later nominal slot while its
    // display eligibility and exact sample remain tied to that slot.
    auto max_lead=slot.expires_ns-slot.deadline_ns;
    if (right_.held[0] && slot.prepared_held_slot)
        max_lead=slot.reserved_held_source
            ? reserved_held_lookahead_ns(left_,right_,slot.deadline_ns,slot.ordinal,slot.rate_hz)
            : held_record_limit_ns;
    return prepare && slot.deadline_ns-slot.now_ns<=std::min(slot.lead_ns,max_lead);
}

bool MotionPresenter::eligible(const MotionSlot &slot) const noexcept {
    if (!window_valid(slot,false) || slot.ordinal<last_claimed_) return false;
    const auto &entry=slots_[slot.ordinal-1];
    return !entry.expired && (!last_recorded_ || entry.matches(slot));
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, const EffectRenderer &renderer,
        At1HalEncoder encoder, HeldSceneTarget::Lease output) {
    unsigned used=0;
    return try_record(slot,&renderer,std::span(&encoder,1),std::move(output),used);
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, const EffectRenderer &renderer,
        std::span<const At1HalEncoder> encoders,HeldSceneTarget::Lease output,unsigned &used) {
    return try_record(slot,&renderer,encoders,std::move(output),used);
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, At1HalEncoder encoder,
        HeldSceneTarget::Lease output) {
    unsigned used=0;
    return try_record(slot,nullptr,std::span(&encoder,1),std::move(output),used);
}

MotionRecording MotionPresenter::try_record(const MotionSlot &slot, const EffectRenderer *renderer,
        std::span<const At1HalEncoder> encoders,HeldSceneTarget::Lease output,unsigned &used) {
    used=0;
    if (encoders.empty() || !encoders.front() || !window_valid(slot,true) || slot.ordinal<=last_recorded_ ||
        (last_recorded_ && slot.deadline_ns<slots_[last_recorded_-1].expires_ns) ||
        next_serial_==std::numeric_limits<std::uint64_t>::max() ||
        !output || !output->depth() || !same_layout(*output,*right_.target) || !output->disjoint(*left_.target) ||
        !output->disjoint(*right_.target) || std::ranges::any_of(slots_,[&](const auto &old) {
            return old.bank && !output->disjoint(*old.bank);
        })) return {};
    const auto sample=scene_motion::sample_at(left_.timeline,right_.timeline,
                                            left_.deadline_ns,right_.deadline_ns,slot.deadline_ns);
    if (!sample || sample->offset_ns<=0 || sample->offset_ns>=sample->span_ns) return {};
    if (left_scene_) {
        used=left_scene_->record_ordered(*right_scene_,*sample,encoders,*output);
        if (!used || used>encoders.size()) { used=0; return {}; }
    } else {
        if (!renderer || !playback_.record_authored_sample(*renderer,encoders.front(),output->layout(),
                                                           output->views(),*sample)) return {};
        used=1;
    }
    last_recorded_=slot.ordinal;
    const MotionRecording recording{++next_serial_,owner_};
    slots_[last_recorded_-1]={std::move(output),recording,{},slot.deadline_ns,slot.expires_ns,false,{},*sample};
    if (left_scene_) slots_[last_recorded_-1].camera=left_scene_->camera_at(*right_scene_,*sample);
    return recording;
}

bool MotionPresenter::submitted(MotionRecording recording, MotionFence fence) noexcept {
    if (!recording || recording.owner!=owner_) return false;
    const auto it=std::ranges::find(slots_,recording,&PendingSlot::recording);
    if (it==slots_.end() || it->expired || it->submitted.index) return false;
    if (fence==MotionFence{}) {
        it->expired=true;
        it->bank.reset(); // caller still owns any unsubmitted commands
        return false;
    }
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

void MotionPresenter::release_claim(const MotionSlot &slot) noexcept {
    if (!slot.ordinal || slot.ordinal!=last_claimed_ || slot.ordinal>slots_.size() ||
        !slot.held || *slot.held!=right_) return;
    auto &entry=slots_[slot.ordinal-1];
    if (entry.matches(slot)) entry.bank.reset();
}

void MotionPresenter::expire_outputs(std::int64_t now_ns) noexcept {
    for (auto &entry:slots_) if (entry.bank && now_ns>=entry.expires_ns) {
        entry.expired=true;
        entry.bank.reset();
    }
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
