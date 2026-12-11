#pragma once

#include "at1_scene_source.hpp"
#include <bit>
#include <limits>
#include <optional>

namespace ps2::screen_source {

// Exact host projection, independent of material, texture and lifetime.
// Retain W for the original integer-W texture convention.
struct EffectProjectedPoint {
    std::uint32_t x{},y{},z{};
    float w{};
    bool valid{};
    bool operator==(const EffectProjectedPoint &) const = default;
};

inline float effect_clip_row(const scene_source::Matrix &projector,
                              const scene_source::Vector &point,unsigned row) noexcept {
    auto sum=projector[0][row]*point[0];sum+=projector[1][row]*point[1];
    sum+=projector[2][row]*point[2];return sum+projector[3][row]*point[3];
}

inline scene_source::Vector effect_clip(const scene_source::Matrix &projector,
                                        const scene_source::Vector &point) noexcept {
    scene_source::Vector clip{};
    for(unsigned row=0;row<4;++row)clip[row]=effect_clip_row(projector,point,row);
    return clip;
}

inline EffectProjectedPoint quantize_effect_clip(const scene_source::Vector &clip,bool fixed4,
                                                  double reciprocal=0.) noexcept {
    if(!scene_source::finite(clip) || !(clip[3]>0))return {};
    const auto q=reciprocal>0. ? reciprocal : 1.0/double(clip[3]);
    const auto x=std::trunc(double(clip[0])*q*16),y=std::trunc(double(clip[1])*q*16);
    const auto z=std::trunc(double(clip[2])*q*(fixed4 ? 16 : 1));
    if(x<0 || x>65535 || y<0 || y>65535 || !std::isfinite(z) || z<INT32_MIN || z>INT32_MAX)return {};
    return {std::uint32_t(x),std::uint32_t(y),std::uint32_t(std::int32_t(z)),clip[3],true};
}

// Bounding volume of the original homogeneous local points. It is
// independent of the sampled camera. The render owner can certify a whole
// group of triangles with one projector application to this interval.
struct EffectLocalBounds {
    scene_source::Vector lo{},hi{};
    bool valid{},moving_safe{};
    static bool normal(float f) noexcept {
        const auto magnitude=std::abs(f);
        return f==0.f || (magnitude>=0x1p-32f && magnitude<=0x1p32f);
    }
    static bool motion_normal(float f) noexcept {
        return f==0.f || (std::abs(f)>=0x1p-16f && std::abs(f)<=0x1p32f);
    }
    static EffectLocalBounds make(std::span<const scene_source::Vector> points) noexcept {
        EffectLocalBounds result;
        if(points.empty())return result;
        result.lo=result.hi=points.front();result.moving_safe=true;
        for(const auto &point:points)for(unsigned i=0;i<4;++i) {
            if(!normal(point[i]))return {};
            result.moving_safe&=motion_normal(point[i]);
            result.lo[i]=std::min(result.lo[i],point[i]);
            result.hi[i]=std::max(result.hi[i],point[i]);
        }
        result.valid=true;return result;
    }
    void include(const EffectLocalBounds &other) noexcept {
        if(!valid || !other.valid) {valid=false;return;}
        moving_safe&=other.moving_safe;
        for(unsigned i=0;i<4;++i) {lo[i]=std::min(lo[i],other.lo[i]);hi[i]=std::max(hi[i],other.hi[i]);}
    }
    // Output is a conservative interval in raw 12.4 units. Require every
    // point to stay in the canonical projection's valid domain: the old
    // whole-primitive fallback and camera receipt must never be needed.
    std::optional<std::array<double,4>> project(const scene_source::Matrix &m,bool fixed4,bool moving=false) const noexcept {
        if(!valid || (moving && !moving_safe))return {};
        std::array<double,4> lower{},upper{};
        for(unsigned row=0;row<4;++row) {
            double magnitude=0.;
            for(unsigned col=0;col<4;++col) {
                if(!(moving ? motion_normal(m[col][row]) : normal(m[col][row])))return {};
                const auto a=double(m[col][row])*lo[col],b=double(m[col][row])*hi[col];
                lower[row]+=std::min(a,b);upper[row]+=std::max(a,b);
                magnitude+=std::max(std::abs(a),std::abs(b));
            }
            // Four products and three ordered sums. This outward error
            // exceeds their binary32 rounding errors, and the inputs'
            // exponent restriction excludes subnormal nonzero results.
            const auto error=magnitude*0x1p-20+0x1p-90;
            lower[row]-=error;upper[row]+=error;
        }
        if(!(lower[3]>0.) || lower[0]<0. || lower[1]<0. ||
           std::max(std::abs(lower[2]),std::abs(upper[2]))*(fixed4 ? 16. : 1.)/lower[3]>=2147483647.)return {};
        const auto x0=16.*lower[0]/upper[3],y0=16.*lower[1]/upper[3];
        const auto x1=16.*upper[0]/lower[3],y1=16.*upper[1]/lower[3];
        if(!(x1<65535. && y1<65535.))return {};
        // Truncation (including the reciprocal's exact-integer correction)
        // can put the result below the real quotient by one code.
        return std::array{x0-1.,y0-1.,x1+1.,y1+1.};
    }
};

// Reconstruct the binary64 reciprocal of a positive normal binary32
// denominator. The 77-bit numerator 2^76 is divided in two 64-bit steps.
// Each projected coordinate then shares this exact 53-bit significand.
inline std::uint64_t effect_reciprocal_significand(std::uint32_t mantissa) noexcept {
    constexpr auto numerator=1ull<<52;
    const auto tail=(numerator%mantissa)<<24;
    auto q=((numerator/mantissa)<<24)+tail/mantissa;
    const auto rem=tail%mantissa;
    if(rem*2>mantissa || (rem*2==mantissa && (q&1)))++q;
    return q;
}

// Exact truncation of the original rounded binary64 reciprocal/product of
// two normal binary32 operands, including nonintegral values adjacent to
// a large integer. Multiplication forms a 77-bit product in two limbs,
// rounds its significand ties-to-even, and applies the binary exponent.
// The caller certifies the positive result fits the signed integer domain.
inline std::uint32_t effect_ratio_code(float x,float w,unsigned fraction) noexcept {
    const auto a=std::bit_cast<std::uint32_t>(std::abs(x));
    const auto b=std::bit_cast<std::uint32_t>(w);
    if(!a)return 0;
    const auto mx=(a&0x7fffffu)|0x800000u,mw=(b&0x7fffffu)|0x800000u;
    const auto scale=int(a>>23)-int(b>>23)+int(fraction);
    if(mw==0x800000u) {
        const auto shift=scale-23;
        if(shift<=-32)return 0;
        return shift<0 ? mx>>(-shift) : mx<<shift;
    }
    const auto r=effect_reciprocal_significand(mw);
    const std::uint64_t bottom=(r&0xffffffffull)*mx,top=(r>>32)*mx;
    const std::uint64_t low=bottom+(top<<32),high=(top>>32)+std::uint64_t(low<bottom);
    const unsigned drop=high>=4096 ? 24u : 23u;
    auto sig=(low>>drop)|(high<<(64-drop));
    const auto rem=low&((1ull<<drop)-1),half=1ull<<(drop-1);
    if(rem>half || (rem==half && (sig&1)))++sig;
    const auto shift=scale-76+int(drop);
    if(shift<=-64)return 0;
    return std::uint32_t(shift<0 ? sig>>(-shift) : sig<<shift);
}

// A rational GPU key pair uses a common positive homogeneous weight for
// each endpoint. Keep a full 32-bit weighted numerator instead of rounding
// the projected endpoint to its authored 12.4 code before interpolation.
struct EffectPerspectiveKeys {
    struct Point {
        std::array<std::uint32_t,4> numerator{}; // X0,Y0,X1,Y1
        std::uint32_t weights{}; // two positive uint16 denominators
        bool operator==(const Point &) const = default;
    };
    std::array<Point,4> points{};
    bool operator==(const EffectPerspectiveKeys &) const = default;
};

inline std::uint32_t effect_rational_component(std::uint32_t a,std::uint32_t b,std::uint32_t weights,
                                                std::uint32_t phase) noexcept {
    const auto left=65536u-phase;
    const auto denominator=(weights&65535u)*left+(weights>>16u)*phase;
    return std::uint32_t((std::uint64_t(a)*left+std::uint64_t(b)*phase)/denominator);
}

// Consecutive ribbon/strip triangles share their actual homogeneous points.
// Cache the pure projection including division and quantization, rather than
// the effect owner: color, UV, generation and material can differ at a shared
// point. The small render-local working set has no heap allocation or lease.
class EffectPointCache {
    using MatrixBits=std::array<std::uint32_t,16>;
    using PointBits=std::array<std::uint32_t,4>;
    struct Point {
        PointBits key{};
        EffectProjectedPoint value;
        bool fixed4{};
    };
    struct Group {
        MatrixBits key{};
        std::array<Point,8> points{};
        unsigned count{},next{};
    };
    std::array<Group,4> groups_{};
    unsigned groups{},next_group{},last_group{};
    std::uint64_t computed_{},reused_{};
public:
    void reset() noexcept {groups=next_group=last_group=0;computed_=reused_=0;}
    std::uint64_t computed() const noexcept {return computed_;}
    std::uint64_t reused() const noexcept {return reused_;}

