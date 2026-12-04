#include "at1/wgpu_effect.hpp"
#include "../runtime/include/at1_scene_camera.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace at1::wgpu_scene {
namespace {
using namespace effect_author;
using Rect = std::array<std::uint32_t,4>;

std::uint64_t sprite_identity(const EffectPlan::Sprite &sprite) noexcept {
    return (std::uint64_t{sprite.author}<<32)|sprite.part;
}

template<class Visitor>
bool matching_sprites(std::span<const EffectPlan::Sprite> left,std::span<const std::uint32_t> left_order,
                      std::span<const EffectPlan::Sprite> right,std::span<const std::uint32_t> right_order,
                      bool all_candidates,Visitor visit) {
    std::size_t i=0,j=0;
    while (i<left_order.size() && j<right_order.size()) {
        const auto key=sprite_identity(left[left_order[i]]);
        const auto other=sprite_identity(right[right_order[j]]);
        if (key<other) { ++i;continue; }
        if (other<key) { ++j;continue; }
        auto end_left=i+1,end_right=j+1;
        while(end_left<left_order.size() && sprite_identity(left[left_order[end_left]])==key) ++end_left;
        while(end_right<right_order.size() && sprite_identity(right[right_order[end_right]])==key) ++end_right;
        // Authored identities are unique. Preserve the existing generic
        // behavior for duplicates too: matching takes the first right part,
        // while the movement query can accept any compatible right part.
        for (auto l=i;l<end_left;++l)
            for (auto r=j;r<(all_candidates ? end_right : j+1);++r)
                if (visit(left_order[l],right_order[r]))return true;
        i=end_left;j=end_right;
    }
    return false;
}
} // namespace

