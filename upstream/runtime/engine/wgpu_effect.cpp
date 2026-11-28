#include "at1/wgpu_effect.hpp"

#include <algorithm>
#include <cmath>

namespace at1::wgpu_scene {
namespace {
using namespace effect_author;
using Rect = std::array<std::uint32_t,4>;
} // namespace

struct EffectRenderer::Storage {
    Storage(WGPUDevice device, WGPUQueue queue) : geometry(device,queue) {}
    Painter painter;
    WGPUDevice device{};
    WGPUQueue queue{};
    NearDepth depth{};
    Interpolation interpolation{};
    std::unique_ptr<TextureResourceManager> textures;
    SceneRenderer geometry;
    WGPULimits limits=WGPU_LIMITS_INIT;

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
            wgpuBindGroupRelease(d.material);
            if (d.backdrop) wgpuBindGroupRelease(d.backdrop);
        }
        wgpuTextureViewRelease(p.target.depth);
        wgpuTextureViewRelease(p.target.color);
    }
    if (vertices_) wgpuBufferRelease(vertices_);
}

bool EffectRenderer::init(WGPUDevice device,WGPUQueue queue,NearDepth depth,Interpolation interpolation) {
    if (!device || !queue) return false;
    if (storage_ && storage_->device==device && storage_->queue==queue && storage_->depth==depth &&
        storage_->interpolation==interpolation) return true;
    auto next=std::make_shared<Storage>(device,queue);
    if (wgpuDeviceGetLimits(device,&next->limits)!=WGPUStatus_Success) return false;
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

const Painter *EffectRenderer::painter_on(WGPUDevice device) const noexcept {
    return storage_ && storage_->device==device ? &storage_->painter : nullptr;
}

WGPUBuffer EffectRenderer::upload_geometry(std::vector<Vertex> &vertices,std::uint64_t &offset) const {
    return storage_ ? storage_->geometry.upload(vertices,storage_->limits.maxBufferSize,offset) : nullptr;
}

std::optional<EffectRenderer::DirectPlan> EffectRenderer::prepare_direct(const Group &source,
        EffectTarget scene, hse_source::Opacity opacity) const {
    if (!storage_ || source.surfaces.size()!=1 || source.passes.size()>128 || !SceneRenderer::accepts_direct(source)) return {};
    // The direct compiler checks the clear and every author before exposing
    // its exact position. No material matching is used to infer identities.
    auto &s=*storage_;
    if (scene.width>s.limits.maxTextureDimension2D || scene.height>s.limits.maxTextureDimension2D) return {};
    std::array<EffectImage,64> bindings;
    std::array<std::shared_ptr<ImageMaterial>,64> owned;
    if (!s.own_images(source.images,opacity,bindings,owned)) return {};
    const auto images=std::span(bindings).first(source.images.size());
    std::array<std::size_t,127> author_indices{};
    auto plan=SceneRenderer::compile_direct(source,std::span(&scene,1),images,author_indices);
    if (!plan || plan->batches.front().target.load!=WGPULoadOp_Clear) return {};
    // A single target can change scissors throughout alpha/depth composition.
    // Flatten in author order; use one explicit nonempty rect per draw.
    DirectPlan direct{std::move(plan->vertices),{},{},plan->batches.front().target.clear};
    const auto count=source.passes.size()-1;
    direct.parts.reserve(count);
    direct.clips.reserve(count);
    for (const auto &batch:plan->batches) {
        if (batch.samples_surface || (direct.parts.size() && batch.target.load!=WGPULoadOp_Load)) return {};
        const auto rect=batch.target.scissor[2] ? batch.target.scissor : Rect{0,0,scene.width,scene.height};
        for (const auto &item:batch.draws) {
            const auto i=direct.parts.size();
            if (i>=count) return {};
            const auto author=author_indices[i];
            if (!author || author>=source.passes.size()) return {};
            const auto &pass=source.passes[author];
            const auto ordinal=std::holds_alternative<MeshDraw>(pass) ? std::get<MeshDraw>(pass).image :
                                                                       std::get<ImageQuad>(pass).image;
            const auto m=std::ranges::find(images,ordinal,&EffectImage::ordinal);
            if (m==images.end() || m->sampled!=item.material) return {};
            const auto index=m-images.begin();
            direct.parts.push_back({owned[index],source.images[index].generation,item,author});
            direct.clips.push_back(rect);
        }
    }
    return direct;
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
        std::array<WGPUBindGroup,TextureResourceManager::max_surfaces+1> source{};
        ~Bindings() { for (const auto group:source) if (group) wgpuBindGroupRelease(group); }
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

    auto out=std::unique_ptr<Recording>(new Recording);
    out->owner_=storage_;
    out->vertex_count_=static_cast<std::uint32_t>(plan->vertices.size());
    out->batches_=std::move(plan->batches);
    out->passes_.reserve(out->batches_.size());
    out->vertices_=upload_geometry(plan->vertices,out->vertex_offset_);
    if (!out->vertices_) return {};
    for (const auto &batch:out->batches_) {
        const bool scene_depth=batch.target.depth==scene.depth;
        if(scene_depth && batch.target.load==WGPULoadOp_Clear) out->writes_scene_depth_=true;
        wgpuTextureViewAddRef(batch.target.color);
        wgpuTextureViewAddRef(batch.target.depth);
        for (const auto &d:batch.draws) {
            if(scene_depth && d.policy.writes_depth(d.paint)) out->writes_scene_depth_=true;
            wgpuBindGroupAddRef(d.material);
            if (d.backdrop) wgpuBindGroupAddRef(d.backdrop);
        }
        out->passes_.push_back({batch.target,batch.draws,batch.samples_surface});
    }
    if (!s.painter.valid_passes({.vertices=out->vertices_,.vertex_offset=out->vertex_offset_},
                               out->vertex_count_,out->passes_)) return {};
    return out;
}

bool EffectRenderer::record(WGPUCommandEncoder encoder,const Recording &recording) const {
    if (!storage_ || !encoder || recording.owner_.lock().get()!=storage_.get()) return false;
    return storage_->painter.encode_validated_passes(encoder,
        {.vertices=recording.vertices_,.vertex_offset=recording.vertex_offset_},recording.vertex_count_,recording.passes_);
}

bool EffectRenderer::record_batch(WGPUCommandEncoder encoder,std::span<const Recording *const> ordered) const {
    if (!storage_ || !encoder || ordered.empty() || ordered.size()>max_recordings) return false;
    std::array<Painter::RecordingView,max_recordings> views;
    for (std::size_t i=0;i<ordered.size();++i) {
        const auto *r=ordered[i];
        if (!r || r->owner_.lock().get()!=storage_.get()) return false;
        views[i]={{.vertices=r->vertices_,.vertex_offset=r->vertex_offset_},r->vertex_count_,r->passes_};
    }
    return storage_->painter.encode_recordings(encoder,std::span(views).first(ordered.size()));
}

bool EffectRenderer::record(WGPUCommandEncoder encoder,const Group &source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig) {
    if (!encoder) return false;
    const auto recording=prepare(source,scene,opacity,trig);
    return recording && record(encoder,*recording);
}
} // namespace at1::wgpu_scene
