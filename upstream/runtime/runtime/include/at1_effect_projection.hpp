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

inline scene_source::Vector effect_clip(const scene_source::Matrix &projector,
                                        const scene_source::Vector &point) noexcept {
    scene_source::Vector clip{};
    for(unsigned row=0;row<4;++row) {
        auto sum=projector[0][row]*point[0];sum+=projector[1][row]*point[1];
        sum+=projector[2][row]*point[2];clip[row]=sum+projector[3][row]*point[3];
    }
    return clip;
}

inline EffectProjectedPoint quantize_effect_clip(const scene_source::Vector &clip,bool fixed4) noexcept {
    if(!scene_source::finite(clip) || !(clip[3]>0))return {};
    const auto q=1.0/double(clip[3]);
    const auto x=std::trunc(double(clip[0])*q*16),y=std::trunc(double(clip[1])*q*16);
    const auto z=std::trunc(double(clip[2])*q*(fixed4 ? 16 : 1));
    if(x<0 || x>65535 || y<0 || y>65535 || !std::isfinite(z) || z<INT32_MIN || z>INT32_MAX)return {};
    return {std::uint32_t(x),std::uint32_t(y),std::uint32_t(std::int32_t(z)),clip[3],true};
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

    EffectProjectedPoint project(const scene_source::Matrix &matrix,const scene_source::Vector &point,bool fixed4) {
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
    void prepare(unsigned i,const Matrix &matrix,const Vector &a,const Vector &b,bool fixed4) noexcept {
        auto &p=points_[i];p={};
        if(!scene_source::finite(matrix) || !scene_source::finite(a) || !scene_source::finite(b))return;
        bool invariant=true;
        for(unsigned row=0;row<4;++row) {
            if(!make_row(p.rows[row],matrix,a,b,row))return;
            invariant &= p.rows[row].moving==4;
        }
        p.prepared=true;
        if(invariant) {
            Vector clip{};
            for(unsigned row=0;row<4;++row)clip[row]=p.rows[row].prefix;
            p.invariant=quantize_effect_clip(clip,fixed4);
        }
    }
    bool prepared(unsigned i) const noexcept {return points_[i].prepared;}
    bool any() const noexcept {
        for(const auto &p:points_)if(p.prepared)return true;
        return false;
    }
    EffectProjectedPoint project(unsigned i,const Vector &point,bool fixed4) const noexcept {
        const auto &p=points_[i];
        if(p.invariant)return *p.invariant;
        Vector clip{};
        for(unsigned row=0;row<4;++row)clip[row]=p.rows[row].evaluate(point);
        return quantize_effect_clip(clip,fixed4);
    }
};

} // namespace ps2::screen_source
