#include "at1/vulkan_effect.hpp"
#include "at1/effect_visual_state.hpp"
#include "at1/visual_content.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>

namespace at1::vulkan_scene {
namespace {
constexpr unsigned triangles[]{0,1,2,1,3,2};

bool valid_tint_depth(const PlaneTransform &plane, std::array<float,4> tint) noexcept {
    return plane.depth>=0 && plane.depth<=1 && tint[3]<=1 &&
        std::ranges::all_of(tint,[](float v){ return v>=0 && v<=4; });
}

Vertex project(const PlaneTransform &plane, std::array<float,4> tint,
               float x, float y, float u, float v) noexcept {
    return {plane.x+x*plane.xx+y*plane.yx,plane.y+x*plane.xy+y*plane.yy,
        plane.depth,u,v,tint[0],tint[1],tint[2],tint[3]};
}

bool finite_atlas(const Vertex &v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && v.u>=0 && v.u<=1 && v.v>=0 && v.v<=1;
}

} // namespace

bool project_wave(std::span<const effect_wave::Strip> source, const PlaneTransform &plane,
                  std::array<float,4> tint, std::span<Vertex> output) noexcept {
    if (source.empty() || source.size() > 4096 || output.size() != source.size()*6 ||
        !valid_tint_depth(plane,tint)) return false;
    const auto corners = [&](const effect_wave::Strip &r) {
        return std::array{project(plane,tint,r.x0,r.y0,r.u0,r.v0),project(plane,tint,r.x1,r.y0,r.u1,r.v0),
                          project(plane,tint,r.x0,r.y1,r.u0,r.v1),project(plane,tint,r.x1,r.y1,r.u1,r.v1)};
    };
    for (const auto &band:source) {
        if (!(band.x0 < band.x1 && band.y0 < band.y1) ||
            !std::ranges::all_of(corners(band),finite_atlas)) return false;
    }
    std::size_t offset=0;
    for (const auto &band:source) {
        const auto v=corners(band);
        for (unsigned vertex:triangles) output[offset++]=v[vertex];
    }
    return true;
}

bool project_hse_quad(const hse_geometry::Quad &quad, const PlaneTransform &plane,
                      std::array<float,4> tint, std::span<Vertex,6> output) noexcept {
    if (!valid_tint_depth(plane,tint)) return false;
    constexpr auto units=16.f;
    constexpr auto u_scale=1.f/(units*hse_source::IndexedImage::width);
    constexpr auto v_scale=1.f/(units*hse_source::IndexedImage::height);
    auto corners=std::array<Vertex,4>{};
    for (unsigned i=0;i<corners.size();++i) {
        const auto &v=quad.vertices[i];
        corners[i]=project(plane,tint,v.x16/units,v.y16/units,v.u16*u_scale,v.v16*v_scale);
        if (!finite_atlas(corners[i])) return false;
    }
    for (unsigned i=0;i<output.size();++i) output[i]=corners[triangles[i]];
    return true;
}

namespace {
using namespace effect_author;
using Rect = std::array<std::uint32_t,4>;

bool same_chart(const EffectTarget &left,const EffectTarget &right) noexcept {
    return left.width==right.width && left.height==right.height &&
        left.depth_max==right.depth_max && left.x_scale==right.x_scale;
}
} // namespace

// Immutable resources of one authored effect update. The owner retains its
// activation keys so material/cel/part changes are not visible ahead of game
// time. A sprite can move only between adjacent rosters on one timeline.
// Preserve the index of its endpoint, never a second history of its values.
struct EffectRenderer::Resources {
    std::weak_ptr<const void> owner_;
    std::shared_ptr<const Group> authored_;
    hse_source::Opacity opacity_{};
    At1VkBuffer vertices_{};
    std::uint64_t vertex_offset_{},resource_content_key_{};
    std::uint32_t vertex_count_{};
    bool writes_scene_depth_{},supports_paired_depth_{},main_scene_load_only_{},scene_local_{};
    bool scene_live_color_{};
    EffectTarget scene_{};
    At1VkDescriptorSet scene_sample_{};
    std::vector<EffectPlan::Sprite> sprites_;
    std::vector<ScenePass> passes_;
    std::vector<unsigned> from_previous_;
    std::int64_t time() const noexcept { return authored_->time_ns; }
    static auto identity(const EffectPlan::Sprite &sprite) noexcept {
        return std::tie(sprite.owner,sprite.lifetime,sprite.author,sprite.part,sprite.incarnation);
    }
    void link(const Resources &left,std::span<const unsigned> order) {
        if (authored_->generation!=left.authored_->generation || sprites_.empty()) return;
        const auto key=[&](unsigned i){return identity(sprites_[i]);};
        from_previous_.reserve(left.sprites_.size());
        for (const auto &sprite:left.sprites_) {
            const auto part=identity(sprite);
            const auto found=std::ranges::lower_bound(order,part,{},key);
            from_previous_.push_back(found!=order.end() && key(*found)==part ? *found : UINT32_MAX);
        }
    }
    ~Resources();
};

struct EffectRenderer::Storage {
    Storage(At1VkDevice device) : geometry(device) {}
    Painter painter;
    At1VkDevice device{};
    NearDepth depth{};
    std::unique_ptr<TextureResourceManager> textures;
    mutable SceneRenderer geometry;
    std::map<std::uint64_t,std::shared_ptr<const EventHistory>> resource_events;
    std::uint64_t visual_epoch{};
    std::int64_t oldest_publication_ns=INT64_MAX;
    mutable At1VkTexture sampled_scene{};
    mutable At1VkDescriptorSet sampled_material{};
    ~Storage() {
        if(sampled_material)at1VkDescriptorSetRelease(sampled_material);
        if(sampled_scene)at1VkTextureRelease(sampled_scene);
    }
    At1VkLimits limits=AT1_VK_LIMITS_INIT;

