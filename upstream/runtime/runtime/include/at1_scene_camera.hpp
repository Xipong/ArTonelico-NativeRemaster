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

struct QmapEnvelope {
    // Conservative swept bounds in the original GS pixel chart, before
    // XYOFFSET and the native drawable correction. Not a visibility test.
    std::array<double,2> lo{}, hi{};
    bool flat_depth{};
    double affine_depth_hi{}; // raw XYZF depth upper bound, absent on perspective path
};

namespace detail {
inline std::optional<QmapEnvelope> field_affine_qmap_envelope(const scene_source::Qmap &a,
                                                               const scene_source::Qmap &b) noexcept {
    const auto &p=a.camera.projection, &q=b.camera.projection;
    // Retail field context +144 (0x198DA0): W is the constant 1024.
    // The pose builders change the XYZ diagonal; shake can change the
    // translation. A different W row or an off-diagonal term is not this chart.
    constexpr double w=1024;
    constexpr Vector w_row{0,0,0,1};
    if (p[0][3]!=0 || p[1][3]!=0 || p[2][3]!=0 || p[3][3]!=w) return {};
    for (const auto *projection:{&p,&q}) {
        const auto zoom=(*projection)[0][0];
        if (!(zoom>0) || (*projection)[1][1]!=zoom || (*projection)[2][2]!=-zoom) return {};
    }
    for (unsigned axis=0;axis<3;++axis)
        for (unsigned j=0;j<3;++j)
            if (j!=axis && p[j][axis]!=0) return {};
    for (const auto *camera:{&a.camera,&b.camera})
        for (unsigned j=0;j<4;++j)
            if (camera->view[j][3]!=w_row[j]) return {};

    const auto qa=quaternion(a.camera.axes), qb=quaternion(b.camera.axes);
    const auto sign=dot(qa,qb,4)<0 ? -1.0 : 1.0;
    double chord2=0, start2=0, end2=0;
    std::array<double,3> start{}, end{};
    double scale=1;
    for (unsigned j=0;j<4;++j) {
        const double d=double(qa[j])-sign*qb[j];
        chord2+=d*d;
    }
    for (unsigned j=0;j<3;++j) {
        start[j]=double(a.anchor[j])-a.camera.eye[j];
        end[j]=double(a.anchor[j])-b.camera.eye[j];
        start2+=start[j]*start[j];
        end2+=end[j]*end[j];
        scale+=std::abs(double(a.anchor[j]))+std::max(std::abs(double(a.camera.eye[j])),std::abs(double(b.camera.eye[j])));
    }
    // Shortest-path NLERP stays on the endpoint arc. Twice the quaternion
    // chord bounds the rotation operator's distance from A (including tiny
    // rotations for which 1-dot(qA,qB)^2 can round to zero).
    // Relative eye/anchor translation is affine, so its norm is bounded by
    // the larger endpoint norm; its signed projection on A's axes is linear.
    const double swing=2*std::sqrt(chord2)*std::sqrt(std::max(start2,end2));
    const auto axes=basis(qa);
    constexpr double roundoff=128*std::numeric_limits<float>::epsilon();
    constexpr double finite_headroom=std::numeric_limits<float>::max()/16.0;
    QmapEnvelope result{{INFINITY,INFINITY},{-INFINITY,-INFINITY},true};
    for (unsigned axis=0;axis<3;++axis) {
        const auto bias_a=axis==2 ? 0.f : a.camera.bias_zoom[axis];
        const auto bias_b=axis==2 ? 0.f : b.camera.bias_zoom[axis];
        double from=bias_a, to=bias_b;
        for (unsigned j=0;j<3;++j) {
            from+=double(axes[axis][j])*start[j];
            to+=double(axes[axis][j])*end[j];
        }
        auto lo=std::min(from,to)-swing;
        auto hi=std::max(from,to)+swing;
        auto anchor_mag=scale+std::max(std::abs(bias_a),std::abs(bias_b));
        // Exact/held source poses keep the captured view, not the rebuilt
        // quaternion matrix. Include those products in the same interval.
        for (const auto *camera:{&a.camera,&b.camera}) {
            double value=0, magnitude=0;
            for (unsigned j=0;j<4;++j) {
                const auto term=double(camera->view[j][axis])*a.anchor[j];
                value+=term;
                magnitude+=std::abs(term);
            }
            lo=std::min(lo,value); hi=std::max(hi,value);
            anchor_mag=std::max(anchor_mag,magnitude);
        }
        const auto coeff=std::minmax(p[axis][axis],q[axis][axis]);
        const auto max_coeff=std::max(std::abs(coeff.first),std::abs(coeff.second));
        const double translation=p[3][axis]; // unchanged by compatible()
        if (anchor_mag>=finite_headroom || max_coeff>=finite_headroom) return {};
        for (const auto &local:a.local) {
            if (local[3]!=1) return {};
            double shift=0, magnitude=0;
            for (unsigned j=0;j<3;++j) {
                const double basis_lane=a.billboard[j][axis];
                const auto term=basis_lane*local[j];
                shift+=term;
                // Also cover P*basis before multiplying by the local corner.
                magnitude+=std::max(std::abs(term),std::abs(basis_lane));
                if (axis==2 && basis_lane!=0 && local[j]!=a.local.front()[j]) result.flat_depth=false;
            }
            const auto sum_abs=max_coeff*(anchor_mag+magnitude)+std::abs(translation);
            if (!(sum_abs<finite_headroom)) return {};
            const auto absolute_lo=lo+shift, absolute_hi=hi+shift;
            const auto products={coeff.first*absolute_lo,coeff.first*absolute_hi,
                                 coeff.second*absolute_lo,coeff.second*absolute_hi};
            // Account for float error in camera reconstruction and both WGSL
            // matrix products before the exact power-of-two divide. Use the
            // sum of absolute terms, not the potentially cancelled result.
            const auto pad=roundoff*(1+sum_abs/w);
            const auto low=(*std::min_element(products.begin(),products.end())+translation)/w-pad;
            const auto high=(*std::max_element(products.begin(),products.end())+translation)/w+pad;
            if (axis==2) {
                if (high>16777214.0 || low<-double(INT32_MAX)) return {};
                result.affine_depth_hi=std::max(result.affine_depth_hi,high);
            } else {
                if (low<-16777216.0 || high>16777216.0) return {};
                result.lo[axis]=std::min(result.lo[axis],low);
                result.hi[axis]=std::max(result.hi[axis],high);
            }
        }
    }
    return result;
}
} // namespace detail

