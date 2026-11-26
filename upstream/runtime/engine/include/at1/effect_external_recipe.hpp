#pragma once

#include "effect_surface_recipe.hpp"

namespace at1::effect_recipe {

// 0x306630's radial painter consumes a live array made by 0x306218. Its
// vertices are authored UV/radius/direction values, never decoded GIF data.
// The native plan predicts the ordered 0x306584 update on owned values;
// the original update continues to own guest writes, expiry and releases.
struct ExternalPoint {
    std::uint64_t uv{};
    std::int32_t radius{};
    float cosine{},sine{};
};
struct ExternalSettings {
    std::int32_t count{},base_radius{},texture{},blend{},source_kind{};
    std::int32_t alpha_delta{},step_delta{};
};
struct ExternalState {
    bool present{};
    std::int32_t life{},step{},alpha{};
    std::int16_t x{},y{};
    std::vector<ExternalPoint> points;
};
struct ExternalInput {
    Actor actor;
    std::uint64_t flags{};
    ExternalSettings settings;
    ExternalState state;
};
struct ExternalFan {
    std::vector<model::SpriteVertex> vertices; // center, perimeter, closing vertex
};
struct ExternalPlan {
    ExternalState after;
    std::optional<Actor> paint;
    std::vector<ExternalFan> fans;
    std::uint8_t alpha{};
    std::uint8_t blend{};
    bool half{},dispatcher_bracket{};
};

inline std::optional<ExternalInput> read_external(std::span<const std::uint8_t> effect,
        std::span<const std::uint8_t> actor,std::span<const std::uint8_t> preset,
        std::span<const std::uint8_t> points) {
    const auto common=detail::read_wave(effect,actor,36,false);
    if (!common || preset.size()<48) return {};
    using detail::le;
    ExternalInput in;
    in.actor=common->actor; in.flags=common->flags;
    in.settings={le<std::int32_t>(preset,0),le<std::int32_t>(preset,4),le<std::int32_t>(preset,8),
        le<std::int32_t>(preset,16),le<std::int32_t>(preset,20),
        le<std::int32_t>(preset,28),le<std::int32_t>(preset,44)};
    const auto object=effect.subspan(192,60);
    in.state.present=le<std::uint32_t>(object,56)!=0;
    in.state.life=le<std::int32_t>(object,12);
    in.state.step=le<std::int32_t>(object,16);
    in.state.alpha=le<std::int32_t>(object,20);
    in.state.x=le<std::int16_t>(object,8); in.state.y=le<std::int16_t>(object,10);
    if (!in.state.present) return in;
    if (le<std::uint32_t>(object,4)!=le<std::uint32_t>(effect,8) ||
        in.settings.count<=0 || in.settings.count>4096 ||
        in.settings.texture!=4 || in.settings.source_kind!=1 ||
        (in.settings.blend!=1 && in.settings.blend!=3) ||
        le<std::uint32_t>(object,24)!=4 || le<std::uint32_t>(object,28)!=10 ||
        le<std::uint32_t>(object,32)!=256 || le<std::uint32_t>(object,36)!=256 ||
        !le<std::uint16_t>(object,44) || points.size()!=24u*in.settings.count) return {};
    in.state.points.reserve(in.settings.count);
    for (int i=0;i<in.settings.count;++i) {
        const auto at=points.subspan(24u*i,24);
        in.state.points.push_back({le<std::uint64_t>(at,0),le<std::int32_t>(at,8),
            le<float>(at,12),le<float>(at,16)});
    }
    return in;
}

namespace detail {
inline std::int32_t external_add(std::int32_t a,std::int32_t b) noexcept {
    return std::bit_cast<std::int32_t>(std::bit_cast<std::uint32_t>(a)+std::bit_cast<std::uint32_t>(b));
}
inline ExternalState external_update(const ExternalInput &in) {
    auto next=in.state;
    if (!next.present) return next;
    for (auto &point:next.points) point.radius=external_add(point.radius,next.step);
    next.step=external_add(next.step,in.settings.step_delta);
    next.alpha=external_add(next.alpha,in.settings.alpha_delta);
    next.life=external_add(next.life,-1);
    if (next.life<0) { next.present=false; next.points.clear(); }
    return next;
}
}

inline std::optional<ExternalPlan> plan_external(const ExternalInput &in,const Source &source) {
    if (!detail::bit(in.flags,8) || !source.scene_output) return {};
    ExternalPlan plan;
    plan.half=detail::bit(in.flags,9);
    plan.dispatcher_bracket=detail::bit(in.flags,14);
    plan.after=detail::external_update(in);
    if (!plan.after.present) return plan;
    const auto &settings=in.settings;
    if (settings.count<=0 || settings.count>4096 || plan.after.points.size()!=unsigned(settings.count) ||
        settings.texture!=4 || settings.source_kind!=1 || (settings.blend!=1 && settings.blend!=3)) return {};
    // This source branch projects unconditionally when its attached actor is
    // present. Actor flags do not select its camera, unlike the HSE helper.
    auto projector=effect_projection::Projector::prepare({0x20,source.projection});
    if (!projector) return {};
    plan.alpha=static_cast<std::uint8_t>(std::clamp(plan.after.alpha,0,128));
    plan.blend=static_cast<std::uint8_t>(settings.blend);
    auto paint=in.actor;
    paint.x=320; paint.y=352;
    plan.paint=paint;
    const auto point=[&](const ExternalPoint *p)->std::optional<model::SpriteVertex> {
        int x=0,y=-128;
        std::uint64_t uv=std::uint64_t(6144)|(std::uint64_t(6144)<<16);
        if (p) {
            if (!std::isfinite(p->cosine) || !std::isfinite(p->sine)) return {};
            const auto r=detail::external_add(p->radius>>4,settings.base_radius);
            const auto integer=ps2::fp::cvt_s_w(std::bit_cast<std::uint32_t>(r));
            std::uint32_t status{};
            x=std::bit_cast<std::int32_t>(ps2::fp::cvt_w_s(ps2::fp::ee::mul(
                status,integer,std::bit_cast<std::uint32_t>(p->cosine))));
            y=detail::external_add(std::bit_cast<std::int32_t>(ps2::fp::cvt_w_s(ps2::fp::ee::mul(
                status,integer,std::bit_cast<std::uint32_t>(p->sine)))),-128);
            uv=p->uv;
        }
        const auto projected=projector->project_unclipped({x,y,0});
        if (!projected) return {};
        return model::SpriteVertex{projected->x16,projected->y16,projected->z,
                                   int(uv&16383u),int((uv>>16)&16383u)};
    };
    const auto center=point(nullptr);
    if (!center) return {};
    // The source divides by 361 to choose chunks, then advances by 360.
    // Its projected branch closes EVERY chunk with vertex zero, leaving
    // that local XYZ in the shared stack slot. Subsequent chunks reuse it
    // as their center while retaining the center UV. Preserve both quirks.
    const auto closing=point(&plan.after.points.front());
    if (!closing) return {};
    for (int chunk=0;chunk<=settings.count/361;++chunk) {
        const int first=chunk*360,last=std::min(first+360,settings.count);
        ExternalFan fan;
        auto first_vertex=chunk ? *closing : *center;
        first_vertex.u16=center->u16; first_vertex.v16=center->v16;
        fan.vertices.push_back(first_vertex);
        for (int i=first;i<last;++i) {
            const auto vertex=point(&plan.after.points[i]);
            if (!vertex) return {};
            fan.vertices.push_back(*vertex);
        }
        fan.vertices.push_back(*closing);
        plan.fans.push_back(std::move(fan));
    }
    return plan;
}

namespace detail {
inline bool external_paint(model::Group &group,const Actor &actor,const Source &source,
        model::SurfaceId target,bool linear) {
    if (actor.animation<0) return true;
    auto material=actor.material.resolve();
    if (!material || actor.cel<0 || actor.material.alpha_test || actor.material.rgba[3]>128 ||
        !source.pose || !source.image) return false;
    auto pose=source.pose(source.resources,actor);
    if (!pose) return false;
    for (const auto &part:pose->parts) {
        if (std::ranges::find(group.images,part.image,&model::Image::ordinal)!=group.images.end()) continue;
        auto image=source.image(source.resources,part.image);
        if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height) return false;
        group.images.push_back({part.image,std::move(image)});
        group.images.back().precision=model::Image::Precision::rgb5;
        group.images.back().sampling=model::Image::Sampling::straight_coverage;
        group.images.back().linear=linear;
        group.images.back().address=model::Image::Address::repeat;
    }
    material->blend=actor.material.blend==3 ? model::Material::Blend::additive_replace_alpha :
                                              model::Material::Blend::source_over_replace_alpha;
    material->depth_compare=model::Material::DepthCompare::always;
    const auto origin=bit(actor.flags,4) ? hse_geometry::Origin{actor.x,actor.y} :
        hse_geometry::origin_2d(actor.x,actor.y);
    group.passes.emplace_back(model::HseDraw{target,std::move(*pose),
        {origin,actor.sx,actor.sy,actor.rotation,bit(actor.flags,1),bit(actor.flags,2)},
        actor.z,*material,actor.color_mask,{}});
    return true;
}
inline std::shared_ptr<const model::MeshGeometry> external_mesh(const ExternalFan &fan,
        const model::ClipTransform &target) {
    auto mesh=std::make_shared<model::MeshGeometry>();
    for (const auto &v:fan.vertices) {
        model::MeshVertex vertex;
        vertex.clip={float(-1.0+double(v.x16-target.x16)/(8*target.width)),
            float(1.0-double(v.y16-target.y16)/(8*target.height)),v.z/65536.f,1};
        vertex.uv={v.u16/4096.f,v.v16/4096.f};
        mesh->vertices.push_back(vertex);
    }
    for (unsigned i=2;i<mesh->vertices.size();++i)
        mesh->indices.insert(mesh->indices.end(),{0,i-1,i});
    return mesh;
}
}