    bool own_images(std::span<const Image> images, hse_source::Opacity opacity,
                    std::span<EffectImage> bindings, std::span<std::shared_ptr<ImageMaterial>> owned) {
        if (bindings.size() < images.size() || !textures->acquire(images, opacity, owned)) return false;
        for (std::size_t i = 0; i < images.size(); ++i)
            bindings[i] = {images[i].ordinal, owned[i]->group()};
        return true;
    }

};

EffectRenderer::EffectRenderer()=default;
EffectRenderer::~EffectRenderer()=default;

EffectRenderer::Recording::~Recording()=default;

std::shared_ptr<const Group> EffectRenderer::Recording::authored_group() const noexcept {
    return source_->authored_;
}

EffectRenderer::Recording::Sample EffectRenderer::Recording::sample(std::int64_t time_ns) const noexcept {
    if (!events_) return {source_.get()};
    const auto right=std::ranges::upper_bound(*events_,time_ns,{},&Resources::time);
    if (right==events_->begin()) return {};
    const auto *left=(right-1)->get();
    if (right==events_->end() || left->time()==time_ns || (*right)->from_previous_.empty()) return {left};
    return {left,right->get(),double(time_ns-left->time())/double((*right)->time()-left->time())};
}

SpriteState EffectRenderer::Recording::Sample::sprite(std::size_t index) const noexcept {
    const auto &state=left->sprites_[index].state;
    if (!right) return state;
    const auto next=right->from_previous_[index];
    if (next==UINT32_MAX) return state;
    return effect_visual_detail::sample_sprite(state,right->sprites_[next].state,phase).value_or(state);
}

bool EffectRenderer::Recording::scene_local_at(std::int64_t time) const noexcept {
    const auto *selected=sample(time).left;
    return !selected || selected->scene_local_;
}

bool EffectRenderer::Recording::same_scene_sample(std::int64_t time,const Recording &old,std::int64_t old_time) const noexcept {
    const auto current=sample(time),previous=old.sample(old_time);
    if (current.left!=previous.left) return false;
    if (!current.left) return true;
    if (!current.left->scene_local_) return false;
    if (current.right==previous.right && current.phase==previous.phase) return true;
    for (std::size_t i=0;i<current.left->sprites_.size();++i)
        if (current.sprite(i)!=previous.sprite(i)) return false;
    return true;
}

EffectRenderer::Resources::~Resources() {
    for (const auto &p:passes_) {
        for (const auto &d:p.draws) {
            at1VkDescriptorSetRelease(d.material);
            if (d.backdrop) at1VkDescriptorSetRelease(d.backdrop);
        }
        if (p.target.snapshot_source) at1VkTextureRelease(p.target.snapshot_source);
        if (p.target.depth) at1VkTextureRelease(p.target.depth);
        at1VkTextureRelease(p.target.color);
    }
    if (vertices_) at1VkBufferRelease(vertices_);
}

bool EffectRenderer::init(At1VkDevice device,NearDepth depth) {
    if (!device) return false;
    if (storage_ && storage_->device==device && storage_->depth==depth) return true;
    auto next=std::make_shared<Storage>(device);
    if (at1VkDeviceGetLimits(device,&next->limits)!=At1VkStatus_Success) return false;
    if (!next->painter.init(device,depth,true)) return false;
    next->textures=std::make_unique<TextureResourceManager>(next->painter.materials(),device);
    if (!next->textures->ready()) return false;
    next->device=device;
    next->depth=depth;
    storage_=std::move(next);
    return true;
}

void EffectRenderer::reset() { storage_.reset(); }

std::shared_ptr<EffectRenderer::Resources> EffectRenderer::prepare_resources(const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig,std::vector<unsigned> &order,
        const Resources *previous,bool retain_source) const {
    if (!storage_ || source.surfaces.empty() || !scene.color || !scene.depth ||
        !scene.width || !scene.height || !scene.depth_max) return {};
    auto &s=*storage_;
    if (source.surfaces.size()>TextureResourceManager::max_surfaces+1 || source.images.size()>TextureResourceManager::max_images ||
        !source.valid_pass_count()) return {};

    const auto &base=source.surfaces.front().clip;
    if (!base.width || !base.height) return {};
    const auto extent=[](unsigned size,unsigned phys,unsigned logical) {
        return (std::uint64_t(size)*phys+logical-1)/logical;
    };
    // Scene geometry chooses physical extents. The texture owner validates
    // allocation limits, accounts for the full working set and reuses targets.
    std::array<TextureExtent,TextureResourceManager::max_surfaces> sizes{};
    if (scene.width>s.limits.maxTextureDimension2D || scene.height>s.limits.maxTextureDimension2D ||
        !(scene.x_scale>0.f && scene.x_scale<=1.f)) return {};
    for (unsigned i=1;i<source.surfaces.size();++i) {
        const auto &clip=source.surfaces[i].clip;
        const auto w=extent(clip.width,scene.width,base.width),h=extent(clip.height,scene.height,base.height);
        if (!w || !h || w>UINT32_MAX || h>UINT32_MAX) return {};
        sizes[i-1]={static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h)};
    }
    const auto surface_sizes=std::span(sizes).first(source.surfaces.size()-1);
    std::array<bool,TextureResourceManager::max_surfaces+1> coverage{}, local_color{};
    local_color.fill(s.painter.materials().supports_local_color());
    // Private surfaces keep the usage chosen by their owner for their whole
    // lifetime. A recording that can rebind the scene keeps its source to
    // realize the same plan on an alternate output without input attachments.
    local_color[0] &= retain_source && (at1VkTextureGetUsage(scene.color)&At1VkTextureUsage_InputAttachment);
    for (const auto &pass:source.passes) {
        const auto *draw=std::get_if<SurfaceDraw>(&pass);
        if (!draw || !draw->material.uses_surface_coverage()) continue;
        if (draw->target>=source.surfaces.size()) return {};
        coverage[draw->target]=true;
        if (local_color[draw->target]) local_color[draw->target]=SceneRenderer::rectangular_coverage(*draw);
    }
    std::array<TextureExtent,TextureResourceManager::max_surfaces+1> snapshot_extents{};
    for (std::size_t i=0;i<source.surfaces.size();++i)
        if (coverage[i] && !local_color[i]) snapshot_extents[i]=i ? sizes[i-1] : TextureExtent{scene.width,scene.height};
    const auto snapshot_sizes=std::span(snapshot_extents).first(source.surfaces.size());
    if (!s.textures->accepts_surfaces(surface_sizes,snapshot_sizes)) return {};
    std::array<EffectImage,64> materials;
    std::array<std::shared_ptr<ImageMaterial>,64> owned;
    if (!s.own_images(source.images,opacity,materials,owned)) return {};
    if (!s.textures->prepare_surfaces(surface_sizes,snapshot_sizes)) return {};
    std::array<EffectTarget,TextureResourceManager::max_surfaces+1> targets;
    targets[0]=scene;
    for (unsigned i=1;i<source.surfaces.size();++i) {
        const auto &surface=*s.textures->surface(i-1);
        targets[i]={surface.color,surface.depth,surface.sampled,surface.extent.width,
                    surface.extent.height,scene.depth_max};
    }

