#pragma once
#include "at1_scene_source.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace ps2::scene_camera {
using scene_source::Basis;
using scene_source::Camera;
using scene_source::Matrix;
using scene_source::Vector;

// One camera evaluation supplies both the renderer and the displayed-image
// pointer receipt. It does not read guest memory, advance a clock or project
// vertices. Matrices retain the source's column-major, forward-positive chart.
struct Evaluation {
    std::uint64_t identity{}, generation{}, left_sample{}, right_sample{};
    float alpha{};
    Matrix view{}, projection{}, world_to_screen{};
};

inline Matrix multiply(const Matrix &a, const Matrix &b) noexcept {
    Matrix result{};
    for (unsigned column=0;column!=4;++column)
        for (unsigned row=0;row!=4;++row) {
            float v=a[0][row]*b[column][0];
            v=v+a[1][row]*b[column][1];
            v=v+a[2][row]*b[column][2];
            result[column][row]=v+a[3][row]*b[column][3];
        }
    return result;
}

inline Matrix view_from_pose(const Basis &axes, const Vector &eye, const Vector &bias) noexcept {
    Matrix view{};
    for (unsigned row=0;row!=3;++row) {
        for (unsigned column=0;column!=3;++column) view[column][row]=axes[row][column];
        float translation=-axes[row][0]*eye[0];
        translation=translation-axes[row][1]*eye[1];
        translation=translation-axes[row][2]*eye[2];
        view[3][row]=translation+(row<2 ? bias[row] : 0.f);
    }
    view[3][3]=1.f;
    return view;
}

namespace detail {
inline bool finite(const Vector &v) noexcept {
    return std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x);});
}
inline double dot(const Vector &a, const Vector &b, unsigned n=3) noexcept {
    double result=0;
    for (unsigned i=0;i<n;++i) result+=double(a[i])*b[i];
    return result;
}
inline bool rigid(const Basis &axes) noexcept {
    for (unsigned i=0;i!=3;++i) {
        if (!finite(axes[i]) || axes[i][3]!=0 || std::abs(dot(axes[i],axes[i])-1)>0.001) return false;
        for (unsigned j=0;j<i;++j) if (std::abs(dot(axes[i],axes[j]))>0.001) return false;
    }
    const auto &x=axes[0], &y=axes[1], &z=axes[2];
    const double determinant=double(x[0])*(double(y[1])*z[2]-double(y[2])*z[1])
        -double(y[0])*(double(x[1])*z[2]-double(x[2])*z[1])
        +double(z[0])*(double(x[1])*y[2]-double(x[2])*y[1]);
    return std::abs(determinant-1)<0.002;
}
inline bool valid(const Camera &camera) noexcept {
    return camera.identity && camera.generation && camera.sample && rigid(camera.axes) &&
        finite(camera.eye) && camera.eye[3]==1 && finite(camera.bias_zoom) &&
        camera.bias_zoom[2]>0 && camera.bias_zoom[3]==0 &&
        std::all_of(camera.view.begin(),camera.view.end(),[](const Vector &v){return finite(v);}) &&
        std::all_of(camera.projection.begin(),camera.projection.end(),[](const Vector &v){return finite(v);});
}
inline Vector normalize(Vector q) noexcept {
    const double length=std::sqrt(dot(q,q,4));
    for (auto &v:q) v=float(v/length);
    return q;
}
inline Vector quaternion(const Basis &m) noexcept {
    Vector q{};
    const double trace=double(m[0][0])+m[1][1]+m[2][2];
    if (trace>0) {
        const double s=2*std::sqrt(trace+1);
        q={float((m[1][2]-m[2][1])/s),float((m[2][0]-m[0][2])/s),
           float((m[0][1]-m[1][0])/s),float(s/4)};
    } else {
        unsigned i=0;
        if (m[1][1]>m[i][i]) i=1;
        if (m[2][2]>m[i][i]) i=2;
        const unsigned j=(i+1)%3, k=(i+2)%3;
        const double s=2*std::sqrt(1+double(m[i][i])-m[j][j]-m[k][k]);
        q[i]=float(s/4);
        q[j]=float((m[i][j]+m[j][i])/s);
        q[k]=float((m[i][k]+m[k][i])/s);
        q[3]=float((m[j][k]-m[k][j])/s);
    }
    return normalize(q);
}
inline Basis basis(const Vector &q) noexcept {
    const double x=q[0], y=q[1], z=q[2], w=q[3];
    return {{{float(1-2*(y*y+z*z)),float(2*(x*y+z*w)),float(2*(x*z-y*w)),0},
             {float(2*(x*y-z*w)),float(1-2*(x*x+z*z)),float(2*(y*z+x*w)),0},
             {float(2*(x*z+y*w)),float(2*(y*z-x*w)),float(1-2*(x*x+y*y)),0}}};
}
inline float lerp(float a, float b, float alpha) noexcept { return a+(b-a)*alpha; }
} // namespace detail

