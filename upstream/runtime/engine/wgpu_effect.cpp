#include "at1/wgpu_effect.hpp"
#include "at1/effect_visual_state.hpp"
#include "at1/visual_content.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace at1::wgpu_scene {
namespace {
using namespace effect_author;
using Rect = std::array<std::uint32_t,4>;

} // namespace

struct EffectRenderer::Storage {
    Storage(At1HalDevice device, At1HalQueue queue) : geometry(device,queue) {}
    Painter painter;
    At1HalDevice device{};
    At1HalQueue queue{};
    NearDepth depth{};
    Interpolation interpolation{};
    std::unique_ptr<TextureResourceManager> textures;
    mutable SceneRenderer geometry;
    struct SpriteKey {
        std::uint64_t owner{};
        std::uint32_t author{},part{};
        auto operator<=>(const SpriteKey &) const = default;
    };
    std::map<SpriteKey,EffectVisualState> visual_states;
    std::uint64_t visual_epoch{};
    mutable At1HalTextureView sampled_scene{};
    mutable At1HalBindGroup sampled_material{};
    ~Storage() {
        if(sampled_material)at1HalBindGroupRelease(sampled_material);
        if(sampled_scene)at1HalTextureViewRelease(sampled_scene);
    }
    At1HalLimits limits=AT1_HAL_LIMITS_INIT;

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

EffectRenderer::Recording::~Recording() {
    for (const auto &p:passes_) {
        for (const auto &d:p.draws) {
            at1HalBindGroupRelease(d.material);
            if (d.backdrop) at1HalBindGroupRelease(d.backdrop);
        }
        at1HalTextureViewRelease(p.target.depth);
        at1HalTextureViewRelease(p.target.color);
    }
    if (vertices_) at1HalBufferRelease(vertices_);
}

bool EffectRenderer::init(At1HalDevice device,At1HalQueue queue,NearDepth depth,Interpolation interpolation) {
    if (!device || !queue) return false;
    if (storage_ && storage_->device==device && storage_->queue==queue && storage_->depth==depth &&
        storage_->interpolation==interpolation) return true;
    auto next=std::make_shared<Storage>(device,queue);
    if (at1HalDeviceGetLimits(device,&next->limits)!=At1HalStatus_Success) return false;
    if (!next->painter.init(device,depth,interpolation)) return false;
    next->textures=std::make_unique<TextureResourceManager>(next->painter.materials(),device,queue);
    if (!next->textures->ready()) return false;
    next->device=device;
    next->queue=queue;
    next->depth=depth;
    next->interpolation=interpolation;
    storage_=std::move(next);
    return true;
}

void EffectRenderer::reset() { storage_.reset(); }

At1HalBuffer EffectRenderer::upload_geometry(std::vector<Vertex> &vertices,std::uint64_t &offset) const {
    return storage_ ? storage_->geometry.upload(vertices,storage_->limits.maxBufferSize,offset) : nullptr;
}

std::unique_ptr<EffectRenderer::Recording> EffectRenderer::prepare(const Group &source, EffectTarget scene,
        hse_source::Opacity opacity, hse_geometry::Trig trig) {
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
    std::array<TextureExtent,TextureResourceManager::max_surfaces+1> snapshot_extents{};
    for (const auto &pass:source.passes) {
        const auto *draw=std::get_if<SurfaceDraw>(&pass);
        if (!draw || !draw->material.uses_surface_coverage()) continue;
        if (draw->target>=source.surfaces.size()) return {};
        snapshot_extents[draw->target]=draw->target ? sizes[draw->target-1] : TextureExtent{scene.width,scene.height};
    }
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
        std::array<At1HalBindGroup,TextureResourceManager::max_surfaces+1> source{};
        ~Bindings() { for (const auto group:source) if (group) at1HalBindGroupRelease(group); }
    } bindings;
    for (std::size_t i=0;i<snapshot_sizes.size();++i) {
        if (!snapshot_sizes[i].width) continue;
        const auto *snapshot=s.textures->snapshot(i);
        if (!snapshot) return {};
        // Internal targets already carry the exact nearest material made
        // by the texture owner. Slot zero is a caller-supplied view.
        auto original=targets[i].sampled;
        if (i==0) original=bindings.source[0]=s.painter.create_material(s.device,scene.color,false);
        if (!original) return {};
        snapshots[i]={snapshot->color,snapshot->depth,snapshot->sampled,original};
    }
    auto plan=SceneRenderer::compile(source,std::span(targets).first(source.surfaces.size()),
        std::span(materials).first(source.images.size()),trig,std::span(snapshots).first(source.surfaces.size()));
    if (!plan) return {};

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