    std::array<EffectSnapshot,TextureResourceManager::max_surfaces+1> snapshots{};
    struct Bindings {
        std::array<At1VkDescriptorSet,TextureResourceManager::max_surfaces+1> source{};
        ~Bindings() { for (const auto group:source) if (group) at1VkDescriptorSetRelease(group); }
    } bindings;
    for (std::size_t i=0;i<snapshot_sizes.size();++i) {
        if (!coverage[i]) continue;
        if (local_color[i]) {
            snapshots[i].local_color=true;
            continue;
        }
        const auto *snapshot=s.textures->snapshot(i);
        if (!snapshot) return {};
        // Only the display can be rebound to a sampled-only external image at replay.
        if (i==0) {
            bindings.source[0]=s.painter.create_material(s.device,scene.color,false);
            if (!bindings.source[0]) return {};
        }
        snapshots[i]={snapshot->color,snapshot->depth,snapshot->sampled,bindings.source[i]};
    }
    std::optional<std::span<const EffectPlan::Sprite>> baked;
    if(previous)baked.emplace(previous->sprites_);
    auto plan=SceneRenderer::compile(source,std::span(targets).first(source.surfaces.size()),
        std::span(materials).first(source.images.size()),trig,std::span(snapshots).first(source.surfaces.size()),baked);
    if (!plan) return {};
    // The duplicate check also builds the correspondence for the preceding
    // roster. Sort indices only, leaving the authored order intact.
    order.resize(plan->sprites.size());
    std::iota(order.begin(),order.end(),0u);
    const auto key=[&](unsigned i){return Resources::identity(plan->sprites[i]);};
    std::ranges::sort(order,{},key);
    if (std::ranges::adjacent_find(order,{},key)!=order.end()) return {};

