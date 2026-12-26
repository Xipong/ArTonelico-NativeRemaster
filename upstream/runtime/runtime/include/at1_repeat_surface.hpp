#pragma once
#include "at1_scene_source.hpp"
#include <map>
#include <span>

namespace ps2::hip_scene {

// UV phase is signed. A repeated relief can cross either boundary of the
// unit texture; the integer tile translation does not change its material.
inline bool outside_repeat_unit(float value) noexcept {return value<0.f || value>1.f;}

// Separate HiP strips can share a physical edge but disagree on both
// the phase of a repeated image and baked light. Build a raster variant
// once per static material section, before splitting it into draw blocks.
// Retain the original table for UV transfers and other material programs.
template<class Mesh>
void project_repeat_surface(std::span<Mesh*> section) {
    using namespace scene_source;
    using Vec=std::array<double,3>;
    const auto cross=[](Vec a,Vec b) -> Vec {
        return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
    };
    const auto dot=[](Vec a,Vec b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
    const auto unit=[&](Vec a) {
        const double length=std::sqrt(dot(a,a));
        for(auto &x:a)x/=length;
        return a;
    };
    const auto delta=[](const Vector &a,const Vector &b) -> Vec {
        return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};
    };
    struct Corner { Vec light{};unsigned count{}; };
    using UV=std::array<float,2>;
    std::map<Vector,Corner> corners;
    std::map<std::array<Vector,2>,std::array<UV,2>> edges;
    std::vector<Vec> normals;
    double area=0;
    bool broken=false,wrap_u=false,wrap_v=false;
    for(const auto &item:section) {
        const auto &mesh=*item->geometry;
        if(mesh.topology!=WorldTopology::strip || mesh.count<3)return;
        WorldVertex a{},b{};
        for(unsigned i=0;i<mesh.count;++i) {
            const auto v=mesh.vertex(i);
            if(!valid_vertex(v) || v.q!=1 || v.local[3]!=1 || v.extra[3]!=128)return;
            wrap_u|=outside_repeat_unit(v.uv[0]);wrap_v|=outside_repeat_unit(v.uv[1]);
            auto &corner=corners[v.local];
            ++corner.count;
            for(unsigned k=0;k<3;++k)corner.light[k]+=v.extra[k];
            if(i>=2 && a.local!=b.local && b.local!=v.local && a.local!=v.local) {
                const auto normal=cross(delta(b.local,a.local),delta(v.local,a.local));
                if(!(dot(normal,normal)>0))return;
                normals.push_back(normal);
                area+=std::abs((b.uv[0]-a.uv[0])*(v.uv[1]-a.uv[1])-
                               (b.uv[1]-a.uv[1])*(v.uv[0]-a.uv[0]));
                const auto edge=[&](const WorldVertex &x,const WorldVertex &y) {
                    const auto &l=x.local<y.local ? x : y,&r=x.local<y.local ? y : x;
                    for(unsigned k=0;k<2;++k)if(std::abs(l.uv[k]-r.uv[k])>=1)return false;
                    auto [it,inserted]=edges.try_emplace({l.local,r.local},std::array{l.uv,r.uv});
                    if(!inserted)for(unsigned k=0;k<2;++k) {
                        // An integer translation of the whole edge already tiles.
                        const float offset=std::round(it->second[0][k]-l.uv[k]);
                        broken|=std::abs(it->second[0][k]-l.uv[k]-offset)>1e-4f ||
                                std::abs(it->second[1][k]-r.uv[k]-offset)>1e-4f;
                    }
                    return true;
                };
                if(!edge(a,b) || !edge(b,v) || !edge(v,a))return;
            }
            a=b;b=v;
        }
    }
    if(!broken || !wrap_u || !wrap_v || !(area>0) || !std::isfinite(area))return;
    // Pick one plane for this connected group. Maximize area-weighted log projected
    // area so nearly edge-on faces are penalized. Preserve texel density.
    Vec best{};
    double score=-INFINITY,scale=0;
    for(int x=-2;x<=2;++x)for(int y=0;y<=2;++y)for(int z=-2;z<=2;++z) {
        if(!x && !y && !z)continue;
        const auto axis=unit({double(x),double(y),double(z)});
        double quality=0,projected=0;
        for(auto normal:normals) {
            const double size=std::sqrt(dot(normal,normal)),face=std::abs(dot(normal,axis));
            quality+=size*std::log(.01+face/size);
            projected+=face;
        }
        if(quality>score) {score=quality;best=axis;scale=std::sqrt(area/projected);}
    }
    if(!std::isfinite(scale) || scale<=0)return;
    // A completely edge-on face would collapse to a line in UV space.
    for(const auto &n:normals)if(dot(n,best)==0)return;
    const auto u=unit(cross(best,best[1]==1 ? Vec{0,0,1} : Vec{0,1,0}));
    const auto v=cross(u,best);
    for(auto &item:section) {
        auto source=std::make_shared<WorldGeometry>(*item->geometry);
        auto output=std::make_shared<WorldGeometry>(*source);
        output->variant|=1ull<<63;
        output->vertex_view.reset();
        output->vertices.resize(source->count);
        for(unsigned i=0;i<source->count;++i) {
            auto &vertex=output->vertices[i];
            vertex=source->vertex(i);
            const auto &p=vertex.local;
            const auto &c=corners.at(p);
            for(unsigned k=0;k<3;++k)vertex.extra[k]=float(c.light[k]/c.count);
            const Vec position{p[0],p[1],p[2]};
            vertex.uv={float(dot(u,position)*scale),float(dot(v,position)*scale)};
        }
        source->repeat_surface=std::move(output);
        item->geometry=std::move(source);
    }
}

// Do not reproject an unrelated island just because it has the same
// texture selector. Resolve connectivity only once at import.
template<class Mesh>
void prepare_repeat_surface(std::span<Mesh> section) {
    using namespace scene_source;
    // Skip ordinary atlases and clamped-range geometry before building
    // adjacency. A sparse edit must still retire any old alternate.
    bool wraps_s=false,wraps_t=false;
    for(const auto &item:section)if(const auto &mesh=item.geometry) {
        if(mesh->repeat_surface) {wraps_s=wraps_t=true;break;}
        if(mesh->topology!=WorldTopology::strip)continue;
        for(unsigned j=0;j<mesh->count;++j) {
            const auto uv=mesh->vertex(j).uv;
            wraps_s|=outside_repeat_unit(uv[0]);wraps_t|=outside_repeat_unit(uv[1]);
            if(wraps_s && wraps_t)break;
        }
        if(wraps_s && wraps_t)break;
    }
    if(!wraps_s || !wraps_t)return;
    std::map<std::array<Vector,2>,std::size_t> owners;
    std::vector<std::size_t> parent(section.size());
    const auto root=[&](std::size_t i) {
        while(parent[i]!=i) {parent[i]=parent[parent[i]];i=parent[i];}
        return i;
    };
    for(std::size_t i=0;i<section.size();++i) {
        parent[i]=i;
        auto &mesh=section[i].geometry;
        if(!mesh)continue;
        // A sparse edit can change the neighbors of an unchanged window.
        if(mesh->repeat_surface) {
            auto original=std::make_shared<WorldGeometry>(*mesh);
            original->repeat_surface.reset();
            mesh=std::move(original);
        }
        if(mesh->topology!=WorldTopology::strip)continue;
        // The reprojection proof compares whole edges. Point contacts alone
        // must not mix light or let an unrelated strip veto a genuine seam.
        const auto join_edge=[&](const Vector &a,const Vector &b) {
            const auto [it,inserted]=owners.try_emplace(a<b ? std::array{a,b} : std::array{b,a},i);
            if(!inserted)parent[root(i)]=root(it->second);
        };
        WorldVertex a{},b{};
        for(unsigned j=0;j<mesh->count;++j) {
            const auto v=mesh->vertex(j);
            if(j>=2 && valid_vertex(a) && valid_vertex(b) && valid_vertex(v) &&
               a.local!=b.local && b.local!=v.local && a.local!=v.local) {
                join_edge(a.local,b.local);
                join_edge(b.local,v.local);
                join_edge(v.local,a.local);
            }
            a=b;b=v;
        }
    }
    std::vector<std::vector<Mesh*>> groups(section.size());
    for(std::size_t i=0;i<section.size();++i)
        if(section[i].geometry && section[i].geometry->topology==WorldTopology::strip)
            groups[root(i)].push_back(&section[i]);
    for(auto &group:groups)if(!group.empty())project_repeat_surface(std::span(group));
}
} // namespace ps2::hip_scene