inline bool compatible(const Camera &a, const Camera &b) noexcept {
    if (a.identity!=b.identity || a.generation!=b.generation || a.sample>b.sample ||
        !detail::valid(a) || !detail::valid(b)) return false;
    // A scene can move while the camera owner retains the same publication.
    // That immutable publication may be held, but never silently rewritten.
    if (a.sample==b.sample && (a.view!=b.view || a.projection!=b.projection ||
        a.axes!=b.axes || a.eye!=b.eye || a.bias_zoom!=b.bias_zoom)) return false;
    // The authenticated field camera updates only these three projection
    // coefficients with zoom (1A24E0). A different chart/near/far/offset is a
    // discrete change; it must not acquire a made-up projection in between.
    for (unsigned column=0;column!=4;++column)
        for (unsigned row=0;row!=4;++row)
            if (!(column==row && row<3) && a.projection[column][row]!=b.projection[column][row]) return false;
    return true;
}

inline std::optional<Evaluation> evaluate(const Camera &a, const Camera &b, float alpha) noexcept {
    if (!std::isfinite(alpha) || alpha<0 || alpha>1 || !compatible(a,b)) return {};
    Evaluation result{a.identity,a.generation,a.sample,b.sample,alpha};
    const bool held=a.view==b.view && a.projection==b.projection && a.axes==b.axes &&
        a.eye==b.eye && a.bias_zoom==b.bias_zoom;
    if (alpha==0 || alpha==1 || held) {
        // Exact source endpoints include the original EE/VU rounding. The
        // source renderer never has to round-trip them through a quaternion.
        const auto &source=alpha==1 ? b : a;
        result.view=source.view;
        result.projection=source.projection;
    } else {
        auto qa=detail::quaternion(a.axes), qb=detail::quaternion(b.axes);
        if (detail::dot(qa,qb,4)<0) for (auto &v:qb) v=-v;
        Vector q{}, eye{}, bias{};
        for (unsigned i=0;i!=4;++i) {
            q[i]=detail::lerp(qa[i],qb[i],alpha);
            eye[i]=detail::lerp(a.eye[i],b.eye[i],alpha);
            bias[i]=detail::lerp(a.bias_zoom[i],b.bias_zoom[i],alpha);
        }
        result.view=view_from_pose(detail::basis(detail::normalize(q)),eye,bias);
        result.projection=a.projection;
        for (unsigned i=0;i!=3;++i)
            result.projection[i][i]=detail::lerp(a.projection[i][i],b.projection[i][i],alpha);
    }
    result.world_to_screen=multiply(result.projection,result.view);
    for (const auto *matrix:{&result.view,&result.projection,&result.world_to_screen})
        if (!std::all_of(matrix->begin(),matrix->end(),[](const Vector &v){return detail::finite(v);})) return {};
    return result;
}

// A replay uses a few immutable endpoint cameras for many draws. Camera
// IDs and publication numbers alone do not identify their exact matrices.
class SampleCache {
    struct Entry {
        Camera left{},right{};
        std::uint32_t phase{};
        std::optional<Evaluation> value;
    };
    std::array<Entry,4> entries_{};
    std::size_t size_{},next_{};

public:
    const std::optional<Evaluation> &get(const Camera &left,const Camera &right,float alpha) noexcept {
        const auto phase=std::bit_cast<std::uint32_t>(alpha);
        for (std::size_t i=0;i<size_;++i) {
            const auto &entry=entries_[i];
            if (entry.phase==phase && std::memcmp(&entry.left,&left,sizeof(Camera))==0 &&
                std::memcmp(&entry.right,&right,sizeof(Camera))==0) return entry.value;
        }
        auto &entry=entries_[next_];
        next_=(next_+1)%entries_.size();
        if (size_<entries_.size()) ++size_;
        entry={left,right,phase,evaluate(left,right,alpha)};
        return entry.value;
    }
};

