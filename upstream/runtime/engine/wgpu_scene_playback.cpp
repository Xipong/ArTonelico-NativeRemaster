#include "at1/wgpu_scene_playback.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace at1::wgpu_scene {
namespace {

bool accepts(PoseTarget expected, PoseTarget actual, const Pass &pass) noexcept {
    if (actual != expected || !pass.color || !pass.depth || !pass.valid_scissor() ||
        (pass.load != WGPULoadOp_Clear && pass.load != WGPULoadOp_Load)) return false;
    const auto [x, y, w, h] = pass.scissor;
    return !w || !h || (x < actual.width && w <= actual.width - x &&
                        y < actual.height && h <= actual.height - y);
}

WGPUBuffer upload_vertices(WGPUDevice device, std::span<const Vertex> vertices) {
    auto desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size = vertices.size_bytes();
    desc.usage = WGPUBufferUsage_Vertex;
    desc.mappedAtCreation = true;
    const auto buffer = wgpuDeviceCreateBuffer(device, &desc);
    if (!buffer) return nullptr;
    auto *dst = static_cast<std::byte *>(wgpuBufferGetMappedRange(buffer, 0, vertices.size_bytes()));
    if (!dst) { wgpuBufferRelease(buffer); return nullptr; }
    std::memcpy(dst, vertices.data(), vertices.size_bytes());
    wgpuBufferUnmap(buffer);
    return buffer;
}

bool finite_shading(const Vertex &v) noexcept {
    return std::isfinite(v.u) && std::isfinite(v.v) && std::isfinite(v.r) &&
           std::isfinite(v.g) && std::isfinite(v.b) && std::isfinite(v.a);
}

std::uint64_t motion_owner_id() noexcept {
    static std::atomic<std::uint64_t> next{0};
    auto value=next.load(std::memory_order_relaxed);
    constexpr auto max=std::numeric_limits<std::uint64_t>::max();
    while (value!=max) {
        if (next.compare_exchange_weak(value,value+1,std::memory_order_relaxed)) return value+1;
    }
    return 0;
}

} // namespace

bool ScenePlayback::AuthoredState::matches(const AuthoredState &other) const noexcept {
    return !renderer.owner_before(other.renderer) && !other.renderer.owner_before(renderer) &&
        depth_max==other.depth_max && x_scale==other.x_scale &&
        clip.x16==other.clip.x16 && clip.y16==other.clip.y16 &&
        clip.width==other.clip.width && clip.height==other.clip.height &&
        clear.r==other.clear.r && clear.g==other.clear.g && clear.b==other.clear.b && clear.a==other.clear.a &&
        clips==other.clips && topology==other.topology;
}

std::optional<Pass> ScenePlayback::AuthoredState::pass_for(const EffectRenderer &effect,
                                                          EffectTarget scene, PoseTarget target) const {
    const auto owner=renderer.lock();
    if (!owner || owner.get()!=effect.storage_.get() || scene.width!=target.width || scene.height!=target.height ||
        scene.depth_max!=depth_max || scene.x_scale!=x_scale) return {};
    return Pass{scene.color,scene.depth,WGPULoadOp_Clear,clear};
}

ScenePlayback::Source::Source(const NativePose &input)
    : tick_(input.tick), continuity_(input.continuity), time_ns_(input.time_ns), target_(input.target) {
    points_.reserve(input.vertices.size());
    shading_.reserve(input.vertices.size());
    for (const auto &v : input.vertices) {
        points_.push_back({v.x, v.y, v.z, v.w});
        shading_.push_back({v.u, v.v, v.r, v.g, v.b, v.a});
    }
    identities_.reserve(input.parts.size());
    draws_.reserve(input.parts.size());
    materials_.reserve(input.parts.size());
    for (const auto &part : input.parts) {
        identities_.push_back(part.identity);
        draws_.push_back({part.material ? part.material->group() : nullptr,
                          part.identity.first, part.identity.count, part.paint,part.policy});
        materials_.push_back(part.material);
    }
}

ScenePlayback::Source::~Source() {
    if (buffer_) wgpuBufferRelease(buffer_);
}

scene_motion::ScenePose ScenePlayback::Source::pose() const noexcept {
    return {tick_, continuity_, time_ns_, target_.width, target_.height, identities_, points_};
}

