#pragma once

#include "at1_model_collection.hpp"
#include "at1_scene_visibility.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/vu.hpp"
#include "source_memory_revision.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ps2::at1_model_transform {

using Vector = std::array<std::uint32_t,4>;
using Matrix = std::array<Vector,4>;
constexpr std::uint32_t one=0x3f800000u;
constexpr Matrix identity{{{one,0,0,0},{0,one,0,0},{0,0,one,0},{0,0,0,one}}};

inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::model_bounds;
    struct Span {unsigned begin,end,hash;};
    constexpr Span spans[]{
        {0x12e070,0x12e1f8,0x740e3494},{0x14f4bc,0x14f7c4,0x4443d8d3},
        {0x14fccc,0x14fd2c,0x826fe48a},{0x151898,0x151a3c,0xb868a1b5},
        {0x341ec0,0x342200,0xbe22caea},{0x592da0,0x592db8,0xef94b8bc},
        {0x8c8940,0x8c8950,0xcddc65b1},{0xa76ef8,0xa76f04,0x99fe6c79},
    };
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[&] {
        for(const auto &[begin,end,witness]:spans) {
            unsigned hash=2166136261u;
            for(unsigned address=begin;address<end;++address)hash=(hash^PS2_RAM[address])*16777619u;
            if(hash!=witness)return false;
        }
        return true;
    }))throw std::runtime_error("Model bounds source changed");
}

template<class Value> inline Value read_aligned(unsigned address) {
    const auto offset=ram_address::offset(address)&~15u;
    if(offset>kRamSize-sizeof(Value))throw std::runtime_error("Invalid source model transform address");
    Value value;
    std::memcpy(&value,PS2_RAM+offset,sizeof value);
    return value;
}

inline Vector transform(const Matrix &matrix,const Vector &vector) {
    using namespace vu::v4;
    u32x4 invalid{};
    auto lanes=mul(std::bit_cast<u32x4>(matrix[0]),splat(vector[0]),invalid);
    for(unsigned column=1;column<matrix.size();++column)
        lanes=madd(lanes,std::bit_cast<u32x4>(matrix[column]),splat(vector[column]),invalid);
    if(!tops(invalid))return std::bit_cast<Vector>(lanes);

    Vector result;
    for(unsigned lane=0;lane<result.size();++lane) {
        auto value=fp::mul(matrix[0][lane],vector[0]);
        for(unsigned column=1;column<matrix.size();++column)
            value=fp::add(value,fp::mul(matrix[column][lane],vector[column]));
        result[lane]=value;
    }
    return result;
}

inline Matrix compose(const Matrix &left,const Matrix &right) {
    return {transform(left,right[0]),transform(left,right[1]),transform(left,right[2]),transform(left,right[3])};
}

inline void write_changed(unsigned address,const Matrix &matrix) {
    const auto previous=read_aligned<Matrix>(address);
    for(unsigned column=0;column<matrix.size();++column)
        if(previous[column]!=matrix[column])
            for(unsigned lane=0;lane<matrix[column].size();++lane)
                st32((address&~15u)+16*column+4*lane,matrix[column][lane]);
}

inline std::uint32_t normalize(std::uint32_t angle,unsigned &status,int *budget=nullptr) {
    const auto turn=ld32(0xa76efc);
    const auto minimum=fp::key(ld32(0xa76ef8));
    const auto maximum=fp::key(ld32(0xa76f00));
    if(budget)*budget-=16;
    if(fp::key(angle)<minimum) {
        if(budget)*budget-=4;
        do {
            const auto next=fp::ee::add(status,angle,turn);
            if(next==angle)throw std::runtime_error("Source model rotation cannot be reduced");
            angle=next;
            if(budget)*budget-=4;
        } while(fp::key(angle)<minimum);
    }
    if(fp::key(angle)>maximum) {
        if(budget)*budget-=4;
        do {
            const auto next=fp::ee::sub(status,angle,turn);
            if(next==angle)throw std::runtime_error("Source model rotation cannot be reduced");
            angle=next;
            if(budget)*budget-=4;
        } while(fp::key(angle)>maximum);
    }
    return angle;
}