// Sample an instance independently from its immutable local mesh. The three
// billboard columns may contain nonuniform scale or a reflection. Preserve
// these authored values, but interpolate a proper rotation on its shortest
// quaternion arc instead of shrinking a turning object toward its centre.
namespace detail {
struct ScaledBasis {
    Basis rotation{};
    Vector scale{};
};
inline std::optional<ScaledBasis> scaled_basis(const Basis &value) noexcept {
    ScaledBasis out;
    for (unsigned column=0;column<3;++column) {
        if (!finite(value[column]) || value[column][3]!=0) return {};
        const double length=std::sqrt(dot(value[column],value[column]));
        if (!(length>0) || !std::isfinite(length)) return {};
        out.scale[column]=float(length);
        for (unsigned row=0;row<3;++row) out.rotation[column][row]=float(value[column][row]/length);
    }
    const auto &x=out.rotation[0], &y=out.rotation[1], &z=out.rotation[2];
    const double determinant=double(x[0])*(double(y[1])*z[2]-double(y[2])*z[1])
        -double(y[0])*(double(x[1])*z[2]-double(x[2])*z[1])
        +double(z[0])*(double(x[1])*y[2]-double(x[2])*y[1]);
    if (determinant<0) {
        out.scale[0]=-out.scale[0];
        for (auto &v:out.rotation[0]) v=-v;
    }
    if (!rigid(out.rotation)) return {};
    return out;
}
inline std::optional<Basis> sample_basis(const Basis &a,const Basis &b,float alpha) noexcept {
    if (a==b) return a;
    const auto left=scaled_basis(a), right=scaled_basis(b);
    if (!left || !right || std::signbit(left->scale[0])!=std::signbit(right->scale[0])) return {};
    auto qa=quaternion(left->rotation), qb=quaternion(right->rotation);
    if (dot(qa,qb,4)<0) for (auto &v:qb) v=-v;
    Vector q;
    for (unsigned i=0;i<4;++i) q[i]=lerp(qa[i],qb[i],alpha);
    auto result=basis(normalize(q));
    for (unsigned column=0;column<3;++column) {
        const auto scale=lerp(left->scale[column],right->scale[column],alpha);
        for (unsigned row=0;row<3;++row) result[column][row]*=scale;
    }
    return result;
}
} // namespace detail

inline std::optional<Matrix> evaluate_transform(const Matrix &a,const Matrix &b,double alpha) noexcept {
    if (!std::isfinite(alpha) || alpha<0 || alpha>1 ||
        !scene_source::finite(a) || !scene_source::finite(b)) return {};
    if (alpha==0 || a==b) return a;
    if (alpha==1) return b;
    for (unsigned column=0;column<4;++column)
        if (a[column][3]!=(column==3 ? 1.f : 0.f) || b[column][3]!=a[column][3]) return {};
    const auto orientation=detail::sample_basis(Basis{a[0],a[1],a[2]},Basis{b[0],b[1],b[2]},float(alpha));
    if (!orientation) return {};
    Matrix result{(*orientation)[0],(*orientation)[1],(*orientation)[2],a[3]};
    for (unsigned row=0;row<3;++row) result[3][row]=detail::lerp(a[3][row],b[3][row],float(alpha));
    return scene_source::finite(result) ? std::optional{result} : std::nullopt;
}

// This is a render-only state, not a new camera publication. Mesh/cel changes,
// reflections changing sign, singular or sheared animated transforms and
// camera cuts are discrete boundaries. They keep their exact source picture;
// no synthetic pose is invented by matching projected screen vertices.
inline std::optional<scene_source::Qmap> evaluate_instance(const scene_source::Qmap &a,
        const scene_source::Qmap &b,double alpha,SampleCache *cameras=nullptr) noexcept {
    if (!std::isfinite(alpha) || alpha<0 || alpha>1 || !a.version ||
        a.version!=b.version || a.kind!=b.kind || a.local!=b.local ||
        !scene_source::valid(a) || !scene_source::valid(b) || a.anchor[3]!=1 || b.anchor[3]!=1)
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
    return scene_source::valid(result) ? std::optional{result} : std::nullopt;
}

} // namespace ps2::scene_camera