    unsigned select(const scene_source::Matrix &matrix) {
        const auto key=std::bit_cast<MatrixBits>(matrix);
        auto at=last_group;
        if(!groups || groups_[at].key!=key) {
            for(at=0;at<groups;++at)if(groups_[at].key==key)break;
            if(at==groups) {
                at=next_group;auto &entry=groups_[at];
                entry.key=key;entry.count=entry.next=0;
                if(groups<groups_.size())++groups;
                next_group=(next_group+1)%groups_.size();
            }
            last_group=at;
        }
        return at;
    }

    // One matrix selection for the complete triangle/quad unless a vertex
    // actually owns a different projector. The selected index is local to
    // that immediate sampling loop, not an external lifetime token.
    EffectProjectedPoint project(unsigned at,const scene_source::Matrix &matrix,
                                 const scene_source::Vector &point,bool fixed4) {
        auto &group=groups_[at];
        const auto point_key=std::bit_cast<PointBits>(point);
        for(unsigned i=0;i<group.count;++i) {
            const auto &entry=group.points[i];
            if(entry.key==point_key && entry.fixed4==fixed4) {
                ++reused_;return entry.value;
            }
        }
        const auto value=quantize_effect_clip(effect_clip(matrix,point),fixed4);
        group.points[group.next]={point_key,value,fixed4};
        if(group.count<group.points.size())++group.count;
        group.next=(group.next+1)%group.points.size();
        ++computed_;return value;
    }
    EffectProjectedPoint project(const scene_source::Matrix &matrix,const scene_source::Vector &point,bool fixed4) {
        return project(select(matrix),matrix,point,fixed4);
    }
};

// A stronger interval certificate for dyadic operands. If every original
// point lerp, matrix product and ordered sum fits the binary32 significand
// budget on a given phase lattice, the clip rows can be emitted directly
// from integer coefficients. This is not a floating-point approximation:
// cancellation, exponent alignment and all partial sums are bounded before
// admitting a row. A phase outside the lattice uses the original evaluator.
class EffectPhaseProjection {
    static constexpr std::int64_t limit=(1ll<<24)-1;
    struct Number {std::int64_t value{};int exponent{};};
    struct Pair {std::int64_t a{},b{};int exponent{};};
    struct Row {std::int32_t start{},delta{};float unit{};};
    std::array<Row,4> rows_{};
    unsigned bits_{};
    double reciprocal_{};

