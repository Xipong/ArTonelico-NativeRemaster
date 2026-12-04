#pragma once

#include "at1_scene_source.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <span>

namespace ps2::scene_source {

// Anchor and local chart vary in different coordinate spaces. Keep their
// unions separate so a room can reuse its index after a camera or zoom change.
struct RoomBounds {
    std::array<float,3> anchor_min{},anchor_max{};
    std::array<float,2> local_min{},local_max{};
    unsigned contexts{};
    bool valid{};

    static RoomBounds placement(const WorldGeometry &mesh,const Vector &anchor,unsigned context) noexcept {
        RoomBounds bounds;
        bounds.contexts=1u<<context;
        for(unsigned axis=0;axis<3;++axis)bounds.anchor_min[axis]=bounds.anchor_max[axis]=anchor[axis];
        if(anchor[3]!=1.f || !finite(anchor) || !mesh.count || mesh.count>mesh.vertices.size())return bounds;
        for(unsigned axis=0;axis<2;++axis) {
            bounds.local_min[axis]=bounds.local_max[axis]=mesh.vertices[0].local[axis];
            if(!std::isfinite(bounds.local_min[axis]))return bounds;
            for(unsigned i=1;i<mesh.count;++i) {
                const auto coord=mesh.vertices[i].local[axis];
                if(!std::isfinite(coord))return bounds;
                bounds.local_min[axis]=std::min(bounds.local_min[axis],coord);
                bounds.local_max[axis]=std::max(bounds.local_max[axis],coord);
            }
        }
        bounds.valid=true;
        return bounds;
    }

    static RoomBounds combine(const RoomBounds &left,const RoomBounds &right) noexcept {
        if(!left.contexts)return right;
        if(!right.contexts)return left;
        RoomBounds bounds;
        bounds.contexts=left.contexts|right.contexts;
        bounds.valid=left.valid&&right.valid;
        for(unsigned axis=0;axis<3;++axis) {
            bounds.anchor_min[axis]=std::min(left.anchor_min[axis],right.anchor_min[axis]);
            bounds.anchor_max[axis]=std::max(left.anchor_max[axis],right.anchor_max[axis]);
        }
        for(unsigned axis=0;axis<2;++axis) {
            bounds.local_min[axis]=std::min(left.local_min[axis],right.local_min[axis]);
            bounds.local_max[axis]=std::max(left.local_max[axis],right.local_max[axis]);
        }
        return bounds;
    }
};

class RoomAperture {
public:
    static std::optional<RoomAperture> make(const Camera &camera,const Basis &billboard,
            RoomViewport viewport,std::array<unsigned,2> origin) noexcept {
        constexpr Basis identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
        const auto &p=camera.projection,&v=camera.view;
        if(billboard!=identity || !valid(camera) || !viewport.width || !viewport.height ||
           viewport.width>65536 || viewport.height>65536 ||
           !(viewport.x_scale>0.f && viewport.x_scale<=1.f) ||
           p[0][3]!=0.f || p[1][3]!=0.f || p[2][3]!=0.f || p[3][3]!=1024.f ||
           v[0][3]!=0.f || v[1][3]!=0.f || v[2][3]!=0.f || v[3][3]!=1.f ||
           p[0][1]!=0.f || p[1][0]!=0.f || p[2][0]!=0.f || p[2][1]!=0.f ||
           !(p[0][0]>0.f && p[1][1]>0.f))return {};
        RoomAperture result;
        for(unsigned axis=0;axis<2;++axis) {
            auto &plane=result.planes_[axis];
            for(unsigned i=0;i<3;++i)plane.view[i]=v[i][axis];
            plane.camera_offset=v[3][axis];
            plane.projection=p[axis][axis];
            plane.projection_offset=p[3][axis];
            const auto half=double(axis ? viewport.height : viewport.width)*.5;
            const auto radius=half/double(axis ? 1.f : viewport.x_scale);
            const auto center=double(origin[axis])/16.+half;
            plane.low=center-radius;
            plane.high=center+radius;
        }
        return result;
    }

