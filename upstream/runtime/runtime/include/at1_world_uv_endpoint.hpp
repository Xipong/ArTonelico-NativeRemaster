#pragma once
#include "at1_scene_source.hpp"
#include "ps2/fpu.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <span>
#include <stdexcept>

namespace ps2::scene_source {
namespace uv_endpoint {
using Words=std::array<std::uint32_t,2>;

inline float number(std::uint32_t word) {
    const auto magnitude=std::min(word&fp::kAbs,0x7f7fffffu);
    return std::bit_cast<float>((word&fp::kSign)|(magnitude>=0x00800000u ? magnitude : 0u));
}
inline float normalized(float x) {return number(std::bit_cast<std::uint32_t>(x));}
inline float reciprocal(float x) {
    return x==0.f ? std::copysign(std::numeric_limits<float>::max(),x) : 1.f/x;
}
// Each GLSL 'precise' product rounds before the next addition. Preserve that
// boundary even when this header is inlined into an FMA-enabled translation unit.
inline float mul(float a,float b) {
    volatile float rounded=a*b;
    return rounded;
}
template<unsigned N,class Columns>
inline Vector transform(const Columns &columns,const Vector &v) {
    Vector result{};
    for(unsigned row=0;row<N;++row) {
        float sum=mul(columns[0][row],v[0]);
        for(unsigned col=1;col<N;++col)sum+=mul(columns[col][row],v[col]);
        result[row]=sum;
    }
    return result;
}
inline Matrix skin_matrix(const WorldVertex &v,const WorldModelState &p) {
    Matrix m;
    for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row) {
        float sum=mul(p.blend()[0][col][row],v.local[3]);
        sum+=mul(p.blend()[1][col][row],v.normal[3]);
        sum+=mul(p.blend()[2][col][row],v.q);
        m[col][row]=sum+mul(p.blend()[3][col][row],v.uv_w);
    }
    return m;
}
inline float remaining(const WorldVertex &v) {
    return 1.f-(((v.local[3]+v.normal[3])+v.q)+v.uv_w);
}
inline Vector clip(const WorldVertex &v,const WorldModelState &p,const Matrix &model) {
    Vector position{v.local[0],v.local[1],v.local[2],1.f};
    if(p.program==5) {
        const auto original=transform<4>(model,position);
        const auto weighted=transform<4>(skin_matrix(v,p),position);
        const auto residual=remaining(v);
        for(unsigned i=0;i<3;++i)position[i]=weighted[i]+mul(original[i],residual);
        return transform<4>(p.camera,position);
    }
    Matrix combined;
    for(unsigned i=0;i<4;++i)combined[i]=transform<4>(p.camera,model[i]);
    return transform<4>(combined,position);
}
inline Basis light_basis(const Matrix &normal,const Basis &lights) {
    return {transform<3>(lights,normal[0]),transform<3>(lights,normal[1]),transform<3>(lights,normal[2])};
}
inline Matrix skin_normal(const WorldGeometry &geometry,unsigned index,const WorldModelState &p) {
    const auto &v=geometry.vertex(index);
    auto normal=p.normal_matrix();
    // The packed mesh advertises a prefix if any of its vertices carries one.
    const auto prefixes=geometry.normal_rows();
    const auto prefixed=std::ranges::any_of(prefixes,[](const auto &row){return !row.identity();});
    const auto blend=skin_matrix(v,p);
    const auto residual=remaining(v);
    for(unsigned col=0;col<3;++col)for(unsigned row=0;row<3;++row) {
        auto prior=normal[col][row];
        if(prefixed) {
            prior=mul(prior,prefixes[index].residual);
            for(unsigned joint=0;joint<4;++joint)prior+=mul(p.blend()[joint][col][row],prefixes[index].blend[joint]);
        }
        normal[col][row]=mul(prior,residual)+blend[col][row];
    }
    return normal;
}
inline Vector gloss(const WorldVertex &v,const Matrix &model,const WorldModelState &p,const Vector &eye) {
    const auto &normal=p.normal_matrix();
    const auto basis=light_basis(normal,p.lights);
    const auto raw=transform<3>(basis,v.normal);
    Vector diffuse{},toward{},square{},specular{};
    Basis normals{};
    for(unsigned col=0;col<3;++col)for(unsigned row=0;row<3;++row)normals[col][row]=normal[row][col];
    const auto local_eye=transform<3>(normals,eye),origin=transform<3>(normals,model[3]);
    for(unsigned i=0;i<3;++i) {
        diffuse[i]=std::max(raw[i],0.f);
        const float stretch=(mul(model[0][i],normals[i][0])+mul(model[1][i],normals[i][1]))
            +mul(model[2][i],normals[i][2]);
        toward[i]=(local_eye[i]-origin[i])-mul(v.local[i],stretch);
        square[i]=mul(toward[i],toward[i]);
    }
    const auto inv_distance=reciprocal(std::sqrt((square[0]+square[1])+square[2]));
    for(unsigned light=0;light<3;++light) {
        Vector r{};
        for(unsigned i=0;i<3;++i) {
            const float reflected=mul(v.normal[i],diffuse[light]+diffuse[light])-basis[i][light];
            r[i]=mul(reflected,mul(toward[i],inv_distance));
        }
        // The source adds Z,Y,X for the third light (X,Y,Z or Y,X,Z for the others).
        const auto dot=light==2 ? (r[2]+r[1])+r[0] : light==1 ? (r[1]+r[0])+r[2] : (r[0]+r[1])+r[2];
        const auto reflected=mul(dot,std::min(std::trunc(raw[light]+1.f),1.f));
        const auto power=p.coefficients[1][3];
        const auto denominator=(mul(reflected,power)-power)-reflected;
        specular[light]=std::max(-mul(reflected,reciprocal(denominator)),0.f);
    }
    const auto highlights=transform<3>(p.light_color,specular);
    const auto lighting=transform<3>(p.light_color,diffuse);
    Vector color{};
    for(unsigned i=0;i<2;++i) {
        float sum=mul(highlights[i],p.coefficients[1][i])+mul(p.light_color[3][i],p.coefficients[3][i]);
        sum+=p.coefficients[2][i];
        color[i]=std::min(sum+mul(lighting[i],p.coefficients[0][i]),255.f);
    }
    return color;
}
inline Words color(const WorldGeometry &geometry,unsigned index,const Matrix &model,
                    const WorldModelState &p,const Vector &eye) {
    const auto &v=geometry.vertex(index);
    auto rgb=v.extra;
    switch(p.program) {
    case 0: case 1: case 5: case 11: {
        const auto normal=p.program==5 ? skin_normal(geometry,index,p) : p.normal_matrix();
        auto light=transform<3>(light_basis(normal,p.lights),v.normal);
        for(unsigned i=0;i<3;++i)light[i]=std::max(light[i],0.f);
        const auto lit=transform<3>(p.light_color,light);
        for(unsigned i=0;i<2;++i)rgb[i]=mul(std::min(lit[i]+p.light_color[3][i],1.f),rgb[i]);
        break;
    }
    case 3: case 4: rgb=gloss(v,model,p,eye);break;
    case 9: case 10:
        for(unsigned i=0;i<2;++i)rgb[i]=mul(rgb[i],p.color[i]);
        break;
    }
    return {fp::to_fixed(std::bit_cast<std::uint32_t>(rgb[0]),0),fp::to_fixed(std::bit_cast<std::uint32_t>(rgb[1]),0)};
}
}

