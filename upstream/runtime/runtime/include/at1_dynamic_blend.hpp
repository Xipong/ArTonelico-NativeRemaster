#pragma once

#include "at1_hip_game_pose.hpp"
#include <map>

namespace ps2::kernel { int current_thread(); bool in_handler(); }

namespace ps2::dynamic_blend {
using namespace hip_pose;

// The optional Blend stream authors positions and normals into resources. Its
// basis belongs to this invocation, including across a scheduler suspension;
// the matrix is not a VU register convention or a temporary guest matrix.
constexpr unsigned handler_context=256;
struct Progress {
    unsigned stack{},owner{},reference=~0u;
    Matrix basis=identity;
};
inline std::map<unsigned,Progress> active;
inline unsigned context() {
    if(kernel::in_handler())return handler_context;
    const auto id=kernel::current_thread();
    if(id<0 || unsigned(id)>=handler_context)throw std::runtime_error("Invalid dynamic Blend thread");
    return unsigned(id);
}
inline void discard_thread(int id) {active.erase(unsigned(id));}
inline void begin(Cpu &c) {
    Progress p{address(c.r[29].w[0]),address(c.r[18].w[0])};
    // The source's initial -1 reference deliberately inherits the preceding
    // inverse basis. Preserve that exceptional ABI at admission only; every
    // ordinary reference is resolved directly from its native Clip owner.
    for(unsigned i=0;i<4;++i)p.basis[i]=std::bit_cast<Vector>(c.vu0.vf[17+i]);
    if(!active.emplace(context(),p).second)
        throw std::runtime_error("Dynamic Blend overwrote a suspended invocation");
}
inline void finish(Cpu &c) {
    auto node=active.extract(context());
    if(!node)throw std::runtime_error("Dynamic Blend completion has no invocation");
    // Preserve the inherited-basis ABI for a later stream beginning with -1.
    for(unsigned i=0;i<4;++i)c.vu0.vf[17+i]=std::bit_cast<Reg128>(node.mapped().basis[i]);
}

inline Vector project_xyz(const Matrix &m,Vector p,unsigned terms=4) {
    Vector out{0,0,0,terms==4 ? 1.f : 0.f};
    for(unsigned axis=0;axis<3;++axis) {
        auto x=fp::mul(bits(m[0][axis]),bits(p[0]));
        for(unsigned col=1;col<terms;++col)
            x=fp::add(x,fp::mul(bits(m[col][axis]),bits(p[col])));
        out[axis]=value(x);
    }
    return out;
}
inline Vector cross(const Vector &a,const Vector &b) {
    Vector out{};
    for(unsigned i=0;i<3;++i) {
        const auto j=(i+1)%3,k=(i+2)%3;
        out[i]=value(fp::sub(fp::mul(bits(a[j]),bits(b[k])),fp::mul(bits(a[k]),bits(b[j]))));
    }
    return out;
}
inline Matrix inverse(const Matrix &world,bool scaled) {
    Matrix rows=world;
    Word reciprocal=fp::kOne;
    if(scaled) {
        rows[0]=cross(world[1],world[2]);
        rows[1]=cross(world[2],world[0]);
        rows[2]=cross(world[0],world[1]);
        auto determinant=fp::add(fp::mul(bits(world[2][0]),bits(rows[2][0])),
                                 fp::mul(bits(world[2][1]),bits(rows[2][1])));
        determinant=fp::add(determinant,fp::mul(bits(world[2][2]),bits(rows[2][2])));
        reciprocal=fp::div(fp::kOne,determinant).value;
    }
    Matrix out=identity;
    for(unsigned col=0;col<3;++col)for(unsigned axis=0;axis<3;++axis) {
        auto x=bits(rows[axis][col]);
        if(col!=axis)x=fp::add(0,x);
        if(scaled)x=fp::mul(x,reciprocal);
        out[col][axis]=value(x);
    }
    Vector negative{};
    for(unsigned axis=0;axis<3;++axis)negative[axis]=value(fp::sub(0,bits(world[3][axis])));
    out[3]=project_xyz(out,negative,3);out[3][3]=1;
    return out;
}

struct Basis {Matrix matrix;unsigned lookup_cycles{};bool found{};};
inline Basis resolve_basis(unsigned clip,unsigned reference,unsigned mode) {
    if(mode==2)return {identity,0,false};
    const auto count=row_count(clip);
    if(!count)return {identity,6,false};
    for(unsigned i=0;i<count;++i)if(ld32(clip+28+144*i)==reference) {
        const auto pose=clip_transforms(clip);
        return {inverse(pose->at(i).world,mode!=0),11+6*i,true};
    }
    return {identity,8+6*count,false};
}

// Per-helper interrupt acquisition was only protecting transient VU operands.
// Native row evaluation is atomic at the same outer row boundary. Account for
// the old instructions without actually toggling interrupts for each vector.
inline unsigned helper_control_cycles(Cpu &c) {
    return (mfc0(c,12,0)&0x10000u) ? 23u : 8u;
}
inline void row(Cpu &c) {
    auto it=active.find(context());
    if(it==active.end() || it->second.stack!=address(c.r[29].w[0]) ||
       it->second.owner!=address(c.r[18].w[0]))
        throw std::runtime_error("Invalid dynamic Blend continuation");
    auto &state=it->second;
    const auto at=address(c.r[17].w[0]),palette=address(c.r[20].w[0]);
    const auto reference=c.r[16].w[0],mode=c.r[21].w[0];
    const auto control=helper_control_cycles(c);
    unsigned cycles=2;
    if(reference!=c.r[22].w[0]) {
        const auto basis=resolve_basis(ptr(state.owner+16),reference,mode);
        state.basis=basis.matrix;state.reference=reference;
        cycles+=3+(mode==2 ? 48u : basis.found ? (mode==0 ? 71u : 89u)+basis.lookup_cycles :
                       54u+basis.lookup_cycles)+2*control;
    }
    c.f[0]=ld32(at+32);
    const bool single=fp::key(c.f[0])==fp::key(c.f[20]);
    fpu_compare(c,single);
    cycles+=8+unsigned(single);
    std::array<Matrix,4> transforms;
    const auto position=read<Vector>(at);
    const auto weights=single ? Vector{1,0,0,0} : read<Vector>(at+32);
    const unsigned count=single ? 1u : 4u;
    for(unsigned i=0;i<count;++i)transforms[i]=read<Matrix>(palette+64*ld32(at+48+4*i));
    Vector local=position;local[3]=1;
    std::array<Vector,4> points{};
    for(unsigned i=0;i<count;++i)points[i]=project_xyz(transforms[i],local);
    Vector blended=points[0];
    if(!single)for(unsigned axis=0;axis<3;++axis) {
        auto x=fp::mul(bits(points[0][axis]),bits(weights[0]));
        for(unsigned i=1;i<4;++i)x=fp::add(x,fp::mul(bits(points[i][axis]),bits(weights[i])));
        blended[axis]=value(x);
    }
    store(address(ld32(at+12))&~15u,project_xyz(state.basis,blended));
    cycles+=(single ? 48u : 101u)+control;
    cycles+=2;
    if(ld32(c.r[29].w[0])) {
        cycles+=2;
        const auto normal=read<Vector>(at+16);
        Vector transformed{};
        const bool normalize=!single && c.r[23].w[0]!=0;
        if(!single)cycles+=2;
        if(normalize) {
            // The authored normal path intentionally uses matrix 0 twice,
            // then matrices 1 and 2. Preserve this, including its rounding.
            std::array<Vector,4> normals;
            normals[0]=project_xyz(transforms[0],normal,3);
            normals[1]=normals[0];
            normals[2]=project_xyz(transforms[1],normal,3);
            normals[3]=project_xyz(transforms[2],normal,3);
            Vector sum{};
            for(unsigned axis=0;axis<3;++axis) {
                auto x=fp::mul(bits(normals[0][axis]),bits(weights[0]));
                for(unsigned i=1;i<4;++i)x=fp::add(x,fp::mul(bits(normals[i][axis]),bits(weights[i])));
                sum[axis]=value(x);
            }
            auto length=fp::add(fp::mul(bits(sum[0]),bits(sum[0])),fp::mul(bits(sum[1]),bits(sum[1])));
            length=fp::add(length,fp::mul(bits(sum[2]),bits(sum[2])));
            const auto scale=fp::rsqrt(fp::kOne,length).value;
            transformed=project_xyz(state.basis,sum,3);
            for(unsigned axis=0;axis<3;++axis)transformed[axis]=value(fp::mul(bits(transformed[axis]),scale));
            cycles+=46+control;
        } else {
            transformed=project_xyz(state.basis,project_xyz(transforms[0],normal,3),3);
            cycles+=28+control;
        }
        store(address(ld32(at+28))&~15u,transformed);
    }
    c.r[22].d[0]=c.r[16].d[0];c.r[16].d[0]=unsigned(single);
    set32(c.r[17],c.r[17].w[0]+80);
    c.budget-=cycles;
}

inline void state(ps2::state::Stream &s) {
    s.tag("blend-dynamic");
    std::map<unsigned,Progress> restored;
    const auto count=s.count(active.size(),handler_context);
    const auto encode=[&](unsigned &id,Progress &p) {
        s.pod(id);s.pod(p.stack);s.pod(p.owner);s.pod(p.reference);s.pod(p.basis);
        if(id>=handler_context || !p.stack || (p.stack&15) || p.stack>kRamSize-192 ||
           !p.owner || p.owner>kRamSize-20)
            throw std::runtime_error("Invalid saved dynamic Blend");
    };
    if(s.saving())for(auto &[key,p]:active){auto id=key;encode(id,p);}
    else {
        for(unsigned i=0;i<count;++i) {
            unsigned id{};Progress p;encode(id,p);
            if(!restored.emplace(id,p).second)throw std::runtime_error("Duplicate saved dynamic Blend");
        }
        active=std::move(restored);
    }
}
}