inline std::optional<model::Group> compile_external(const ExternalInput &in,const Source &source,
                                                   ProjectionBatch *replay=nullptr) {
    if (!source.scene.width || !source.scene.height) return {};
    const auto plan=plan_external(in,source);
    if (!plan) return {};
    const bool linear=source.linear || plan->dispatcher_bracket;
    model::Group group;
    group.surfaces.push_back({source.scene,source.scene_encoding});
    constexpr model::ClipTransform scratch{1920*16,1920*16,256,256};
    group.surfaces.push_back({scratch,model::Surface::Encoding::rgb5a1});
    group.passes.emplace_back(model::Clear{1,{}});
    if (plan->paint) {
        group.surfaces.push_back({scratch,model::Surface::Encoding::rgb5a1});
        group.passes.emplace_back(model::Clear{2,{}});
        if (!detail::external_paint(group,*plan->paint,source,2,linear)) return {};
        for (const auto &fan:plan->fans) {
            // 0x182ff0 restores the cached scene environment, not the outer
            // 0x17b1dc allocation. The radial fan is therefore a scene draw;
            // the outer scratch remains clear until its final consumer.
            auto mesh=detail::external_mesh(fan,source.scene);
            model::SurfaceMesh draw;
            draw.target=0; draw.source=2; draw.geometry=std::move(mesh);
            draw.count=static_cast<unsigned>(draw.geometry->indices.size());
            draw.material={{1,1,1,plan->alpha/128.f},plan->blend==3 ?
                model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha};
            draw.material.coverage=model::Material::Coverage::nonzero_color_or_alpha;
            draw.material.depth_compare=model::Material::DepthCompare::always;
            draw.material.destination_alpha=source.destination_alpha;
            draw.scissor=source.inherited_scissor;
            draw.address=model::Image::Address::repeat;
            draw.linear=linear;
            group.passes.emplace_back(std::move(draw));
        }
    }
    auto consumer_actor=in.actor;
    // 0x17b348 restores the target's eight AD registers, which do not include
    // ALPHA. The outer 0x17b454 consumer therefore inherits the fan blend,
    // until 0x17ab74 restores selector one after that consumer has finished.
    consumer_actor.material.blend=plan->paint ? plan->blend : 1;
    auto consumer=detail::special_surface(consumer_actor,plan->half,source,1);
    if (!consumer) return {};
    // A zero-alpha texture still overwrites destination alpha. Preserve this
    // otherwise empty consumer because a later DATE author can observe it.
    consumer->material.blend=consumer_actor.material.blend==3 ?
        model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha;
    consumer->linear=linear;
    consumer->address=model::Image::Address::repeat;
    group.passes.emplace_back(*consumer);
    if (replay) { *replay={}; if (source.projection) replay->matrix=*source.projection; }
    return group;
}

} // namespace at1::effect_recipe
