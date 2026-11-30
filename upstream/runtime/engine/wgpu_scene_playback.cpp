#include "at1/wgpu_scene_playback.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace at1::wgpu_scene {
namespace {

bool accepts(PoseTarget expected, PoseTarget actual, const Pass &pass) noexcept {
    if (actual != expected || !pass.color || !pass.depth || !pass.valid_scissor() ||
        (pass.load != At1HalLoadOp_Clear && pass.load != At1HalLoadOp_Load)) return false;
    const auto [x, y, w, h] = pass.scissor;
    return !w || !h || (x < actual.width && w <= actual.width - x &&
                        y < actual.height && h <= actual.height - y);
}

At1HalBuffer upload_vertices(At1HalDevice device, std::span<const Vertex> vertices) {
    auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    desc.size = vertices.size_bytes();
    desc.usage = At1HalBufferUsage_Vertex;
    desc.mappedAtCreation = true;
    const auto buffer = at1HalDeviceCreateBuffer(device, &desc);
    if (!buffer) return nullptr;
    auto *dst = static_cast<std::byte *>(at1HalBufferGetMappedRange(buffer, 0, vertices.size_bytes()));
    if (!dst) { at1HalBufferRelease(buffer); return nullptr; }
    std::memcpy(dst, vertices.data(), vertices.size_bytes());
    at1HalBufferUnmap(buffer);
    return buffer;
}

bool finite_shading(const Vertex &v) noexcept {
    return std::isfinite(v.u) && std::isfinite(v.v) && std::isfinite(v.r) &&
           std::isfinite(v.g) && std::isfinite(v.b) && std::isfinite(v.a);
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
    return Pass{scene.color,scene.depth,At1HalLoadOp_Clear,clear};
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
        needs_backdrop_ |= reads_backdrop(part.paint);
    }
}

