#pragma once

#include "ps2/generated.hpp"
#include <cstring>
#include "at1_scene_camera.hpp"

// Independent numerical reference for the fixture's projected quad. PLAYER
// publishes WorldPose and uses the ordinary coefficient sampler; this oracle
// retains the original combined operands solely to compare their arithmetic.
namespace qmap_oracle {
using namespace ps2;
using namespace ps2::scene_source;
using namespace ps2::scene_camera;

struct Qmap : scene_source::Qmap {
    Vector anchor{};
    Basis billboard{};
    bool operator==(const Qmap &) const=default;
};
inline bool valid(const Qmap &source) {
    return scene_source::valid(source) && finite(source.anchor) && finite(source.billboard);
}

// Value-only form for the render worker: the VU's temporary registers and
// MAC/sticky flags are not observable here. Keep its exact lane arithmetic,
// using the integer fallback for exponent-255/limit cases as the live VU does.
inline Reg128 source_product(const std::array<Reg128,4> &m,const Reg128 &x) noexcept {
    u32x4 bad{};
    auto r=vu::v4::mul(m[0].uw4,vu::v4::splat(x.w[0]),bad);
    for(unsigned j=1;j<3;++j)
        r=vu::v4::madd(r,m[j].uw4,vu::v4::splat(x.w[j]),bad);
    const auto w=x.w[3];
    if(w==0x3f800000u) {
        // Multiplication by one preserves the normal lanes and flushes
        // signed denormals, exactly like the retail operation.
        bad|=(u32x4)((m[3].uw4&0x7f800000u)==0x7f800000u);
        r=vu::v4::add(r,m[3].uw4,bad);
    } else if(!(w&fp::kAbs)) {
        // The original add of signed zero leaves nonzero lanes intact.
        // A zero sum retains a minus sign only if both zeros are negative.
        const auto product_sign=(m[3].uw4^vu::v4::splat(w))&fp::kSign;
        const auto zero=(u32x4)((r&fp::kAbs)==0u);
        r&=~zero|product_sign;
    } else {
        r=vu::v4::madd(r,m[3].uw4,vu::v4::splat(w),bad);
    }
    Reg128 result;
    result.uw4=r;
    for(auto lanes=vu::v4::tops(bad);lanes;lanes&=lanes-1) {
        const auto i=std::countr_zero(lanes);
        auto value=fp::mul(m[0].w[i],x.w[0]);
        for(unsigned j=1;j<4;++j)value=fp::add(value,fp::mul(m[j].w[i],x.w[j]));
        result.w[i]=value;
    }
    return result;
}

inline Reg128 fixed_corner(const Reg128 &clip) noexcept {
    const auto q=fp::div(0x3f800000u,clip.w[3]).value;
    u32x4 bad{};
    Reg128 divided=clip,result;
    divided.uw4=vu::v4::mul(clip.uw4,vu::v4::splat(q),bad);
    for(auto lanes=vu::v4::tops(bad)&7u;lanes;lanes&=lanes-1) {
        const auto i=std::countr_zero(lanes);
        divided.w[i]=fp::mul(clip.w[i],q);
    }
    for(unsigned i=0;i<3;++i)result.w[i]=fp::to_fixed(divided.w[i],i==2 ? 0 : 4);
    result.w[3]=fp::to_fixed(clip.w[3],0);
    return result;
}

// Qmap's billboard columns are already authored in camera space. Only the
// anchor is transformed into camera space by the view. Applying the field
// picker's P*V to the entire local quad, or reassociating P*(V*anchor),
// changes the result. This value-only helper is the CPU oracle used by the
// source/GPU contracts; production world geometry is projected by the shader.
inline bool qmap_corners(const Qmap &source,std::array<Reg128,4> &out) noexcept {
    if(source.version!=scene_source::qmap_version || source.kind!=scene_source::qmap_quad ||
       !valid(source) || source.anchor[3]!=1.f)return false;
    for(const auto &column:source.billboard)if(column[3]!=0.f)return false;
    for(unsigned i=0;i<out.size();++i)if(source.local[i][3]!=1.f)return false;

    std::array<Reg128,4> view,projection,placed;
    Reg128 anchor,local;
    std::memcpy(view.data(),source.camera.view.data(),64);
    std::memcpy(projection.data(),source.camera.projection.data(),64);
    std::memcpy(&anchor,source.anchor.data(),16);
    std::memcpy(placed.data(),source.billboard.data(),48);
    placed[3]=source_product(view,anchor);
    for(auto &column:placed)column=source_product(projection,column);
    for(unsigned i=0;i<out.size();++i) {
        std::memcpy(&local,source.local[i].data(),16);
        out[i]=fixed_corner(source_product(placed,local));
    }
    return true;
}

// This is a render-only state, not a new camera publication. Mesh/cel changes,
// reflections changing sign, singular or sheared animated transforms and
// camera cuts are discrete boundaries. They keep their exact source picture;
// no synthetic pose is invented by matching projected screen vertices.
inline std::optional<Qmap> evaluate_instance(const Qmap &a,
        const Qmap &b,double alpha,SampleCache *cameras=nullptr) noexcept {
    if (!std::isfinite(alpha) || alpha<0 || alpha>1 || !a.version ||
        a.version!=b.version || a.kind!=b.kind || a.local!=b.local ||
        !valid(a) || !valid(b) || a.anchor[3]!=1 || b.anchor[3]!=1)
        return {};
    if (alpha==0) return a;
    if (alpha==1) return b;
    const float t=float(alpha);
    std::optional<Evaluation> uncached;
    const auto &camera=cameras ? cameras->get(a.camera,b.camera,t) : (uncached=evaluate(a.camera,b.camera,t));
    const auto object=detail::sample_basis(a.billboard,b.billboard,t);
    if (!camera || !object) return {};
    auto result=a;
    result.billboard=*object;
    for (unsigned i=0;i<4;++i) {
        // Keep the authored bits for a stationary component. Recomputing
        // identical negative zeros would dirty an otherwise reusable pose.
        if (std::bit_cast<std::uint32_t>(a.anchor[i])!=std::bit_cast<std::uint32_t>(b.anchor[i]))
            result.anchor[i]=detail::lerp(a.anchor[i],b.anchor[i],t);
        result.camera.eye[i]=detail::lerp(a.camera.eye[i],b.camera.eye[i],t);
        result.camera.bias_zoom[i]=detail::lerp(a.camera.bias_zoom[i],b.camera.bias_zoom[i],t);
    }
    result.camera.view=camera->view;
    result.camera.projection=camera->projection;
    for (unsigned column=0;column<3;++column)
        for (unsigned row=0;row<3;++row) result.camera.axes[column][row]=camera->view[row][column];
    return valid(result) ? std::optional{result} : std::nullopt;
}

} // namespace qmap_oracle