// The game's polynomial evaluates cos(theta) as sin(pi/2 - |theta|).
// Its complementary root supplies the sine with the authored input sign.
inline std::pair<std::uint32_t,std::uint32_t> sin_cos(std::uint32_t angle,unsigned &status) {
    const auto negative=fp::key(angle)<0;
    constexpr unsigned quarter_turn=0x3fc90fdbu;
    const auto x=negative ? fp::ee::add(status,quarter_turn,angle) : fp::ee::sub(status,quarter_turn,angle);
    const auto square=fp::mul(x,x);
    auto cosine=x;
    const auto coefficients=read_aligned<Vector>(0x8c8940);
    // Keep the source's product grouping, including each rounded x^n term.
    for(unsigned term=0;term<coefficients.size();++term) {
        auto contribution=fp::mul(coefficients[3-term],x);
        for(unsigned i=0;i<=term;++i)contribution=fp::mul(contribution,square);
        cosine=fp::add(cosine,contribution);
    }
    const auto sine=fp::sqrt(fp::sub(one,fp::mul(cosine,cosine)));
    return {negative ? fp::sub(0,sine) : sine,cosine};
}

inline Matrix local_matrix(unsigned address,unsigned &status,int &credit) {
    constexpr unsigned offset=64;
    if(!ld32(address+180))return read_aligned<Matrix>(address+offset);

    const auto scales=read_aligned<Vector>(address+160);
    const auto translations=read_aligned<Vector>(address+128);
    auto local=identity;
    for(unsigned lane=0;lane<3;++lane)local[lane][lane]=scales[lane];
    auto euler=read_aligned<Vector>(address+144);
    for(unsigned axis=0;axis<3;++axis) {
        const auto angle=normalize(euler[axis],status);
        if(angle!=euler[axis])st32(address+144+4*axis,angle);
        euler[axis]=angle;
    }
    for(const unsigned axis:{2u,0u,1u}) {
        if(!fp::key(euler[axis]))continue;
        const auto [sine,cosine]=sin_cos(euler[axis],status);
        const auto first=(axis+1)%3,second=(axis+2)%3;
        auto rotation=identity;
        rotation[first][first]=rotation[second][second]=cosine;
        rotation[first][second]=sine;
        rotation[second][first]=fp::sub(0,sine);
        local=compose(rotation,local);
        credit+=78;
    }
    for(unsigned lane=0;lane<3;++lane)local[3][lane]=fp::add(local[3][lane],translations[lane]);
    write_changed(address+offset,local);
    st32(address+180,0);
    credit+=82;
    return local;
}

// Hrchy still reads the resolved world matrix through a link installed at
// model load. Keep that value at the real consumer boundary, writing only
// columns that changed. Local inputs and attachments remain game-owned.
struct WorldTransform {
    Matrix matrix;
    std::uint32_t root_w;
};

inline WorldTransform resolve(unsigned address,unsigned &status,int &credit,unsigned depth=0) {
    if(depth>=128 || ram_address::offset(address)>kRamSize-184)
        throw std::runtime_error("Invalid source model attachment chain");
    const auto local=local_matrix(address,status,credit);
    const auto parent=ld32(address+176);
    if(parent) {
        const auto attached=resolve(parent,status,credit,depth+1);
        const auto world=compose(attached.matrix,local);
        write_changed(address,world);
        credit+=48;
        return {world,attached.root_w};
    }
    write_changed(address,local);
    credit+=25;
    return {local,local[3][3]};
}

struct Projection {
    bool visible{};
    Vector depth_row{};
    std::uint32_t first_depth{};
};

inline bool crosses_axis(std::int32_t lo,std::int32_t hi,std::int32_t first,std::int32_t last) {
    return lo<first ? first<hi : (last<hi ? lo<last : true);
}

inline std::uint32_t dot(const Vector &row,const Vector &point) {
    auto value=fp::mul(row[0],point[0]);
    for(unsigned lane=1;lane<row.size();++lane)value=fp::add(value,fp::mul(row[lane],point[lane]));
    return value;
}