inline std::optional<QmapEnvelope> qmap_envelope(const scene_source::Qmap &a,
                                                  const scene_source::Qmap &b) noexcept {
    using namespace scene_source;
    if (a.version!=qmap_version || b.version!=qmap_version || a.kind!=qmap_quad || b.kind!=qmap_quad ||
        !valid(a) || !valid(b) || a.local!=b.local || a.anchor!=b.anchor || a.billboard!=b.billboard ||
        a.anchor[3]!=1 || !compatible(a.camera,b.camera)) return {};
    for (const auto &col:a.billboard) if (col[3]!=0) return {};
    const auto &p=a.camera.projection, &q=b.camera.projection;
    if (p[2][3]!=1) return detail::field_affine_qmap_envelope(a,b);
    // The perspective chart has homogeneous W = camera Z. No guessed near
    // plane for foreign projection models. Stock camera-backed kicks
    // require VU ftoi0(W)>0 for every corner; exclude crossings over the
    // *whole* trajectory, not merely at the two source pictures.
    if (p[0][3]!=0 || p[1][3]!=0 || p[3][3]!=0) return {};
    using Range=std::array<double,2>;
    const auto product=[](Range lhs,Range rhs) -> Range {
        const auto products={lhs[0]*rhs[0],lhs[0]*rhs[1],lhs[1]*rhs[0],lhs[1]*rhs[1]};
        return {*std::min_element(products.begin(),products.end()),*std::max_element(products.begin(),products.end())};
    };
    const auto range=[](double x,double y) -> Range { return {std::min(x,y),std::max(x,y)}; };
    Vector start{}, move{};
    double scale=1;
    for (unsigned i=0;i<3;++i) {
        start[i]=a.anchor[i]-a.camera.eye[i];
        move[i]=b.camera.eye[i]-a.camera.eye[i];
        scale+=std::abs(double(a.anchor[i]))+std::max(std::abs(double(a.camera.eye[i])),std::abs(double(b.camera.eye[i])));
    }
    const auto qa=detail::quaternion(a.camera.axes), qb=detail::quaternion(b.camera.axes);
    const auto cos_half=std::min(1.0,std::abs(detail::dot(qa,qb,4)));
    // Shortest-path NLERP stays on the endpoint arc. The largest rotation
    // operator distance from A is 2*sin(angle/2); eye and bias are linear.
    const double swing=2*std::sqrt(std::max(0.0,1-cos_half*cos_half))*std::sqrt(detail::dot(start,start))
        +std::sqrt(detail::dot(move,move));
    const auto basis=detail::basis(qa);
    QmapEnvelope result{{INFINITY,INFINITY},{-INFINITY,-INFINITY},true};
    std::array<double,4> local_z{};
    for (unsigned corner=0;corner!=4;++corner) {
        const auto &local=a.local[corner];
        if (local[3]!=1) return {};
        std::array<Range,3> coordinates{};
        for (unsigned axis=0;axis!=3;++axis) {
            double position=detail::dot(basis[axis],start), offset=0, magnitude=0;
            for (unsigned i=0;i<3;++i) {
                const auto term=double(a.billboard[i][axis])*local[i];
                offset+=term; magnitude+=std::abs(term);
            }
            if (axis==2) local_z[corner]=offset;
            const auto bias=axis==2 ? Range{} : range(a.camera.bias_zoom[axis],b.camera.bias_zoom[axis]);
            const double error=64*std::numeric_limits<float>::epsilon()*(scale+magnitude+std::max(std::abs(bias[0]),std::abs(bias[1])));
            coordinates[axis]={position+offset+bias[0]-swing-error,position+offset+bias[1]+swing+error};
        }
        const auto &w=coordinates[2];
        if (!(w[0]>1.0 && w[1]<double(INT32_MAX))) return {};
        for (unsigned row=0;row!=3;++row) {
            // Factor the coefficient of Z out of the homogeneous divide
            // before interval arithmetic (e.g. the 2048 GS chart center).
            const auto x=product(range(p[0][row],q[0][row]),coordinates[0]);
            const auto y=product(range(p[1][row],q[1][row]),coordinates[1]);
            const auto d=product({x[0]+y[0]+p[3][row],x[1]+y[1]+p[3][row]}, {1/w[1],1/w[0]});
            const auto z=range(p[2][row],q[2][row]);
            const auto lo=d[0]+z[0], hi=d[1]+z[1];
            if (!std::isfinite(lo) || !std::isfinite(hi)) return {};
            if (row==2) {
                // Stock XYZF clamps negative Z and stores 24 bits. No
                // wrap, saturation, or nonrepresentable delta in this lane.
                if (hi>16777214.0 || lo<-double(INT32_MAX)) return {};
            } else {
                // Native XY can be signed. Keep it in a representable ftoi4
                // range rather than wrapping through an unsigned GS word.
                if (lo<-16777216.0 || hi>16777216.0) return {};
                result.lo[row]=std::min(result.lo[row],lo);
                result.hi[row]=std::max(result.hi[row],hi);
            }
        }
    }
    // If the source and replay use direct hardware vertex Z, this lane
    // only admits structurally constant Z under the entire sampled pose.
    result.flat_depth=p[0][2]==0 && p[1][2]==0 &&
        std::ranges::all_of(local_z,[&](double z){return z==local_z.front();});
    return result;
}
} // namespace ps2::scene_camera