    static Number number(float f) noexcept {
        const auto bits=std::bit_cast<std::uint32_t>(f);
        const auto exp=(bits>>23)&255u;
        auto mantissa=(bits&0x7fffffu)|(exp ? 0x800000u : 0u);
        if(!mantissa)return {};
        const auto zeros=std::countr_zero(mantissa);
        mantissa>>=zeros;
        return {bits>>31 ? -std::int64_t(mantissa) : std::int64_t(mantissa),
            (exp ? int(exp)-150 : -149)+int(zeros)};
    }
    static bool align(std::int64_t &n,int from,int to) noexcept {
        if(!n)return true;
        const auto shift=from-to;
        if(shift<0 || shift>23 || std::abs(n)>limit/(1ll<<shift))return false;
        n*=1ll<<shift;
        return true;
    }
    static bool pair(float a,float b,Pair &out) noexcept {
        const auto x=number(a),y=number(b);
        const auto e=!x.value ? y.exponent : !y.value ? x.exponent : std::min(x.exponent,y.exponent);
        out={x.value,y.value,e};
        return align(out.a,x.exponent,e) && align(out.b,y.exponent,e);
    }
    static bool constrain(unsigned &bits,std::int64_t bound,int exponent,bool moving) noexcept {
        if(!bound)return true;
        if(bound>limit || exponent<-126 || exponent>103)return false;
        if(moving) {
            // Require even the smallest lattice unit to remain normal and
            // all original arithmetic intermediates to be exactly stored.
            bits=std::min(bits,unsigned(exponent+126));
            while(bits && bound>limit/(1ll<<bits))--bits;
        }
        return true;
    }
public:
    bool prepare(const scene_source::Matrix &m,const scene_source::Vector &a,
                 const scene_source::Vector &b) noexcept {
        bits_=0;reciprocal_=0.;
        if(!scene_source::finite(m) || !scene_source::finite(a) || !scene_source::finite(b))return false;
        std::array<Pair,4> inputs{},rows{};
        unsigned bits=16;
        for(unsigned i=0;i<4;++i) {
            auto &p=inputs[i];
            if(!pair(a[i],b[i],p))return false;
            const auto moving=p.a!=p.b;
            // Both t*b+(1-t)*a and a+t*(b-a), as used by std::lerp,
            // are exact under this bound. A constant lerp is exact.
            const auto bound=moving ? std::abs(p.a)+std::abs(p.b) : std::abs(p.a);
            if(!constrain(bits,bound,p.exponent,moving))return false;
        }
        std::array<bool,4> moving_rows{};
        for(unsigned row=0;row<4;++row) {
            std::array<Pair,4> terms{};
            int exponent=std::numeric_limits<int>::max();
            bool moving=false;
            for(unsigned col=0;col<4;++col) {
                const auto c=number(m[col][row]);
                const auto &p=inputs[col];
                auto &t=terms[col];
                t={p.a*c.value,p.b*c.value,p.exponent+c.exponent};
                if(!t.a && !t.b)continue;
                exponent=std::min(exponent,t.exponent);
                moving|=t.a!=t.b;
            }
            if(exponent==std::numeric_limits<int>::max())continue;
            std::int64_t bound{},from{},to{};
            for(auto &t:terms) {
                if(!align(t.a,t.exponent,exponent) || !align(t.b,t.exponent,exponent))return false;
                bound+=std::max(std::abs(t.a),std::abs(t.b));
                from+=t.a;to+=t.b;
            }
            // Even when the moving terms cancel in the final row, every
            // product and partial sum must fit the precision budget.
            if(!constrain(bits,bound,exponent,moving))return false;
            rows[row]={from,to,exponent};
            moving_rows[row]=moving;
        }
        if(!bits)return false;
        const auto scale=1ll<<bits;
        for(unsigned row=0;row<4;++row) {
            const auto &r=rows[row];
            auto &out=rows_[row];
            if(moving_rows[row])out={std::int32_t(r.a*scale),std::int32_t(r.b-r.a),
                std::ldexp(1.f,r.exponent-int(bits))};
            else out={std::int32_t(r.a),0,std::ldexp(1.f,r.exponent)};
        }
        bits_=bits;
        if(!rows_[3].delta) {
            const auto w=float(rows_[3].start)*rows_[3].unit;
            if(w>0.f && std::isfinite(w))reciprocal_=1.0/double(w);
        }
        return true;
    }