    auto out=std::unique_ptr<Recording>(new Recording);
    out->owner_=storage_;
    out->scene_=scene;out->scene_sample_=bindings.source[0];
    out->source_owner_=plan->sprites.empty() || !source.generation ? 0 : source.owner;
    out->source_lifetime_=source.generation;
    out->vertex_count_=static_cast<std::uint32_t>(plan->vertices.size());
    VisualContent content;
    content.bytes(std::as_bytes(std::span(plan->vertices)));
    for (const auto &image:source.images) {content.add(image.ordinal);content.add(image.generation);}
    for (const auto &batch:plan->batches)for (const auto &draw:batch.draws) {
        content.add(draw.paint);content.add(draw.policy);content.add(draw.first);content.add(draw.count);
    }
    out->resource_content_key_=content.key();
    if(!s.geometry.prepare_instances(*plan,s.painter.materials()))return {};
    out->sprites_=std::move(plan->sprites);
    if (s.visual_epoch!=source.visual_epoch) { s.visual_states.clear();s.visual_epoch=source.visual_epoch; }
    out->visual_states_.reserve(out->sprites_.size());
    for (const auto &sprite:out->sprites_) {
        auto &owner=s.visual_states[{sprite.owner,sprite.author,sprite.part}];
        owner.publish(sprite.state,source.visual_epoch,source.generation,source.time_ns);
        out->visual_states_.push_back(owner);
    }
    // Retire absent source allocations on the publication thread, never on
    // a render-rate sample. The newest recording owns its compact channels.
    if (source.time_ns>=0) std::erase_if(s.visual_states,[&](const auto &entry) {
        return entry.second.current_ns>=0 && source.time_ns-entry.second.current_ns>1'000'000'000ll;
    });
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
        out->main_scene_load_only_ &= scene_depth && pass.color==scene.color &&
            pass.load==At1HalLoadOp_Load && !batch.samples_surface;
        if(scene_depth && batch.target.load==At1HalLoadOp_Clear) out->writes_scene_depth_=true;
        at1HalTextureViewAddRef(batch.target.color);
        at1HalTextureViewAddRef(batch.target.depth);
        for (const auto &d:batch.draws) {
            if (scene_depth) {
                out->writes_scene_depth_ |= d.policy.writes_depth(d.paint);
                out->supports_paired_depth_ &= d.paint==Paint::source_over;
            }
            at1HalBindGroupAddRef(d.material);
            if (d.backdrop) at1HalBindGroupAddRef(d.backdrop);
        }
        out->passes_.push_back({pass,batch.draws,batch.samples_surface});
    }
    if (!s.painter.valid_passes({.vertices=out->vertices_,.vertex_offset=out->vertex_offset_},
                               out->vertex_count_,out->passes_)) return {};
    return out;
}

bool EffectRenderer::record(At1HalEncoder encoder,const Recording &recording,At1HalTextureView exact_depth,
                            At1HalRenderPass scene_pass) const {
    if (!storage_ || !encoder || recording.owner_.lock().get()!=storage_.get() ||
        (exact_depth && !recording.supports_paired_depth()) ||
        (scene_pass && (!exact_depth || !recording.shares_scene_pass()))) return false;
    const Painter::RecordingView view{
        {.vertices=recording.vertices_,.vertex_offset=recording.vertex_offset_},
        recording.vertex_count_,recording.passes_};
    return storage_->painter.encode_recordings(encoder,std::span(&view,1),recording.scene_.depth,exact_depth,scene_pass);
}