bool ScenePlayback::Source::same_shading(const Source &other) const noexcept {
    // Pair::bind already checked counts and ordered ranges. Only clip XYZW
    // are interpolated; cut rather than borrowing a changed UV/tint/material.
    return bool(authored_)==bool(other.authored_) && (!authored_ || authored_->matches(*other.authored_)) &&
        std::ranges::equal(draws_, other.draws_, [](const Draw &a, const Draw &b) {
        return a.material == b.material && a.paint == b.paint && a.policy == b.policy;
    }) && std::ranges::equal(shading_,other.shading_);
}

bool ScenePlayback::Source::record(const Painter &painter, WGPUCommandEncoder encoder,
                                   PoseTarget target, const Pass &pass) const {
    return !authored_ && accepts(target_, target, pass) &&
           painter.encode(encoder, pass, buffer_, static_cast<std::uint32_t>(points_.size()), draws_);
}

bool ScenePlayback::Source::record(const EffectRenderer &renderer, WGPUCommandEncoder encoder,
                                   PoseTarget target, EffectTarget scene) const {
    if (!authored_ || !encoder || target!=target_) return false;
    const auto pass=authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(authored_->device);
    return pass && painter && accepts(target_,target,*pass) &&
           painter->encode_clipped(encoder,*pass,{buffer_},static_cast<std::uint32_t>(points_.size()),draws_,authored_->clips);
}

ScenePlayback::ScenePlayback(WGPUDevice device, std::int64_t playout_delay_ns)
    : device_(device), delay_ns_(playout_delay_ns) {
    if (!device_) return;
    wgpuDeviceAddRef(device_);
    auto limits = WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(device_, &limits) == WGPUStatus_Success) {
        max_buffer_size_ = limits.maxBufferSize;
        max_extent_ = limits.maxTextureDimension2D;
    }
}

ScenePlayback::~ScenePlayback() {
    reset();
    if (device_) wgpuDeviceRelease(device_);
}

ScenePlayback::SourceTicket ScenePlayback::publish(const NativePose &input) try {
    return publish(input,{});
} catch (const std::bad_alloc &) {
    return {}; // no borrowed spans, uploads or history have been committed yet
}

ScenePlayback::SourceTicket ScenePlayback::publish(const NativePose &input, std::optional<AuthoredState> authored) {
    if (!device_ || !input.target.generation || !input.target.width || !input.target.height ||
        input.target.width > max_extent_ || input.target.height > max_extent_ ||
        !input.continuity || input.time_ns < 0 ||
        input.vertices.size() > std::numeric_limits<std::uint32_t>::max() ||
        input.vertices.size() > max_buffer_size_ / sizeof(Vertex) ||
        input.parts.size() > input.vertices.size() / 3 ||
        (current_ && (input.tick <= current_->tick_ || input.time_ns <= current_->time_ns_))) return {};

    if (!std::ranges::all_of(input.parts, [](const PosePart &part) {
        return part.material && part.material->supports(part.paint) && part.policy.valid();
    })) return {};
    if (!std::ranges::all_of(input.vertices,finite_shading)) return {};
    auto source = std::shared_ptr<Source>(new Source(input));
    source->authored_=std::move(authored);
    if (!scene_motion::valid_pose(source->pose())) return {};
    if (!input.vertices.empty()) {
        source->buffer_ = upload_vertices(device_, input.vertices);
        if (!source->buffer_) return {};
    }

    std::optional<scene_motion::Pair> candidate;
    if (current_ && current_->target_ == source->target_) {
        candidate = scene_motion::Pair::bind(current_->pose(), source->pose());
        if (candidate && !current_->same_shading(*source)) candidate.reset();
    }

    if (!current_ || current_->target_ != source->target_ || current_->continuity_ != source->continuity_)
        cadence_.reset(source->time_ns_);
    pair_.reset(); // retire borrowed spans before releasing their owners
    previous_ = std::move(current_);
    current_ = source;
    pair_ = candidate;
    return source;
}