    bool prepared() const noexcept {return bits_!=0;}
    unsigned bits() const noexcept {return bits_;}
    std::optional<EffectProjectedPoint> project(float phase,bool fixed4) const noexcept {
        if(!bits_ || !(phase>=0.f && phase<=1.f))return {};
        const auto scaled=phase*float(1u<<bits_);
        if(std::trunc(scaled)!=scaled)return {};
        const auto q=std::int64_t(scaled);
        scene_source::Vector clip{};
        for(unsigned i=0;i<4;++i) {
            const auto &r=rows_[i];
            // The interval proof bounds this signed integer and its scaled
            // float representation, not just the two endpoint values.
            clip[i]=float(std::int64_t(r.start)+std::int64_t(r.delta)*q)*r.unit;
        }
        return quantize_effect_clip(clip,fixed4,reciprocal_);
    }
};

// Prepare the original operation sequence for an interval with a stable
// projector. Invariant rows are computed once. A row with one moving term
// retains its exact prefix and each following addition: no reassociation,
// screen-space approximation, or assumption of constant perspective W.
class EffectProjectionProgram {
    using Matrix=scene_source::Matrix;
    using Vector=scene_source::Vector;
    struct Row {
        float prefix{},coefficient{};
        std::array<float,3> suffix{};
        unsigned moving=4,count{};
        float evaluate(const Vector &point) const noexcept {
            if(moving==4)return prefix;
            auto value=coefficient*point[moving];
            if(moving)value=prefix+value;
            for(unsigned i=0;i<count;++i)value+=suffix[i];
            return value;
        }
    };
    struct PointProgram {
        std::array<Row,4> rows{};
        bool prepared{};
        std::optional<EffectProjectedPoint> invariant;
        EffectPhaseProjection phase;
        double reciprocal{};
    };
    std::array<PointProgram,4> points_{};