bool EffectRenderer::record_at(At1HalEncoder encoder,const Recording &left,std::int64_t game_time_ns,
                                EffectTarget output,At1HalTextureView exact_depth,At1HalRenderPass scene_pass) const {
    if (!encoder || game_time_ns<0) return false;
    if ((exact_depth && !left.supports_paired_depth()) ||
        (scene_pass && (!exact_depth || !left.shares_scene_pass()))) return false;
    const auto owner=std::static_pointer_cast<const Storage>(left.owner_.lock());
    if(!owner || !output.color || !output.depth || output.width!=left.scene_.width ||
       output.height!=left.scene_.height || output.depth_max!=left.scene_.depth_max ||
       output.x_scale!=left.scene_.x_scale)return false;
    At1HalBindGroup scene_material{};
    if(left.scene_sample_ && output.color!=left.scene_.color) {
        if(owner->sampled_scene!=output.color) {
            const auto material=owner->painter.create_material(owner->device,output.color,false);
            if(!material)return false;
            if(owner->sampled_material)at1HalBindGroupRelease(owner->sampled_material);
            if(owner->sampled_scene)at1HalTextureViewRelease(owner->sampled_scene);
            owner->sampled_material=material;owner->sampled_scene=output.color;at1HalTextureViewAddRef(output.color);
        }
        scene_material=owner->sampled_material;
    }
    // The source recording owns the pass order and draw ranges. A sample
    // provides new attachments and only the sprite parameters that changed.
    auto &prepared=left.sampled_sprites_;
    if (left.sampled_time_ns_!=game_time_ns) {
        left.sampled_time_ns_=-1;
        prepared.clear();
        auto upload=owner->geometry.sprite_batch(owner->painter.materials());
        VisualContent content;content.add(left.resource_content_key_);
        for (std::size_t i=0;i<left.sprites_.size();++i) {
            const auto state=left.visual_states_[i].evaluate(game_time_ns);
            content.add(state);
            if (state==left.sprites_[i].state) continue;
            auto sampled=left.sprites_[i];
            sampled.state=state;sampled.authored_clip=false;sampled.state.clip={};
            if(prepared.empty())prepared.resize(left.sprites_.size());
            prepared[i]=upload.prepare(sampled,true);
            if(!prepared[i])return false;
        }
        left.sampled_content_key_=content.key();
        left.sampled_time_ns_=game_time_ns;
    }
    const std::span<const std::shared_ptr<const SpriteParameters>> sprites=prepared;
    const Painter::DrawSubstitutions substitutions{scene_material ? left.scene_sample_ : nullptr,scene_material,sprites};
    const Painter::RecordingView view{
        {.vertices=left.vertices_,.vertex_offset=left.vertex_offset_},left.vertex_count_,left.passes_,
        left.scene_.color,left.scene_.depth,output.color,output.depth,
        scene_material || !sprites.empty() ? &substitutions : nullptr};
    return owner->painter.encode_recordings(encoder,std::span(&view,1),output.depth,exact_depth,scene_pass);
}

bool EffectRenderer::record_batch(At1HalEncoder encoder,std::span<const Recording *const> ordered,
                                  At1HalTextureView exact_depth,At1HalRenderPass scene_pass) const {
    if (!storage_ || !encoder || ordered.empty() || ordered.size()>max_recordings) return false;
    std::array<Painter::RecordingView,max_recordings> views;
    const auto scene_depth=ordered.front() ? ordered.front()->scene_.depth : nullptr;
    const auto scene_color=ordered.front() ? ordered.front()->scene_.color : nullptr;
    for (std::size_t i=0;i<ordered.size();++i) {
        const auto *r=ordered[i];
        if (!r || r->owner_.lock().get()!=storage_.get() ||
            (exact_depth && (r->scene_.depth!=scene_depth || !r->supports_paired_depth())) ||
            (scene_pass && (!exact_depth || r->scene_.color!=scene_color || !r->shares_scene_pass()))) return false;
        views[i]={{.vertices=r->vertices_,.vertex_offset=r->vertex_offset_},r->vertex_count_,r->passes_};
    }
    return storage_->painter.encode_recordings(encoder,std::span(views).first(ordered.size()),scene_depth,exact_depth,scene_pass);
}

bool EffectRenderer::record(At1HalEncoder encoder,const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig) {
    if (!encoder) return false;
    const auto recording=prepare(source,scene,opacity,trig);
    return recording && record(encoder,*recording);
}
} // namespace at1::wgpu_scene