    bool outside(const RoomBounds &bounds) const noexcept {
        for(unsigned axis=0;axis<2;++axis) {
            const auto &p=planes_[axis];
            double least=p.camera_offset,greatest=p.camera_offset;
            double magnitude=std::abs(p.camera_offset);
            for(unsigned i=0;i<3;++i) {
                const auto a=p.view[i]*bounds.anchor_min[i],b=p.view[i]*bounds.anchor_max[i];
                const auto endpoints=std::minmax(a,b);
                least+=endpoints.first;
                greatest+=endpoints.second;
                magnitude+=std::max(std::abs(endpoints.first),std::abs(endpoints.second));
            }
            least+=bounds.local_min[axis];
            greatest+=bounds.local_max[axis];
            magnitude+=std::max(std::abs(bounds.local_min[axis]),std::abs(bounds.local_max[axis]));
            const auto sum_absolute=p.projection*magnitude+std::abs(p.projection_offset);
            // Cover the shader's independent float operations, fixed XY and
            // aperture arithmetic. An uncertain or touching interval draws.
            if(!(sum_absolute<=0x1p24))continue;
            constexpr double margin=.25;
            const auto lo=(p.projection*least+p.projection_offset)/1024.-margin;
            const auto hi=(p.projection*greatest+p.projection_offset)/1024.+margin;
            if(hi<p.low || lo>p.high)return true;
        }
        return false;
    }

private:
    struct Plane {
        std::array<double,3> view{};
        double camera_offset{},projection{},projection_offset{},low{},high{};
    };
    std::array<Plane,2> planes_;
};

// Contiguous bounds intervals preserve the author's order. They can reject a
// whole group without touching its texture bindings or individual draws.
class RoomVisibility {
public:
    static constexpr unsigned absent=std::numeric_limits<unsigned>::max();
    using Last=std::array<unsigned,2>;
    using Apertures=std::array<std::optional<RoomAperture>,2>;

    explicit RoomVisibility(std::span<const RoomBounds> placements)
        :capacity_(std::bit_ceil(unsigned(placements.size()))),nodes_(2*capacity_),
         last_(placements.size()+1,Last{absent,absent}) {
        std::ranges::copy(placements,nodes_.begin()+capacity_);
        for(unsigned i=capacity_;i>1;) {
            --i;
            nodes_[i]=RoomBounds::combine(nodes_[2*i],nodes_[2*i+1]);
        }
        for(unsigned i=0;i<placements.size();++i) {
            last_[i+1]=last_[i];
            last_[i+1][placements[i].contexts>>1]=i;
        }
    }

    // The retained renderer has already captured all material writes.
    // Return only raster membership for the current aperture.
    std::vector<std::uint8_t> visible_mask(const Apertures &apertures) const {
        std::vector<std::uint8_t> visible(last_.size()-1);
        auto emit=[&](unsigned member) { visible[member]=1; };
        visit(1,0,capacity_,0,unsigned(visible.size()),apertures,emit);
        return visible;
    }

    Last last(unsigned first,unsigned count) const noexcept {
        auto result=last_[first+count];
        for(auto &index:result)if(index<first)index=absent;
        return result;
    }

    template<class Draw,class Bind>
    unsigned consume(unsigned first,unsigned count,const Apertures &apertures,Draw &&draw,Bind &&bind) const {
        Last visited{absent,absent};
        unsigned draws=0;
        auto emit=[&](unsigned index) {
            draw(index);
            visited[nodes_[capacity_+index].contexts>>1]=index;
            ++draws;
        };
        visit(1,0,capacity_,first,first+count,apertures,emit);
        const auto terminal=last(first,count);
        for(unsigned context=0;context<2;++context)
            if(terminal[context]!=absent && terminal[context]!=visited[context])bind(terminal[context]);
        return draws;
    }

private:
    template<class Emit>
    void visit(unsigned node,unsigned begin,unsigned end,unsigned first,unsigned last,
               const Apertures &apertures,Emit &emit) const {
        if(end<=first || begin>=last)return;
        const auto &bounds=nodes_[node];
        if(bounds.valid &&
           (!(bounds.contexts&1u) || (apertures[0] && apertures[0]->outside(bounds))) &&
           (!(bounds.contexts&2u) || (apertures[1] && apertures[1]->outside(bounds))))return;
        if(end-begin==1) {
            emit(begin);
            return;
        }
        const auto middle=begin+(end-begin)/2;
        visit(2*node,begin,middle,first,last,apertures,emit);
        visit(2*node+1,middle,end,first,last,apertures,emit);
    }

    unsigned capacity_;
    std::vector<RoomBounds> nodes_;
    std::vector<Last> last_;
};

} // namespace ps2::scene_source