    static bool make_row(Row &out,const Matrix &matrix,const Vector &a,const Vector &b,unsigned row) noexcept {
        std::array<float,4> terms{};
        unsigned moving=4;
        for(unsigned col=0;col<4;++col) {
            const auto m=matrix[col][row];
            // For a zero coefficient, the sign of a zero product can differ
            // during the interval. That affects only the sign of exact zero,
            // never a quantized integer coordinate or a positive W.
            if(m!=0.f && a[col]!=b[col]) {
                if(moving!=4)return false;
                moving=col;out.coefficient=m;
            } else terms[col]=m*a[col];
        }
        out.moving=moving;
        if(moving==4) {
            auto sum=terms[0];sum+=terms[1];sum+=terms[2];out.prefix=sum+terms[3];
        } else {
            if(moving) {
                out.prefix=terms[0];
                for(unsigned col=1;col<moving;++col)out.prefix+=terms[col];
            }
            for(unsigned col=moving+1;col<4;++col)out.suffix[out.count++]=terms[col];
        }
        return true;
    }
public:
    // The source has already validated its matrix/positions. Reject a
    // nonfinite input here as well; a dense row keeps the general projector.
    void prepare(unsigned i,const Matrix &matrix,const Vector &a,const Vector &b,bool fixed4,
                 bool prepare_phase=true) noexcept {
        auto &p=points_[i];p={};
        if(!scene_source::finite(matrix) || !scene_source::finite(a) || !scene_source::finite(b))return;
        if(prepare_phase)p.phase.prepare(matrix,a,b);
        bool invariant=true;
        for(unsigned row=0;row<4;++row) {
            if(!make_row(p.rows[row],matrix,a,b,row))return;
            invariant &= p.rows[row].moving==4;
        }
        p.prepared=true;
        if(p.rows[3].moving==4 && p.rows[3].prefix>0.f && std::isfinite(p.rows[3].prefix))
            p.reciprocal=1.0/double(p.rows[3].prefix);
        if(invariant) {
            Vector clip{};
            for(unsigned row=0;row<4;++row)clip[row]=p.rows[row].prefix;
            p.invariant=quantize_effect_clip(clip,fixed4);
        }
    }
    void prepare_phase(unsigned i,const Matrix &matrix,const Vector &a,const Vector &b) noexcept {
        points_[i].phase.prepare(matrix,a,b);
    }
    bool prepared(unsigned i) const noexcept {return points_[i].prepared;}
    std::optional<EffectProjectedPoint> at_phase(unsigned i,float phase,bool fixed4) const noexcept {
        return points_[i].phase.project(phase,fixed4);
    }
    bool any() const noexcept {
        for(const auto &p:points_)if(p.prepared || p.phase.prepared())return true;
        return false;
    }
    EffectProjectedPoint project(unsigned i,const Vector &point,bool fixed4) const noexcept {
        const auto &p=points_[i];
        if(p.invariant)return *p.invariant;
        Vector clip{};
        for(unsigned row=0;row<4;++row)clip[row]=p.rows[row].evaluate(point);
        return quantize_effect_clip(clip,fixed4,p.reciprocal);
    }
};

} // namespace ps2::screen_source