    auto out=std::make_shared<Resources>();
    out->owner_=storage_;
    out->opacity_=opacity;
    out->scene_=scene;
    // With just the scene target and immutable image materials, replay has
    // no private render targets or backdrop snapshots to update.
    out->scene_local_=source.surfaces.size()==1;
    out->vertex_count_=static_cast<std::uint32_t>(plan->vertices.size());
    VisualContent content;
    content.bytes(std::as_bytes(std::span(plan->vertices)));
    for (const auto &image:source.images) {content.add(image.ordinal);content.add(image.generation);}
    if(!s.geometry.prepare_instances(*plan,s.painter.materials()))return {};
    out->sprites_=std::move(plan->sprites);
    if(!plan->vertices.empty()) {
        out->vertices_=s.geometry.upload(plan->vertices,s.limits.maxBufferSize,out->vertex_offset_);
        if(!out->vertices_)return {};
    }
    out->supports_paired_depth_=s.depth==NearDepth::large && scene.depth_max==0xffffffu;
    out->main_scene_load_only_=true;
    out->passes_=std::move(plan->batches);
    for (const auto &batch:out->passes_) {
        const auto &pass=batch.target;
        content.add(pass.load);content.add(pass.clear);content.add(pass.scissor);
        const bool scene_depth=pass.depth==scene.depth;
        out->scene_live_color_ |= pass.color==scene.color && pass.local_color;
        if (pass.snapshot_source==scene.color) out->scene_sample_=bindings.source[0];
        out->main_scene_load_only_ &= scene_depth && pass.color==scene.color &&
            pass.load==At1VkLoadOp_Load;
        if(scene_depth && batch.target.load==At1VkLoadOp_Clear) out->writes_scene_depth_=true;
        if (pass.snapshot_source) at1VkTextureAddRef(pass.snapshot_source);
        at1VkTextureAddRef(batch.target.color);
        if (pass.depth) at1VkTextureAddRef(pass.depth);
        for (const auto &d:batch.draws) {
            content.add(d.material);content.add(d.backdrop);content.add(d.paint);
            content.add(MaterialPipeline::packed_policy(d.policy));
            content.add(d.first);content.add(d.count);content.add(d.instances);content.add(d.sprite_index);
            if (scene_depth) {
                out->writes_scene_depth_ |= d.policy.writes_depth(d.paint);
                out->supports_paired_depth_ &= d.paint==Paint::source_over;
            }
            at1VkDescriptorSetAddRef(d.material);
            if (d.backdrop) at1VkDescriptorSetAddRef(d.backdrop);
        }
    }
    out->resource_content_key_=content.key();
    if (!s.painter.valid_passes({.vertices=out->vertices_,.vertex_offset=out->vertex_offset_},
                               out->vertex_count_,out->passes_)) return {};
    return out;
}