struct EffectRenderer::Storage {
    Storage(At1HalDevice device, At1HalDevice queue) : geometry(device,queue) {}
    Painter painter;
    At1HalDevice device{};
    At1HalDevice queue{};
    NearDepth depth{};
    Interpolation interpolation{};
    std::unique_ptr<TextureResourceManager> textures;
    mutable SceneRenderer geometry;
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

bool EffectRenderer::init(At1HalDevice device,At1HalDevice queue,NearDepth depth,Interpolation interpolation) {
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

const Painter *EffectRenderer::painter_on(At1HalDevice device) const noexcept {
    return storage_ && storage_->device==device ? &storage_->painter : nullptr;
}

At1HalBuffer EffectRenderer::upload_geometry(std::vector<Vertex> &vertices,std::uint64_t &offset) const {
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
    if (!plan || plan->batches.front().target.load!=At1HalLoadOp_Clear) return {};
    // A single target can change scissors throughout alpha/depth composition.
    // Flatten in author order; use one explicit nonempty rect per draw.
    DirectPlan direct{std::move(plan->vertices),{},{},plan->batches.front().target.clear};
    const auto count=source.passes.size()-1;
    direct.parts.reserve(count);
    direct.clips.reserve(count);
    for (const auto &batch:plan->batches) {
        if (batch.samples_surface || (direct.parts.size() && batch.target.load!=At1HalLoadOp_Load)) return {};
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
    if(!s.geometry.prepare_instances(*plan,s.painter.materials()))return {};
    out->sprites_=std::move(plan->sprites);
    out->sprite_order_.resize(out->sprites_.size());
    std::iota(out->sprite_order_.begin(),out->sprite_order_.end(),0u);
    const auto identity=[&](std::uint32_t i) { return std::pair{sprite_identity(out->sprites_[i]),i}; };
    if (!std::ranges::is_sorted(out->sprite_order_,{},identity))
        std::ranges::sort(out->sprite_order_,{},identity);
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

namespace {
using Matrix=ps2::scene_source::Matrix;
bool sprite_motion(const SpriteState &a,const SpriteState &b) noexcept {
    return a.x!=b.x || a.y!=b.y || a.axis!=b.axis || a.tint!=b.tint ||
        a.model!=b.model || a.view!=b.view || a.projection!=b.projection || a.params[2]!=b.params[2] ||
        a.wave!=b.wave || a.box!=b.box;
}
std::optional<SpriteState> sample_sprite(const SpriteState &a,const SpriteState &b,double alpha) noexcept {
    if(alpha==0)return a;
    if(alpha==1)return b;
    if((a.params[3]!=b.params[3] && (a.params[3]>=2 || b.params[3]>=2)) || a.chart!=b.chart || a.params[0]!=b.params[0] || a.params[1]!=b.params[1])return {};
    auto out=a;const auto t=static_cast<float>(alpha);
    const auto mix=[&](float x,float y){return x+t*(y-x);};
    const auto local=[](const SpriteState &s) {
        if(s.params[3]==0)return Matrix{{{float(s.axis[2]),0,0,0},{0,float(s.axis[3]),0,0},
            {0,0,1,0},{float(s.axis[0]),float(s.axis[1]),0,1}}};
        return Matrix{{{s.x[1],s.y[1],0,0},{s.x[2],s.y[2],0,0},
            {0,0,1,0},{s.x[0],s.y[0],0,1}}};
    };
    if(a.params[3]>=6) {
        if(a.params[3]>=10 || a.wave[3]!=b.wave[3])return {};
        constexpr float period=6.283184051513672f;
        const auto delta=std::remainder(b.wave[0]-a.wave[0],period);
        out.wave[0]=a.wave[0]+t*delta;
        for(unsigned i=1;i<3;++i)out.wave[i]=mix(a.wave[i],b.wave[i]);
        for(unsigned i=0;i<4;++i)out.box[i]=mix(a.box[i],b.box[i]);
        out.x[3]=mix(a.x[3],b.x[3]);
    } else {
    const auto transform=ps2::scene_camera::evaluate_transform(local(a),local(b),alpha);
    if(!transform)return {};
    out.x={(*transform)[3][0],(*transform)[0][0],(*transform)[1][0],mix(a.x[3],b.x[3])};
    out.y={(*transform)[3][1],(*transform)[0][1],(*transform)[1][1],a.y[3]};
    if(out.params[3]==0)out.params[3]=1; // retain source integer quantization after parameter sampling
    }
    for(unsigned i=0;i<4;++i)out.tint[i]=mix(a.tint[i],b.tint[i]);
    out.params[2]=mix(a.params[2],b.params[2]);
    if(a.params[3]>=2) {
        const auto model=ps2::scene_camera::evaluate_transform(a.model,b.model,alpha);
        const auto view=ps2::scene_camera::evaluate_transform(a.view,b.view,alpha);
        if(!model || !view)return {};
        out.model=*model;out.view=*view;
        for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
            out.projection[col][row]=mix(a.projection[col][row],b.projection[col][row]);
    }
    // Atlas cel/flip changes are discrete. The left material and its exact
    // UV interval remain together until the next original source sample.
    return out;
}
}

bool EffectRenderer::moves_to(const Recording &a,const Recording &b) const noexcept {
    if(!a.source_owner_ || a.source_owner_!=b.source_owner_ || a.source_lifetime_!=b.source_lifetime_ ||
       a.owner_.expired() || a.owner_.lock()!=b.owner_.lock())return false;
    return matching_sprites(a.sprites_,a.sprite_order_,b.sprites_,b.sprite_order_,true,[&](auto i,auto j) {
        const auto &left=a.sprites_[i].state,&right=b.sprites_[j].state;
        return sprite_motion(left,right) && sample_sprite(left,right,0.5).has_value();
    });
}

EffectRenderer::Transition EffectRenderer::match(const Recording &left,const Recording *right) const {
    Transition result;
    result.left_=&left;
    result.right_=right;
    if (!right || !left.source_owner_ || left.source_owner_!=right->source_owner_ ||
        left.source_lifetime_!=right->source_lifetime_ || left.owner_.lock()!=right->owner_.lock()) return result;
    matching_sprites(left.sprites_,left.sprite_order_,right->sprites_,right->sprite_order_,false,[&](auto i,auto j) {
        if (sprite_motion(left.sprites_[i].state,right->sprites_[j].state)) result.moving_sprites_.emplace_back(i,j);
        return false;
    });
    return result;
}

bool EffectRenderer::record_sample(At1HalEncoder encoder,const Recording &left,const Transition &transition,
                                  double alpha,EffectTarget output,At1HalTextureView exact_depth,At1HalRenderPass scene_pass) const {
    if (!encoder || !std::isfinite(alpha) || alpha<0 || alpha>1 ||
        (transition.left_ && transition.left_!=&left)) return false;
    const auto *right=transition.right_;
    if (alpha==1 && right) return record_sample(encoder,*right,{},0,output,exact_depth,scene_pass);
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
    std::span<const std::shared_ptr<const SpriteParameters>> sprites;
    if (alpha>0 && !transition.moving_sprites_.empty()) {
        auto &prepared=transition.sampled_sprites_;
        if (transition.sampled_alpha_!=alpha) {
            transition.sampled_alpha_=-1;
            prepared.clear();
            auto upload=owner->geometry.sprite_batch(owner->painter.materials());
            for (const auto &[i,j]:transition.moving_sprites_) {
                auto sampled=left.sprites_[i];
                const auto state=sample_sprite(sampled.state,right->sprites_[j].state,alpha);
                if (!state) continue;
                sampled.state=*state;
                // Only an original source tick has a chart authored at that pose.
                sampled.authored_clip=false;sampled.state.clip={};
                if (prepared.empty()) prepared.resize(left.sprites_.size());
                prepared[i]=upload.prepare(sampled,true);
                if (!prepared[i]) return false;
            }
            transition.sampled_alpha_=alpha;
        }
        sprites=prepared;
    }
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
