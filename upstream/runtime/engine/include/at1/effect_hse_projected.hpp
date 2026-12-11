#pragma once

#include "effect_recipe.hpp"

namespace at1::effect_recipe::detail {

// The direct HSE shortcut at 0x127abc has its own local geometry. It keeps
// float coordinates, uses a source camera and emits either a screen sprite
// or a four-corner strip. Reusing the 2D author's quantized corners changes
// odd extents, pivots, mirroring and the source's coarse clipping.
struct HsePartInstance {
    std::array<float,4> x{},y{};
    std::array<std::int32_t,4> uv16{};
    bool rectangle{};
    bool rotated{};
};

struct HseOrientation {
    int rotation{},pivot_x{},pivot_y{};
    unsigned flags{};
    bool sprites{};
    bool operator==(const HseOrientation &) const=default;
};

inline std::optional<HsePartInstance> hse_local_instance(int pose_x,int pose_y,
        const hse_source::Part &part,const HseOrientation &actor,hse_geometry::Trig trig) noexcept {
    std::uint32_t status{};
    const auto integer=[](std::int32_t value){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(value));};
    const auto mul=[&](auto a,auto b){return fp::ee::mul(status,a,b);};
    const auto add=[&](auto a,auto b){return fp::ee::add(status,a,b);};
    const auto sub=[&](auto a,auto b){return fp::ee::sub(status,a,b);};
    const auto neg=[](std::uint32_t a){return a^fp::kSign;};
    const auto value=[](std::uint32_t a){return std::bit_cast<float>(a);};
    constexpr std::uint32_t half=0x3f000000,part_scale=0x39800000,radians=0x3ac90fd8;
    const auto width=integer(part.width),height=integer(part.height);
    auto x=add(integer(pose_x+part.x-128),mul(width,half));
    auto y=add(integer(pose_y+part.y-128),mul(height,half));
    auto hx=mul(mul(mul(width,integer(part.x_scale)),part_scale),half);
    auto hy=mul(mul(mul(height,integer(part.y_scale)),part_scale),half);
    const bool flip_x=bit(actor.flags,1),flip_y=bit(actor.flags,2);
    const auto combined=int(part.rotation)+actor.rotation;
    const bool rotated=combined%4096!=0 && combined%4096!=4095;
    HsePartInstance out;
    out.rotated=rotated;
    const auto uv=[](unsigned first,unsigned size,bool flip) {
        // The projected writer adds one complete atlas period to both
        // reverse endpoints. Remove that common period before passing the
        // authored interval to the native clamped atlas sampler.
        return flip ? std::array<std::int32_t,2>{int((first+size-1)*16),int(first*16)} :
                      std::array<std::int32_t,2>{int(first*16),int((first+size)*16)};
    };
    const auto us=uv(part.u,part.width,bool(part.flags&1)!=(!rotated && flip_x));
    const auto vs=uv(part.v,part.height,bool(part.flags&2)!=(!rotated && flip_y));
    out.uv16={us[0],vs[0],us[1],vs[1]};
    if (!rotated) {
        if (flip_x) x=neg(x);
        if (flip_y) y=neg(y);
        out.x={value(x),value(hx),0,0};out.y={value(y),0,value(hy),0};
        out.rectangle=actor.sprites;
        return out;
    }
    if (!trig.sample) return {};
    int rotation=part.rotation;
    if (flip_x) { x=neg(x); hx=neg(hx); rotation=-rotation; }
    if (flip_y) { y=neg(y); hy=neg(hy); rotation=-rotation; }
    const auto pivot_x=integer(actor.pivot_x),pivot_y=integer(actor.pivot_y);
    x=sub(x,pivot_x);
    y=sub(y,pivot_y);
    if (fp::exponent(x)>=158 || fp::exponent(y)>=158) return {};
    const auto ix=std::bit_cast<std::int32_t>(fp::cvt_w_s(x));
    const auto iy=std::bit_cast<std::int32_t>(fp::cvt_w_s(y));
    const auto sample=[&](int angle) {
        return trig.sample(trig.context,value(mul(integer(angle+1024),radians)));
    };
    auto angle=sample(actor.rotation);
    if (!angle || !(std::abs(angle->sin)<=1) || !(std::abs(angle->cos)<=1)) return {};
    auto sn=std::bit_cast<std::uint32_t>(angle->sin),cs=std::bit_cast<std::uint32_t>(angle->cos);
    x=add(fp::ee::madd(status,mul(integer(ix),sn),integer(iy),cs),pivot_x);
    y=add(fp::ee::madd(status,mul(integer(-ix),cs),integer(iy),sn),pivot_y);
    angle=sample(rotation+actor.rotation);
    if (!angle || !(std::abs(angle->sin)<=1) || !(std::abs(angle->cos)<=1)) return {};
    sn=std::bit_cast<std::uint32_t>(angle->sin);
    cs=std::bit_cast<std::uint32_t>(angle->cos);
    out.x={value(x),value(mul(hx,sn)),value(mul(hy,cs)),0};
    out.y={value(y),value(neg(mul(hx,cs))),value(mul(hy,sn)),0};
    return out;
}