std::unique_ptr<EffectRenderer::Recording> EffectRenderer::prepare(const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig) {
    std::unique_ptr<Recording> recording;
    prepare_impl(source,scene,opacity,trig,{},recording);
    return recording;
}

std::unique_ptr<EffectRenderer::Recording> EffectRenderer::prepare_owned(std::shared_ptr<const Group> source,
        EffectTarget scene,hse_source::Opacity opacity,hse_geometry::Trig trig) {
    if(!source)return {};
    const auto &value=*source;
    std::unique_ptr<Recording> recording;
    prepare_impl(value,scene,opacity,trig,std::move(source),recording);
    return recording;
}

bool EffectRenderer::admit_owned(std::shared_ptr<const Group> source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig,TakeRecording take,void *context) {
    if(!source || !take)return false;
    const auto &value=*source;
    std::unique_ptr<Recording> unused;
    return prepare_impl(value,scene,opacity,trig,std::move(source),unused,take,context);
}

bool EffectRenderer::prepare_impl(const Group &source,EffectTarget scene,hse_source::Opacity opacity,
        hse_geometry::Trig trig,std::shared_ptr<const Group> lease,std::unique_ptr<Recording> &result,
        TakeRecording take,void *context) {
    const bool timed=source.owner && source.generation && source.visual_epoch && source.time_ns>=0;
    std::vector<unsigned> order;
    auto out=prepare_resources(source,scene,opacity,trig,order,nullptr,bool(lease) || timed);
    if(!out)return false;
    if(lease)out->authored_=std::move(lease);
    else if(timed)out->authored_=std::make_shared<const Group>(source);
    auto recording=std::unique_ptr<Recording>(new Recording);
    recording->source_=out;
    recording->supports_paired_depth_=out->supports_paired_depth_;
    recording->main_scene_load_only_=out->main_scene_load_only_;
    // A one-shot draw owns only its immutable plan. It must not reset the
    // scene epoch, replace a live owner's channels or age out other effects.
    if(!timed) {
        recording->writes_scene_depth_=out->writes_scene_depth_;
        if(take)return take(context,std::shared_ptr<const Recording>(std::move(recording)));
        result=std::move(recording);
        return true;
    }
    recording->source_owner_=source.owner;
    recording->source_lifetime_=source.generation;
    auto &s=*storage_;
    const bool reset=s.visual_epoch!=source.visual_epoch;
    const auto prior=reset ? s.resource_events.end() : s.resource_events.find(source.owner);
    const auto oldest=source.time_ns-ps2::scene_source::visual_history_ns;
    auto events=std::make_shared<EventHistory>();
    const auto append=[&](const std::shared_ptr<Resources> &next,std::span<const unsigned> indices) {
        if (!events->empty()) next->link(*events->back(),indices);
        events->push_back(next);
    };
    if (prior!=s.resource_events.end() && prior->second->back()->time()<=source.time_ns) {
        const auto &history=*prior->second;
        auto keep=std::ranges::upper_bound(history,oldest,{},&Resources::time);
        if (keep!=history.begin()) --keep;
        // A second publication at the same time replaces the endpoint.
        // Old recordings keep their original, immutable pair.
        const auto end=history.back()->time()==source.time_ns ? history.end()-1 : history.end();
        events->reserve(std::size_t(end-keep)+1);
        if (same_chart(history.back()->scene_,scene)) {
            events->insert(events->end(),keep,end);
        } else {
            std::vector<unsigned> slots;
            for (auto it=keep;it!=end;++it) {
                const auto &old=**it;
                auto plan=prepare_resources(*old.authored_,scene,old.opacity_,{},slots,&old,true);
                if (!plan) return false;
                plan->authored_=old.authored_;
                append(plan,slots);
            }
        }
    }
    append(out,order);
    recording->events_=events;
    for (const auto &resource:*events) {
        recording->writes_scene_depth_|=resource->writes_scene_depth_;
        recording->supports_paired_depth_&=resource->supports_paired_depth_;
        recording->main_scene_load_only_&=resource->main_scene_load_only_;
    }
    decltype(s.resource_events) staged_events;
    if (prior==s.resource_events.end()) staged_events.emplace(source.owner,events);
    // The control block and all draft nodes exist before the tape is asked
    // to commit. After it accepts, moves/merges below allocate nothing.
    if(take && !take(context,std::shared_ptr<const Recording>(std::move(recording))))return false;
    if(reset) {
        s.resource_events.clear();
        s.visual_epoch=source.visual_epoch;
        s.oldest_publication_ns=INT64_MAX;
    }
    if(!reset && prior!=s.resource_events.end())prior->second=std::move(events);
    else s.resource_events.merge(staged_events);
    // Mutable publication caches are bounded by the same formal time window;
    // already queued recordings own their resources and numeric keys.
    // Updates can move the oldest owner's timestamp forward. Keep a
    // conservative lower bound until any owner could actually expire.
    s.oldest_publication_ns=std::min(s.oldest_publication_ns,source.time_ns);
    if(s.oldest_publication_ns<oldest) {
        s.oldest_publication_ns=INT64_MAX;
        std::erase_if(s.resource_events,[&](const auto &entry) {
            const auto stamp=entry.second->back()->time();
            if (stamp<oldest) return true;
            s.oldest_publication_ns=std::min(s.oldest_publication_ns,stamp);
            return false;
        });
    }
    result=std::move(recording);
    return true;
}