ScenePlayback::SourceTicket ScenePlayback::publish_authored(const EffectRenderer &renderer,
        const AuthoredPose &input, const effect_author::Group &group, EffectTarget scene,
        hse_source::Opacity opacity) try {
    const auto cut=[this]() -> SourceTicket { reset(); return {}; };
    if (input.coverage!=TargetCoverage::complete || !renderer.painter_on(device_) ||
        input.target.width!=scene.width || input.target.height!=scene.height ||
        input.parts.size()>127 || group.passes.size()!=input.parts.size()+1) return cut();
    for (std::size_t i=0;i<input.parts.size();++i) {
        const auto &p=input.parts[i];
        if (!p.part || !p.lifetime || std::ranges::find(input.parts.first(i),p.part,&AuthoredPart::part)
                !=input.parts.first(i).end()) return cut();
    }
    auto plan=renderer.prepare_direct(group,scene,opacity);
    if (!plan) return cut();

    AuthoredState state{renderer.storage_,device_,scene.depth_max,scene.x_scale,group.surfaces[0].clip,
                        plan->clear,std::move(plan->clips),{}};
    state.topology.reserve(plan->vertices.size()+plan->parts.size());
    std::vector<PosePart> parts;
    parts.reserve(plan->parts.size());
    for (std::size_t i=0;i<plan->parts.size();++i) {
        auto &part=plan->parts[i];
        const auto &id=input.parts[part.author_index-1];
        parts.push_back({{id.part,id.lifetime,part.version,part.draw.first,part.draw.count},
                         std::move(part.material),part.draw.paint,part.draw.policy});
        const auto *mesh=std::get_if<effect_author::MeshDraw>(&group.passes[part.author_index]);
        state.topology.push_back(mesh!=nullptr);
        if (mesh) {
            const auto indices=std::span(mesh->geometry->indices).subspan(mesh->first,mesh->count);
            state.topology.insert(state.topology.end(),indices.begin(),indices.end());
        }
    }
    auto ticket=publish({input.tick,input.continuity,input.time_ns,input.target,parts,plan->vertices},std::move(state));
    return ticket ? ticket : cut();
} catch (const std::bad_alloc &) {
    reset(); // An unretained source is a discontinuity, including exhaustion.
    return {};
}

void ScenePlayback::reset() noexcept {
    pair_.reset();
    previous_.reset();
    current_.reset();
    cadence_.reset(0);
}

bool ScenePlayback::record_intermediate(std::int64_t now_ns, const Painter &painter,
                                        WGPUCommandEncoder encoder, PoseTarget target, const Pass &pass) {
    return pair_ && !current_->authored_ && record_pair(now_ns,painter,encoder,target,pass);
}

bool ScenePlayback::record_intermediate(std::int64_t now_ns, const EffectRenderer &renderer,
                                        WGPUCommandEncoder encoder, PoseTarget target, EffectTarget scene) {
    if (!pair_ || !current_->authored_ || target!=current_->target_) return false;
    const auto pass=current_->authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(device_);
    return pass && painter && record_pair(now_ns,*painter,encoder,target,*pass);
}

bool ScenePlayback::record_pair(std::int64_t now_ns, const Painter &painter,
                                WGPUCommandEncoder encoder, PoseTarget target, const Pass &pass) {
    if (!pair_ || !encoder || !painter.supports_interpolation() || !accepts(current_->target_, target, pass))
        return false;
    const auto sample = cadence_.next(*pair_, now_ns, delay_ns_);
    return sample && record_sample(*sample,painter,encoder,target,pass);
}

bool ScenePlayback::record_authored_sample(const EffectRenderer &renderer, WGPUCommandEncoder encoder,
        PoseTarget target, EffectTarget scene, scene_motion::Sample sample) const {
    if (sample.offset_ns<=0 || sample.offset_ns>=sample.span_ns) return false;
    if (!pair_ || !current_->authored_ || target!=current_->target_) return false;
    const auto pass=current_->authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(device_);
    return pass && painter && record_sample(sample,*painter,encoder,target,*pass);
}

bool ScenePlayback::record_sample(scene_motion::Sample sample, const Painter &painter,
                                  WGPUCommandEncoder encoder, PoseTarget target, const Pass &pass) const {
    if (!encoder || !painter.supports_interpolation() || !accepts(current_->target_,target,pass)) return false;
    std::span<const Painter::Clip> clips;
    if (current_->authored_) clips=current_->authored_->clips;
    return painter.encode_interpolated(encoder,pass,previous_->buffer_,current_->buffer_,
        static_cast<std::uint32_t>(current_->points_.size()),sample.alpha(),current_->draws_,clips);
}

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

AuthoredMotion::AuthoredMotion(WGPUDevice device) : playback_(device,0), owner_(motion_owner_id()) {}

void AuthoredMotion::retire() noexcept {
    slots_={};
    last_recorded_=last_claimed_=0;
}

void AuthoredMotion::reset() noexcept {
    retire();
    left_=right_={};
    playback_.reset();
}