ScenePlayback::Source::~Source() {
    if (buffer_) at1HalBufferRelease(buffer_);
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

bool ScenePlayback::Source::record(const Painter &painter, At1HalEncoder encoder,
                                   PoseTarget target, const Pass &pass) const {
    return !authored_ && accepts(target_, target, pass) &&
           painter.encode_clipped(encoder,pass,{.vertices=buffer_,.vertex_offset=vertex_offset_},
                                  static_cast<std::uint32_t>(points_.size()),draws_,{});
}

bool ScenePlayback::Source::record(const EffectRenderer &renderer, At1HalEncoder encoder,
                                   PoseTarget target, EffectTarget scene) const {
    if (!authored_ || !encoder || target!=target_) return false;
    const auto pass=authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(authored_->device);
    return pass && painter && accepts(target_,target,*pass) &&
           painter->encode_clipped(encoder,*pass,{.vertices=buffer_,.vertex_offset=vertex_offset_},
                                  static_cast<std::uint32_t>(points_.size()),draws_,authored_->clips);
}

ScenePlayback::ScenePlayback(At1HalDevice device, std::int64_t playout_delay_ns)
    : device_(device), delay_ns_(playout_delay_ns) {
    if (!device_) return;
    at1HalDeviceAddRef(device_);
    auto limits = AT1_HAL_LIMITS_INIT;
    if (at1HalDeviceGetLimits(device_, &limits) == At1HalStatus_Success) {
        max_buffer_size_ = limits.maxBufferSize;
        max_extent_ = limits.maxTextureDimension2D;
    }
}

ScenePlayback::~ScenePlayback() {
    reset();
    if (device_) at1HalDeviceRelease(device_);
}

ScenePlayback::SourceTicket ScenePlayback::publish(const NativePose &input) try {
    return publish(input,{});
} catch (const std::bad_alloc &) {
    return {}; // no borrowed spans, uploads or history have been committed yet
}

ScenePlayback::SourceTicket ScenePlayback::publish(const NativePose &input, std::optional<AuthoredState> authored,
                                                   bool measured,const EffectRenderer *renderer,
                                                   std::vector<Vertex> *owned_vertices) {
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
        // The source ticket owns a GPU range in the same allocator used by
        // ordinary authored recordings. It survives page rollover and renderer
        // reset without any CPU rewrite of already encoded vertices.
        source->buffer_ = renderer && owned_vertices ?
            renderer->upload_geometry(*owned_vertices,source->vertex_offset_) : upload_vertices(device_,input.vertices);
        if (!source->buffer_) return {};
    }

    std::optional<scene_motion::Pair> candidate;
    if (current_ && current_->target_ == source->target_) {
        candidate = scene_motion::Pair::bind(current_->pose(), source->pose(),measured);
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
        hse_source::Opacity opacity) {
    return publish_authored(renderer,input,group,scene,opacity,false);
}

ScenePlayback::SourceTicket ScenePlayback::publish_authored(const EffectRenderer &renderer,
        const AuthoredPose &input, const effect_author::Group &group, EffectTarget scene,
        hse_source::Opacity opacity, bool measured) try {
    const auto cut=[this]() -> SourceTicket { reset(); return {}; };
    if (input.coverage!=TargetCoverage::complete || !renderer.painter_on(device_) ||
        input.target.width!=scene.width || input.target.height!=scene.height ||
        input.parts.size()>127 || group.passes.size()!=input.parts.size()+1) return cut();
    // Uniqueness is independent of render order. Keep authored runs intact
    // and compare a small, allocation-free sorted set instead of N² searches.
    std::array<std::pair<std::uint64_t,std::uint64_t>,127> keys{};
    for (std::size_t i=0;i<input.parts.size();++i) {
        const auto &p=input.parts[i];
        if (!p.part || !p.lifetime) return cut();
        keys[i]={p.part,p.lifetime};
    }
    auto used_keys=std::span(keys).first(input.parts.size());
    std::ranges::sort(used_keys);
    if (std::ranges::adjacent_find(used_keys)!=used_keys.end()) return cut();
    auto plan=renderer.prepare_direct(group,scene,opacity);
    if (!plan) return cut();
    const auto valid_clip=[&](const auto &rect) {
        const auto [x,y,w,h]=rect;
        return w && h && x<input.target.width && w<=input.target.width-x &&
                         y<input.target.height && h<=input.target.height-y;
    };
    if (plan->parts.size()!=plan->clips.size() || !std::ranges::all_of(plan->clips,valid_clip)) return cut();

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
    auto ticket=publish({input.tick,input.continuity,input.time_ns,input.target,parts,plan->vertices},std::move(state),measured,
                        &renderer,&plan->vertices);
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
                                        At1HalEncoder encoder, PoseTarget target, const Pass &pass) {
    return pair_ && !current_->authored_ && record_pair(now_ns,painter,encoder,target,pass);
}

bool ScenePlayback::record_intermediate(std::int64_t now_ns, const EffectRenderer &renderer,
                                        At1HalEncoder encoder, PoseTarget target, EffectTarget scene) {
    if (!pair_ || !current_->authored_ || target!=current_->target_) return false;
    const auto pass=current_->authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(device_);
    return pass && painter && record_pair(now_ns,*painter,encoder,target,*pass);
}

bool ScenePlayback::record_pair(std::int64_t now_ns, const Painter &painter,
                                At1HalEncoder encoder, PoseTarget target, const Pass &pass) {
    if (!pair_ || !encoder || !painter.supports_interpolation() || !accepts(current_->target_, target, pass))
        return false;
    const auto sample = cadence_.next(*pair_, now_ns, delay_ns_);
    return sample && record_sample(*sample,painter,encoder,target,pass);
}

bool ScenePlayback::record_authored_sample(const EffectRenderer &renderer, At1HalEncoder encoder,
        PoseTarget target, EffectTarget scene, scene_motion::Sample sample) const {
    if (sample.offset_ns<=0 || sample.offset_ns>=sample.span_ns) return false;
    if (!pair_ || !current_->authored_ || target!=current_->target_) return false;
    const auto pass=current_->authored_->pass_for(renderer,scene,target);
    const auto *painter=renderer.painter_on(device_);
    return pass && painter && record_sample(sample,*painter,encoder,target,*pass);
}

bool ScenePlayback::record_sample(scene_motion::Sample sample, const Painter &painter,
                                  At1HalEncoder encoder, PoseTarget target, const Pass &pass) const {
    // A native pose may name a coverage paint, but has no ordered backdrop
    // binding to supply it. Preserve the recording refusal, not a partial pass.
    if (!encoder || !painter.supports_interpolation() || !accepts(current_->target_,target,pass) ||
        current_->needs_backdrop_) return false;
    std::span<const Painter::Clip> clips;
    if (current_->authored_) clips=current_->authored_->clips;
    return painter.encode_interpolated(encoder,pass,
        {.vertices=current_->buffer_,.previous=previous_->buffer_,.vertex_offset=current_->vertex_offset_,
         .previous_offset=previous_->vertex_offset_},
        static_cast<std::uint32_t>(current_->points_.size()),sample.alpha(),current_->draws_,clips);
}


} // namespace at1::wgpu_scene