bool EffectRenderer::record(At1VkEncoder encoder,const Recording &recording,At1VkTexture exact_depth,
                            At1VkRenderPass scene_pass) const {
    const auto &resource=*recording.source_;
    if (!storage_ || !encoder || resource.owner_.lock().get()!=storage_.get() ||
        (exact_depth && !resource.supports_paired_depth_) ||
        (scene_pass && (!exact_depth || !resource.supports_paired_depth_ || !resource.main_scene_load_only_))) return false;
    const Painter::RecordingView view{
        {.vertices=resource.vertices_,.vertex_offset=resource.vertex_offset_},
        resource.vertex_count_,resource.passes_};
    return storage_->painter.encode_recordings(encoder,std::span(&view,1),resource.scene_.depth,exact_depth,scene_pass);
}

bool EffectRenderer::record_at(At1VkEncoder encoder,const Recording &recording,std::int64_t game_time_ns,
                                EffectTarget output,At1VkTexture exact_depth,At1VkRenderPass scene_pass,const char **failure) const {
    const auto reject=[failure](const char *invariant) {
        if(failure)*failure=invariant;
        return false;
    };
    if(failure)*failure=nullptr;
    if(!encoder)return reject("Sampled effect has no command encoder");
    if(game_time_ns<0)return reject("Sampled effect has negative game time");
    const auto sample=recording.sample(game_time_ns);
    const auto *selected=sample.left;
    if(!selected) {
        // This effect has not been born at the sampled game time.
        VisualContent content;content.add(recording.source_owner_);content.add(false);
        recording.sampled_content_key_=content.key();
        recording.sampled_resources_=nullptr;
        recording.sampled_time_ns_=game_time_ns;
        return true;
    }
    const auto &resource=*selected;
    if(exact_depth && !resource.supports_paired_depth_)
        return reject("Sampled effect material cannot write paired exact depth");
    if(scene_pass && (!exact_depth || !resource.main_scene_load_only_))
        return reject("Sampled effect cannot join an open scene pass with these attachments or load operations");
    const auto owner=std::static_pointer_cast<const Storage>(resource.owner_.lock());
    if(!owner)return reject("Sampled effect device owner retired before recording");
    if(!output.color || !output.depth)return reject("Sampled effect has no output color or depth attachment");
    if(!same_chart(output,resource.scene_))return reject("Sampled effect chart differs from its publication");
    const auto output_usage=at1VkTextureGetUsage(output.color);
    const Resources *paint=&resource;
    if (resource.scene_live_color_ && !(output_usage&At1VkTextureUsage_InputAttachment)) {
        // Recreate the same group for a caller-owned output that requires a
        // snapshot. Use the already baked HSE coefficients and preserve every
        // sprite channel index; publication and visual time stay with resource.
        auto &fallback=recording.snapshot_fallback_;
        if (recording.snapshot_fallback_source_!=selected || !fallback ||
            fallback->scene_.color!=output.color || fallback->scene_.depth!=output.depth) {
            if (!resource.authored_ || owner.get()!=storage_.get())
                return reject("Sampled effect has no owner for a destination snapshot");
            std::vector<unsigned> order;
            auto prepared=prepare_resources(*resource.authored_,output,resource.opacity_,{},order,selected,false);
            if (!prepared || prepared->sprites_!=resource.sprites_)
                return reject("Cannot prepare an equivalent effect for the substituted color target");
            fallback=std::move(prepared);
            recording.snapshot_fallback_source_=selected;
        }
        paint=fallback.get();
    }
    At1VkDescriptorSet scene_material{};
    if(paint->scene_sample_ && output.color!=paint->scene_.color && !(output_usage&At1VkTextureUsage_CopySrc)) {
        if(owner->sampled_scene!=output.color) {
            const auto material=owner->painter.create_material(owner->device,output.color,false);
            if(!material)return reject("Cannot bind the sampled effect backdrop to its output color");
            if(owner->sampled_material)at1VkDescriptorSetRelease(owner->sampled_material);
            if(owner->sampled_scene)at1VkTextureRelease(owner->sampled_scene);
            owner->sampled_material=material;owner->sampled_scene=output.color;at1VkTextureAddRef(output.color);
        }
        scene_material=owner->sampled_material;
    }
    // The selected roster supplies draw order, material, and UVs until the
    // next event. Only parts present at both endpoints can move.
    auto &prepared=recording.sampled_sprites_;
    if (recording.sampled_resources_!=selected || (recording.events_ && recording.sampled_time_ns_!=game_time_ns)) {
        recording.sampled_time_ns_=-1;
        prepared.clear();
        auto upload=owner->geometry.sprite_batch(owner->painter.materials());
        VisualContent content;content.add(resource.resource_content_key_);
        for (std::size_t i=0;i<resource.sprites_.size();++i) {
            const auto &sprite=resource.sprites_[i];
            if(!sample.right) {
                content.add(sprite.state);
                continue;
            }
            const auto state=sample.sprite(i);
            content.add(state);
            if (state==sprite.state) continue;
            auto sampled=sprite;
            sampled.state=state;
            // Tint, band phase and local animation do not change the
            // camera. Recompose only when a sampled matrix really moved.
            sampled.authored_clip=sprite.authored_clip && state.model==sprite.state.model &&
                state.view==sprite.state.view && state.projection==sprite.state.projection;
            if(!sampled.authored_clip)sampled.state.clip={};
            if(prepared.empty())prepared.resize(resource.sprites_.size());
            prepared[i]=upload.prepare(sampled,true);
            if(!prepared[i])return reject("Cannot upload sampled sprite parameters");
        }
        recording.sampled_content_key_=content.key();
        recording.sampled_time_ns_=game_time_ns;
        recording.sampled_resources_=selected;
    }
    const std::span<const SpriteParameters> sprites=prepared;
    const Painter::DrawSubstitutions substitutions{scene_material ? paint->scene_sample_ : nullptr,scene_material,sprites};
    const Painter::RecordingView view{
        {.vertices=paint->vertices_,.vertex_offset=paint->vertex_offset_},paint->vertex_count_,paint->passes_,
        paint->scene_.color,paint->scene_.depth,output.color,output.depth,
        scene_material || !sprites.empty() ? &substitutions : nullptr};
    if(!owner->painter.encode_recordings(encoder,std::span(&view,1),output.depth,exact_depth,scene_pass))
        return reject("Cannot encode sampled effect passes with their verified draw bindings");
    return true;
}

