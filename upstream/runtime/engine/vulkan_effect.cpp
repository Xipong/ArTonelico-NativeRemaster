#include "at1/vulkan_effect.hpp"
#include "at1/effect_visual_state.hpp"
#include "at1/visual_content.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace at1::vulkan_scene {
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
// time. Numeric sprite channels are sampled separately from these resources.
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
    std::vector<EffectPlan::Batch> batches_;
    std::vector<ScenePass> passes_;
    ~Resources();
};

struct EffectRenderer::Storage {
    Storage(At1VkDevice device) : geometry(device) {}
    Painter painter;
    At1VkDevice device{};
    NearDepth depth{};
    std::unique_ptr<TextureResourceManager> textures;
    mutable SceneRenderer geometry;
    std::map<SpriteKey,ChannelHistory> visual_states;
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

const EffectRenderer::Resources *EffectRenderer::Recording::resources_at(std::int64_t time_ns) const noexcept {
    if(!events_)return source_.get();
    const auto after=std::upper_bound(events_->begin(),events_->end(),time_ns,
        [](auto time,const auto &event){return time<event.time_ns;});
    return after==events_->begin() ? nullptr : (after-1)->value.get();
}

bool EffectRenderer::Recording::scene_local_at(std::int64_t time) const noexcept {
    const auto *selected=resources_at(time);
    return !selected || selected->scene_local_;
}

bool EffectRenderer::Recording::same_scene_sample(std::int64_t time,const Recording &old,std::int64_t old_time) const noexcept {
    const auto *selected=resources_at(time);
    if(selected!=old.resources_at(old_time))return false;
    if(!selected)return true;
    if(!selected->scene_local_)return false;
    if(this==&old && time==old_time)return true;
    // The immutable plan includes the selected cel, materials and order.
    // Its channels are captured by each publication and may differ even
    // when both samples select the same resource activation.
    const auto &current=visual_channels_.at(selected),&previous=old.visual_channels_.at(selected);
    for(std::size_t i=0;i<current.size();++i)
        if(current[i]->evaluate(time)!=previous[i]->evaluate(old_time))return false;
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

At1VkBuffer EffectRenderer::upload_geometry(std::vector<Vertex> &vertices,std::uint64_t &offset) const {
    return storage_ ? storage_->geometry.upload(vertices,storage_->limits.maxBufferSize,offset) : nullptr;
}

std::shared_ptr<EffectRenderer::Resources> EffectRenderer::prepare_resources(const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig,std::vector<SpriteKey> &identities,
        const Resources *previous,bool retain_source) const {
    if (!storage_ || source.surfaces.empty() || !scene.color || !scene.depth ||
        !scene.width || !scene.height || !scene.depth_max) return {};
    auto &s=*storage_;
    if (source.surfaces.size()>TextureResourceManager::max_surfaces+1 || source.images.size()>TextureResourceManager::max_images ||
        source.passes.empty() || source.passes.size()>128) return {};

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
    identities.reserve(plan->sprites.size());
    for(const auto &sprite:plan->sprites)
        identities.push_back({sprite.owner,sprite.lifetime,sprite.author,sprite.part,sprite.incarnation});
    std::ranges::sort(identities);
    // An authored part offset identifies one state owner. Ambiguous source
    // identities cannot silently select another part's transform.
    if(std::adjacent_find(identities.begin(),identities.end())!=identities.end())return {};

    const auto chart=std::span(targets).first(source.surfaces.size());
    for (auto &batch:plan->batches) {
        auto &pass=batch.target;
        if (pass.scissor[2]) continue;
        // Snapshots already have bounded physical scissors. Resolve the
        // implicit full chart once before adopting the other owned targets.
        const auto target=std::ranges::find_if(chart,[&](const auto &candidate) {
            return candidate.color==pass.color && candidate.depth==pass.depth;
        });
        if (target==chart.end()) return {};
        pass.scissor={0,0,target->width,target->height};
    }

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
    for (const auto &batch:plan->batches) {
        content.add(batch.target.load);content.add(batch.target.clear);content.add(batch.target.scissor);
        for (const auto &draw:batch.draws) {
            content.add(draw.material);content.add(draw.backdrop);content.add(draw.paint);
            content.add(MaterialPipeline::packed_policy(draw.policy));
            content.add(draw.first);content.add(draw.count);content.add(draw.instances);content.add(draw.sprite_index);
        }
    }
    out->resource_content_key_=content.key();
    if(!s.geometry.prepare_instances(*plan,s.painter.materials()))return {};
    out->sprites_=std::move(plan->sprites);
    out->batches_=std::move(plan->batches);
    out->passes_.reserve(out->batches_.size());
    if(!plan->vertices.empty()) {
        out->vertices_=upload_geometry(plan->vertices,out->vertex_offset_);
        if(!out->vertices_)return {};
    }
    out->supports_paired_depth_=s.depth==NearDepth::large && scene.depth_max==0xffffffu;
    out->main_scene_load_only_=true;
    for (const auto &batch:out->batches_) {
        const auto &pass=batch.target;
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
            if (scene_depth) {
                out->writes_scene_depth_ |= d.policy.writes_depth(d.paint);
                out->supports_paired_depth_ &= d.paint==Paint::source_over;
            }
            at1VkDescriptorSetAddRef(d.material);
            if (d.backdrop) at1VkDescriptorSetAddRef(d.backdrop);
        }
        out->passes_.push_back({pass,batch.draws});
    }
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
    std::vector<SpriteKey> identities;
    auto out=prepare_resources(source,scene,opacity,trig,identities,nullptr,bool(lease) || timed);
    if(!out)return false;
    if(lease)out->authored_=std::move(lease);
    else if(timed)out->authored_=std::make_shared<const Group>(source);
    auto &s=*storage_;
    const bool reset=s.visual_epoch!=source.visual_epoch;
    bool reprojected=false;
    // Copy only channels modified by this draft. The immutable committed
    // histories are shared between the owner and all retained recordings.
    std::map<SpriteKey,ChannelHistory> changed;
    const auto find_live_channel=[&](const SpriteKey &key)->ChannelHistory {
        if(!reset && (!reprojected || key.owner!=source.owner)) {
            if(auto it=s.visual_states.find(key);it!=s.visual_states.end())return it->second;
        }
        return {};
    };
    const auto find_channel=[&](const SpriteKey &key)->ChannelHistory {
        if(auto it=changed.find(key);it!=changed.end())return it->second;
        return find_live_channel(key);
    };
    const auto edit_channel=[&](const SpriteKey &key)->EffectVisualState & {
        if(auto it=changed.find(key);it!=changed.end())
            return *std::const_pointer_cast<EffectVisualState>(it->second); // draft-only node
        const auto old=find_live_channel(key);
        auto state=old ? std::make_shared<EffectVisualState>(*old) : std::make_shared<EffectVisualState>();
        auto &draft=*state;
        changed.emplace(key,std::move(state));
        return draft;
    };
    const auto publish_channels=[&](const Group &group,const Resources &next,const Resources *previous,
                                    std::span<const SpriteKey> present) {
        if(previous)for(const auto &sprite:previous->sprites_) {
            const SpriteKey key{sprite.owner,sprite.lifetime,sprite.author,sprite.part,sprite.incarnation};
            if(std::binary_search(present.begin(),present.end(),key))continue;
            if(find_channel(key))edit_channel(key).retire(group.time_ns);
        }
        for(const auto &sprite:next.sprites_) {
            auto &state=edit_channel({sprite.owner,sprite.lifetime,sprite.author,sprite.part,sprite.incarnation});
            state.publish(sprite.state,group.visual_epoch,group.generation,group.time_ns);
        }
    };
    const Resources *previous{};
    const auto prior=reset ? s.resource_events.end() : s.resource_events.find(source.owner);
    EventHistory projected;
    if(prior!=s.resource_events.end() && prior->second->back().time_ns<=source.time_ns) {
        const auto &history=*prior->second;
        if(timed && !same_chart(history.back().value->scene_,scene)) {
            // Stage all selectable events before changing the publication. Each
            // prior Recording retains its original complete attachment and channel set.
            const auto oldest=source.time_ns-ps2::scene_source::visual_history_ns;
            auto begin=std::upper_bound(history.begin(),history.end(),oldest,
                [](auto stamp,const auto &event){return stamp<event.time_ns;});
            if(begin!=history.begin())--begin;
            std::vector<std::vector<SpriteKey>> owners;
            for(auto it=begin;it!=history.end() && it->time_ns<source.time_ns;++it) {
                const auto &old=*it->value;
                auto plan=prepare_resources(*old.authored_,scene,old.opacity_,{},owners.emplace_back(),&old,true);
                if(!plan)return false;
                plan->authored_=old.authored_;
                projected.push_back({it->time_ns,std::move(plan)});
            }
            // Sprite keys contain chart-specific coefficients as well. Rebuild
            // their exact births, local transforms and retirements from the same events.
            reprojected=true;
            for(std::size_t i=0;i<projected.size();++i) {
                const auto &plan=*projected[i].value;
                publish_channels(*plan.authored_,plan,i ? projected[i-1].value.get() : nullptr,owners[i]);
            }
        }
        const auto &selected=reprojected ? projected : history;
        if(!selected.empty())previous=selected.back().value.get();
    }
    publish_channels(source,*out,previous,identities);
    auto recording=std::unique_ptr<Recording>(new Recording);
    recording->source_=out;
    recording->source_owner_=source.generation ? source.owner : 0;
    recording->source_lifetime_=source.generation;
    decltype(s.resource_events) staged_events;
    if(timed) {
        auto events=std::make_shared<EventHistory>();
        if(reprojected) *events=std::move(projected);
        else if(prior!=s.resource_events.end() && prior->second->back().time_ns<=source.time_ns) {
            const auto &history=*prior->second;
            auto keep=std::upper_bound(history.begin(),history.end(),source.time_ns-ps2::scene_source::visual_history_ns,
                [](auto value,const auto &event){return value<event.time_ns;});
            if(keep!=history.begin())--keep;
            const auto end=history.back().time_ns==source.time_ns ? history.end()-1 : history.end();
            events->reserve(std::size_t(end-keep)+1);
            events->insert(events->end(),keep,end);
        }
        events->push_back({source.time_ns,out});
        if(prior==s.resource_events.end())staged_events.emplace(source.owner,events);
        recording->events_=std::move(events);
    }
    const auto admitted_events=recording->events_;
    recording->supports_paired_depth_=out->supports_paired_depth_;
    recording->main_scene_load_only_=out->main_scene_load_only_;
    const auto retain_channels=[&](const Resources &resource,std::int64_t time_ns) {
        recording->writes_scene_depth_|=resource.writes_scene_depth_;
        recording->supports_paired_depth_&=resource.supports_paired_depth_;
        recording->main_scene_load_only_&=resource.main_scene_load_only_;
        auto &channels=recording->visual_channels_[&resource];channels.reserve(resource.sprites_.size());
        for(const auto &sprite:resource.sprites_) {
            const SpriteKey key{sprite.owner,sprite.lifetime,sprite.author,sprite.part,sprite.incarnation};
            auto [channel,added]=recording->visual_states_.try_emplace(key);
            if(added) {
                channel->second=find_channel(key);
                if(!channel->second) {
                    // A retired sprite has no future numeric key. Its last
                    // authored values remain valid until the roster removes it.
                    auto fallback=std::make_shared<EffectVisualState>();
                    fallback->publish(sprite.state,source.visual_epoch,source.generation,time_ns);
                    channel->second=std::move(fallback);
                }
            }
            channels.push_back(channel->second.get());
        }
    };
    if(!admitted_events)retain_channels(*out,source.time_ns);
    else for(const auto &event:*admitted_events)retain_channels(*event.value,event.time_ns);
    // The control block and all draft nodes exist before the tape is asked
    // to commit. After it accepts, moves/merges below allocate nothing.
    if(take && !take(context,std::shared_ptr<const Recording>(std::move(recording))))return false;
    if(reset) {
        s.visual_states.clear();s.resource_events.clear();s.visual_epoch=source.visual_epoch;
        s.oldest_publication_ns=INT64_MAX;
    } else if(reprojected) {
        auto first=s.visual_states.lower_bound(SpriteKey{source.owner});
        auto last=first;
        while(last!=s.visual_states.end() && last->first.owner==source.owner)++last;
        s.visual_states.erase(first,last);
    }
    for(auto it=changed.begin();it!=changed.end();) {
        if(auto live=s.visual_states.find(it->first);live!=s.visual_states.end()) {
            live->second=std::move(it->second);
            it=changed.erase(it);
        } else ++it;
    }
    s.visual_states.merge(changed);
    if(timed) {
        if(!reset && prior!=s.resource_events.end())prior->second=admitted_events;
        else s.resource_events.merge(staged_events);
    }
    // Mutable publication caches are bounded by the same formal time window;
    // already queued recordings own their resources and numeric keys.
    if(source.time_ns>=0) {
        const auto oldest=source.time_ns-ps2::scene_source::visual_history_ns;
        // Updates can move the oldest owner's timestamp forward. Keep a
        // conservative lower bound until any owner could actually expire.
        s.oldest_publication_ns=std::min(s.oldest_publication_ns,source.time_ns);
        if(s.oldest_publication_ns<oldest) {
            s.oldest_publication_ns=INT64_MAX;
            const auto expired=[&](std::int64_t stamp) {
                if(stamp<0)return false;
                if(stamp<oldest)return true;
                s.oldest_publication_ns=std::min(s.oldest_publication_ns,stamp);
                return false;
            };
            std::erase_if(s.visual_states,[&](const auto &entry) {return expired(entry.second->current_ns);});
            std::erase_if(s.resource_events,[&](const auto &entry) {
                return expired(entry.second->back().time_ns);
            });
        }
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
    const auto selected=recording.resources_at(game_time_ns);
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
            std::vector<SpriteKey> identities;
            auto prepared=prepare_resources(*resource.authored_,output,resource.opacity_,{},identities,selected,false);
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
    // Discrete resource/roster events choose their authored plan. Continuous
    // sprite channels independently choose the numeric segment for this time.
    auto &prepared=recording.sampled_sprites_;
    if (recording.sampled_time_ns_!=game_time_ns || recording.sampled_resources_!=selected) {
        recording.sampled_time_ns_=-1;
        prepared.clear();
        const auto channels=recording.visual_channels_.find(selected);
        if(channels==recording.visual_channels_.end() || channels->second.size()!=resource.sprites_.size())
            return reject("Sampled effect resource has an incomplete sprite-channel roster");
        auto upload=owner->geometry.sprite_batch(owner->painter.materials());
        VisualContent content;content.add(resource.resource_content_key_);
        for (std::size_t i=0;i<resource.sprites_.size();++i) {
            const auto &sprite=resource.sprites_[i];
            const auto state=channels->second[i]->evaluate(game_time_ns);
            content.add(state);
            if (state==sprite.state) continue;
            auto sampled=sprite;
            sampled.state=state;sampled.authored_clip=false;sampled.state.clip={};
            if(prepared.empty())prepared.resize(resource.sprites_.size());
            prepared[i]=upload.prepare(sampled,true);
            if(!prepared[i])return reject("Cannot upload sampled sprite parameters");
        }
        recording.sampled_content_key_=content.key();
        recording.sampled_time_ns_=game_time_ns;
        recording.sampled_resources_=selected;
    }
    const std::span<const std::shared_ptr<const SpriteParameters>> sprites=prepared;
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