inline std::optional<HsePartInstance> projected_hse_instance(const hse_source::Pose &pose,
        const hse_source::Part &part,const Actor &actor,bool sprites,hse_geometry::Trig trig={}) noexcept {
    if (!part.width || !part.height || part.u+part.width>256 || part.v+part.height>256 || part.image>32767)
        return {};
    return hse_local_instance(pose.x,pose.y,part,{actor.rotation,actor.pivot_x,actor.pivot_y,actor.flags,sprites},trig);
}

inline bool retain_image(model::Group &group,const Source &source,std::uint16_t ordinal) {
    if (std::ranges::find(group.images,ordinal,&model::Image::ordinal)!=group.images.end()) return true;
    auto image=source.image(source.resources,ordinal);
    if (!image || image->indices.size()!=hse_source::IndexedImage::width*hse_source::IndexedImage::height)
        return false;
    group.images.push_back({ordinal,std::move(image)});
    return true;
}

// This mutates only the value-owned source cursor. The retained original
// author still owns the live context/VU writes and resource residency work.
inline bool append_projected_hse(model::Group &group,const Actor &actor,Source &source,
                                 std::optional<model::Scissor> scissor,
                                 hse_geometry::Trig trig={}) {
    if (actor.animation<0 || !actor.material.rgba[3]) return true;
    if (actor.cel<0 || !bit(actor.flags,5) || !source.projection || !source.hse_projection ||
        !source.pose || !source.image || actor.material.alpha_test ||
        !std::isnormal(actor.sx) || !std::isnormal(actor.sy)) return false;
    const auto material=actor.material.resolve();
    auto pose=source.pose(source.resources,actor);
    if (!material || !pose || pose->parts.size()>model::Group::max_parts) return false;
    if (actor.sx!=1.f || actor.sy!=1.f) {
        const auto scaled=effect_projection::scale_hse_matrix(source.hse_projection->matrix,actor.sx,actor.sy);
        if (!scaled) return false;
        source.hse_projection->matrix=*scaled;
        source.projection=*scaled;
        if(source.hse_projection->world) {
            auto &model=source.hse_projection->world->model;
            for(unsigned row=0;row<4;++row) { model[0][row]*=actor.sx;model[1][row]*=actor.sy; }
            source.world=source.hse_projection->world;
        }
    }
    for (const auto &part:pose->parts) {
        const auto local=projected_hse_instance(*pose,part,actor,source.hse_projection->sprites,trig);
        if (!local) return false;
        if (!retain_image(group,source,part.image)) return false;
        auto paint=*material;
        paint.tint[3]=hse_source::part_alpha(actor.material.rgba[3],part.flags)/128.f;
        if (!paint.valid()) return false;
        model::ImageQuad draw{0,part.image,{},paint,scissor};
        // This is the original record offset, never the visible draw's
        // index (the preceding parts may have been clipped or filtered).
        draw.motion_part=source.hse_motion.part_id(actor.animation,part.offset);
        if (draw.motion_part) draw.motion_lifetime=source.hse_motion.lifetime;
        model::ImageQuad::Source instance;
        instance.motion_layer=actor.motion_layer;
        instance.local_part=(std::uint64_t(actor.animation)<<32) | part.offset;
        instance.x=local->x;instance.y=local->y;instance.uv16=local->uv16;
        instance.rectangle=local->rectangle;
        if(const auto &world=source.hse_projection->world) {
            instance.model=world->model;instance.view=world->view;instance.projection=world->projection;
            instance.billboard=world->billboard;
            instance.authored_clip=source.hse_projection->matrix;
        } else {
            // Standalone source users may supply a complete authored chart;
            // runtime owners always publish the separate world camera above.
            for(unsigned i=0;i<4;++i)instance.model[i][i]=instance.view[i][i]=1;
            instance.projection=*source.projection;
        }
        draw.source=instance;
        group.passes.emplace_back(std::move(draw));
    }
    return true;
}

} // namespace at1::effect_recipe::detail