bool EffectRenderer::record_batch(At1VkEncoder encoder,std::span<const Recording *const> ordered,
                                  At1VkTexture exact_depth,At1VkRenderPass scene_pass) const {
    if (!storage_ || !encoder || ordered.empty() || ordered.size()>max_recordings) return false;
    std::array<Painter::RecordingView,max_recordings> views;
    const auto scene_depth=ordered.front() ? ordered.front()->source_->scene_.depth : nullptr;
    const auto scene_color=ordered.front() ? ordered.front()->source_->scene_.color : nullptr;
    for (std::size_t i=0;i<ordered.size();++i) {
        const auto *r=ordered[i];
        if(!r)return false;
        const auto &resource=*r->source_;
        if (resource.owner_.lock().get()!=storage_.get() ||
            (exact_depth && (resource.scene_.depth!=scene_depth || !resource.supports_paired_depth_)) ||
            (scene_pass && (!exact_depth || resource.scene_.color!=scene_color ||
                           !resource.supports_paired_depth_ || !resource.main_scene_load_only_))) return false;
        views[i]={{.vertices=resource.vertices_,.vertex_offset=resource.vertex_offset_},resource.vertex_count_,resource.passes_};
    }
    return storage_->painter.encode_recordings(encoder,std::span(views).first(ordered.size()),scene_depth,exact_depth,scene_pass);
}

bool EffectRenderer::record(At1VkEncoder encoder,const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig) {
    if (!encoder) return false;
    const auto recording=prepare(source,scene,opacity,trig);
    return recording && record(encoder,*recording);
}
} // namespace at1::vulkan_scene