inline std::array<std::uint32_t,2> world_uv_endpoint(const WorldUvExpression &expression,
        std::optional<std::array<std::uint32_t,2>> dependency) {
    using namespace uv_endpoint;
    using Kind=WorldUvExpression::Kind;
    if(expression.kind==Kind::constant)return expression.literal_words();
    if(!expression.geometry || !expression.program || expression.vertex>=expression.geometry->count ||
       expression.geometry->count>expression.geometry->vertex_extent())
        throw std::runtime_error("Native UV value has an invalid authored vertex");
    const auto &v=expression.geometry->vertex(expression.vertex);
    const auto &p=*expression.program;
    auto eye=p.eye;
    if(dependency)for(unsigned i=0;i<2;++i)eye[i]=number((*dependency)[i]);
    if(expression.kind==Kind::color)return color(*expression.geometry,expression.vertex,expression.model_matrix(),p,eye);
    const auto projected=clip(v,p,expression.model_matrix());
    const auto inv=reciprocal(projected[3]);
    Words words{};
    for(unsigned i=0;i<2;++i) {
        if(expression.kind==Kind::stq) {
            auto st=v.uv[i];
            if(p.program==7 || p.program==10)st+=eye[i];
            if(p.program==8) {
                st=normalized(normalized(st)+normalized(eye[i]));
                st=normalized(mul(normalized(st),normalized(inv)));
            } else st=mul(st,inv);
            words[i]=std::bit_cast<std::uint32_t>(st);
        } else {
            const auto bits=std::bit_cast<std::uint32_t>(mul(projected[i],inv));
            words[i]=expression.kind==Kind::position ? fp::to_fixed(bits,4) : bits;
        }
    }
    return words;
}
// Immutable source operands may be retired by the render owner. Keep the
// source endpoint with its value so a checkpoint can read it in either order.
inline std::optional<std::array<std::uint32_t,2>> world_uv_words(const std::shared_ptr<WorldUvValue> &value) {
    if(!value)return {};
    if(const auto ready=value->endpoint())return ready;
    struct Pending {
        std::shared_ptr<WorldUvValue> value;
        std::shared_ptr<const WorldUvExpression> expression;
    };
    // A stopped graphics owner can leave an arbitrarily long chain of
    // unmaterialized UV producers. Walk it without recursive EE stack use.
    std::vector<Pending> pending;
    auto current=value;
    std::optional<uv_endpoint::Words> result;
    for(;;) {
        if((result=current->endpoint()))break;
        auto expression=current->source_snapshot();
        if(!expression) {
            // Retirement published the endpoint before closing the source.
            result=current->endpoint();
            if(!result)throw std::logic_error("World UV endpoint lost its source operands");
            break;
        }
        auto dependency=expression->program ? expression->program->uv : nullptr;
        if(!dependency) {
            result=current->publish_endpoint(world_uv_endpoint(*expression,{}));
            break;
        }
        if(const auto ready=dependency->endpoint()) {
            result=current->publish_endpoint(world_uv_endpoint(*expression,ready));
            break;
        }
        pending.push_back({std::move(current),std::move(expression)});
        current=std::move(dependency);
    }
    while(!pending.empty()) {
        auto &next=pending.back();
        if(const auto ready=next.value->endpoint())result=ready;
        else result=next.value->publish_endpoint(world_uv_endpoint(*next.expression,result));
        pending.pop_back();
    }
    return result;
}

}