inline Projection admit(unsigned object,const at1_model_collection::Bounds &authored,float x_scale,bool apron,
                        bool need_depth,unsigned &status,int &credit) {
    constexpr unsigned context=0xc26870;
    const auto resolved=resolve(object+320,status,credit);
    const auto &world=resolved.matrix;
    const auto camera=read_aligned<Matrix>(context+192);
    Projection result;
    credit+=53;
    if(ld32(object+288)) {
        result.visible=true;
        if(need_depth) {
            const Vector camera_depth{camera[0][3],camera[1][3],camera[2][3],camera[3][3]};
            for(unsigned column=0;column<world.size();++column)result.depth_row[column]=dot(camera_depth,world[column]);
            result.first_depth=dot(result.depth_row,authored.lower);
        }
        return result;
    }

    const auto projection=compose(camera,world);
    for(unsigned column=0;column<world.size();++column)result.depth_row[column]=projection[column][3];
    const auto custom=ld32(object+304);
    const auto far_limit=ld32(custom ? custom+36 : context+456);
    at1_scene_visibility::Bounds bounds{
        std::numeric_limits<std::int32_t>::max(),std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max(),std::numeric_limits<std::int32_t>::min()};
    unsigned far_count=0,behind_count=0;
    for(unsigned index=0;index<8;++index) {
        const auto point=transform(projection,authored.corner(index));
        if(!index)result.first_depth=point[3];
        const auto inverse_w=fp::div(one,point[3]).value;
        const auto x=fp::mul(point[0],inverse_w),y=fp::mul(point[1],inverse_w);
        const auto sx=fp::to_fixed(x,4),sy=fp::to_fixed(y,4),w=fp::to_fixed(point[3],0);
        const auto px=std::bit_cast<std::int32_t>(sx),py=std::bit_cast<std::int32_t>(sy);
        const auto depth=fp::key(fp::cvt_s_w(w));
        const bool front=!apron || fp::key(point[3])>0;
        const bool within_far=depth<=fp::key(far_limit);
        const bool within_apron=apron && at1_scene_visibility::overlaps_apron(px,px,py,py,x_scale);
        // The classic early accept observes positive projected X/Y/Z and
        // strictly positive subtraction on both sides, including the W lane.
        // Evaluate it only when its answer can change the admission decision.
        const auto classic_inside=[&] {
            return fp::key(fp::sub(x,0x44d80000u))>0 && fp::key(fp::sub(y,0x44e40000u))>0 &&
                   fp::key(fp::sub(0x45140000u,x))>0 && fp::key(fp::sub(0x450e0000u,y))>0 &&
                   fp::key(fp::mul(point[2],inverse_w))>0 && fp::key(fp::sub(point[3],resolved.root_w))>0;
        };
        credit+=32;
        const bool admit_corner=apron ? within_apron && (within_far || (!custom && classic_inside())) :
            classic_inside() && (!custom || within_far);
        if(front && admit_corner) {
            result.visible=true;
            credit+=custom ? 11 : 5;
            return result;
        }
        far_count+=unsigned(!within_far);
        const bool behind=!front || std::bit_cast<std::int32_t>(w)<0;
        behind_count+=unsigned(behind);
        const auto bx=behind ? std::bit_cast<std::int32_t>(65536u-sx) : px;
        const auto by=behind ? std::bit_cast<std::int32_t>(65536u-sy) : py;
        bounds.xmin=std::min(bounds.xmin,bx);
        bounds.xmax=std::max(bounds.xmax,bx);
        bounds.ymin=std::min(bounds.ymin,by);
        bounds.ymax=std::max(bounds.ymax,by);
        credit+=17+unsigned(custom)+7*unsigned(behind);
    }

    credit+=6;
    if(far_count==8 || behind_count==8)return result;
    credit+=144;
    if(apron)result.visible=at1_scene_visibility::overlaps_apron(bounds.xmin,bounds.xmax,bounds.ymin,bounds.ymax,x_scale);
    else result.visible=crosses_axis(bounds.xmin,bounds.xmax,27648,37888) &&
                         crosses_axis(bounds.ymin,bounds.ymax,29184,36352);
    return result;
}

}