ScenePlayback::SourceTicket AuthoredMotion::publish(const MotionSource &source, const EffectRenderer &renderer,
        const AuthoredPose &pose, const effect_author::Group &group, hse_source::Opacity opacity) {
    if (!source.target || !source.token || !source.sealed.epoch || !source.sealed.index ||
        source.token!=pose.tick || source.target->layout()!=pose.target || source.deadline_ns<0) {
        reset();
        return {};
    }
    if (right_.target && (source.token<=right_.token || source.deadline_ns<=right_.deadline_ns)) {
        // A duplicate/rewound receipt cannot arm even one side of a pair.
        reset();
        return {};
    }
    if (right_.target && (source.token-right_.token!=1 || source.deadline_ns-right_.deadline_ns>50'000'000 ||
        source.sealed.epoch!=right_.sealed.epoch || source.sealed.index<=right_.sealed.index ||
        !source.target->disjoint(*right_.target))) reset();
    const auto ticket=playback_.publish_authored(renderer,pose,group,source.target->views(),opacity);
    if (!ticket) {
        reset();
        return {};
    }
    retire();
    left_=std::move(right_);
    right_=source;
    return ticket;
}

scene_motion::DeadlinePlan AuthoredMotion::plan_deadlines(int hz, std::int64_t phase_ns) const noexcept {
    if (!playback_.pair_ || !left_.target || !right_.target) return {};
    return scene_motion::plan_deadlines(hz,phase_ns,left_.deadline_ns,right_.deadline_ns);
}

bool AuthoredMotion::window_valid(const MotionSlot &slot, bool prepare) const noexcept {
    if (!slot.ordinal || slot.ordinal>slots_.size() || !slot.spare ||
        !playback_.pair_ || !left_.target || !slot.held || *slot.held!=right_ ||
        !left_.sealed.reached_by(slot.completed) || !right_.sealed.reached_by(slot.completed) ||
        slot.shown_token!=left_.token || slot.shown_ns<left_.deadline_ns ||
        slot.shown_ns>=slot.deadline_ns || slot.now_ns<slot.shown_ns ||
        slot.deadline_ns>=slot.expires_ns || slot.now_ns>=slot.expires_ns ||
        slot.expires_ns>right_.deadline_ns) return false;
    if (slot.now_ns>=slot.deadline_ns) return true;
    // Reserve no more than one window of lead, and only after the real source
    // presentation succeeded. Both subtractions are on nonnegative times.
    return prepare && slot.deadline_ns-slot.now_ns<=std::min(slot.lead_ns,
                                                          slot.expires_ns-slot.deadline_ns);
}

bool AuthoredMotion::eligible(const MotionSlot &slot) const noexcept {
    if (!window_valid(slot,false) || slot.ordinal<last_claimed_) return false;
    const auto &entry=slots_[slot.ordinal-1];
    return !entry.expired && (!last_recorded_ || entry.matches(slot));
}

MotionRecording AuthoredMotion::try_record(const MotionSlot &slot, const EffectRenderer &renderer,
        WGPUCommandEncoder encoder, HeldSceneTarget::Lease output) {
    if (!owner_ || !window_valid(slot,true) || slot.ordinal<=last_recorded_ ||
        (last_recorded_ && slot.deadline_ns<slots_[last_recorded_-1].expires_ns) ||
        next_serial_==std::numeric_limits<std::uint64_t>::max() ||
        !output || output->layout()!=right_.target->layout() || !output->disjoint(*left_.target) ||
        !output->disjoint(*right_.target) || std::ranges::any_of(slots_,[&](const auto &old) {
            return old.bank && !output->disjoint(*old.bank);
        })) return {};
    const auto start=left_.deadline_ns;
    if (!playback_.record_authored_sample(renderer,encoder,output->layout(),output->views(),
            {slot.deadline_ns-start,right_.deadline_ns-start})) return {};
    last_recorded_=slot.ordinal;
    const MotionRecording recording{++next_serial_,owner_};
    slots_[last_recorded_-1]={std::move(output),recording,{},slot.deadline_ns,slot.expires_ns};
    return recording;
}

bool AuthoredMotion::submitted(MotionRecording recording, MotionFence fence) noexcept {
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

HeldSceneTarget::Lease AuthoredMotion::take_ready(const MotionSlot &slot) noexcept {
    if (!slot.ordinal || slot.ordinal>slots_.size() || !slot.held || *slot.held!=right_) return {};
    auto &entry=slots_[slot.ordinal-1];
    if (!entry.matches(slot)) return {};
    // Expiry retires only this receipt, not its bank or the next slot.
    if (slot.now_ns>=entry.expires_ns) entry.expired=true;
    if (slot.ordinal<=last_claimed_ || !eligible(slot) || !entry.submitted.reached_by(slot.completed)) return {};
    last_claimed_=slot.ordinal;
    return entry.bank;
}

} // namespace at1::wgpu_scene
