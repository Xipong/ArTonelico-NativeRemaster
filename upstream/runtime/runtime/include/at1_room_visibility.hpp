#pragma once

#include "at1_scene_source.hpp"
#include <algorithm>
#include <bit>
#include <mutex>
#include <span>

namespace ps2::scene_source {

// Anchor and local chart vary in different coordinate spaces. Keep their
// unions separate so a room can reuse its index after a camera or zoom change.
struct RoomBounds {
    std::array<float,3> anchor_min{},anchor_max{};
    std::array<float,2> local_min{},local_max{};
    bool valid{};

    static RoomBounds placement(const WorldGeometry &mesh,const Vector &anchor) noexcept {
        RoomBounds bounds;
        for(unsigned axis=0;axis<3;++axis)bounds.anchor_min[axis]=bounds.anchor_max[axis]=anchor[axis];
        if(anchor[3]!=1.f || !finite(anchor) || !mesh.count || mesh.count>mesh.vertex_extent())return bounds;
        for(unsigned axis=0;axis<2;++axis) {
            bounds.local_min[axis]=bounds.local_max[axis]=mesh.vertex(0).local[axis];
            if(!std::isfinite(bounds.local_min[axis]))return bounds;
            for(unsigned i=1;i<mesh.count;++i) {
                const auto coord=mesh.vertex(i).local[axis];
                if(!std::isfinite(coord))return bounds;
                bounds.local_min[axis]=std::min(bounds.local_min[axis],coord);
                bounds.local_max[axis]=std::max(bounds.local_max[axis],coord);
            }
        }
        bounds.valid=true;
        return bounds;
    }

    static RoomBounds combine(const RoomBounds &left,const RoomBounds &right) noexcept {
        RoomBounds bounds;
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
    bool operator==(const RoomAperture &) const = default;

    static bool orthographic(const Camera &camera,const Basis &billboard) noexcept {
        constexpr Basis identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
        const auto &p=camera.projection,&v=camera.view;
        return billboard==identity && valid(camera) &&
           p[0][3]==0.f && p[1][3]==0.f && p[2][3]==0.f && p[3][3]==1024.f &&
           v[0][3]==0.f && v[1][3]==0.f && v[2][3]==0.f && v[3][3]==1.f &&
           p[0][1]==0.f && p[1][0]==0.f && p[2][0]==0.f && p[2][1]==0.f &&
           p[0][0]>0.f && p[1][1]>0.f;
    }

    static std::optional<RoomAperture> make(const Camera &camera,const Basis &billboard,
            RoomViewport viewport,std::array<unsigned,2> origin) noexcept {
        if(!orthographic(camera,billboard) || !viewport.width || !viewport.height ||
           viewport.width>65536 || viewport.height>65536 ||
           !(viewport.x_scale>0.f && viewport.x_scale<=1.f))return {};
        const auto &p=camera.projection,&v=camera.view;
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

    enum class Coverage { outside, intersecting, inside };
    Coverage classify(const RoomBounds &bounds) const noexcept {
        if(!bounds.valid)return Coverage::intersecting;
        bool inside=true;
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
            if(!(sum_absolute<=0x1p24)) {inside=false;continue;}
            constexpr double margin=.25;
            const auto lo=(p.projection*least+p.projection_offset)/1024.-margin;
            const auto hi=(p.projection*greatest+p.projection_offset)/1024.+margin;
            if(hi<p.low || lo>p.high)return Coverage::outside;
            inside &= lo>=p.low && hi<=p.high;
        }
        return inside ? Coverage::inside : Coverage::intersecting;
    }

private:
    struct Plane {
        std::array<double,3> view{};
        double camera_offset{},projection{},projection_offset{},low{},high{};
        bool operator==(const Plane &) const = default;
    };
    std::array<Plane,2> planes_;
};

// The retained renderer has already captured all material writes. A visibility
// query describes one sampled camera/target, not either material context.
struct RoomPlacement {
    WorldMeshResource mesh;
    Vector anchor;
    std::optional<std::array<std::int32_t,4>> atlas_cell{};
    std::uint64_t instance{};
    unsigned binding{},primitive{},kind{};
    std::uint8_t alpha=128;
};

class RoomVisibility {
public:
    using Mask=std::vector<std::uint8_t>;
    struct SampleWork {
        std::uint64_t requests{},reused{},materialized{};
    };

    explicit RoomVisibility(std::vector<RoomPlacement> placements)
        :placements_(std::move(placements)),capacity_(std::bit_ceil(placements_.size())) {}

    std::size_t size() const noexcept { return placements_.size(); }
    const RoomPlacement &placement(std::size_t member) const { return placements_[member]; }

    // The visibility proof depends on the aperture's numeric planes, not on
    // camera publication IDs or the output cadence. Keep the two most recent
    // exact apertures so authored and interpolated queries can alternate.
    // Old recordings retain immutable masks independently of cache eviction.
    std::shared_ptr<const Mask> sample(const RoomAperture &aperture) const {
        std::lock_guard lock(samples_mutex_);
        ++sample_work_.requests;
        for(unsigned i=0;i<samples_.size();++i) {
            const auto slot=latest_sample_^i;
            if(samples_[slot].visible && samples_[slot].aperture==aperture) {
                ++sample_work_.reused;
                latest_sample_=slot;
                return samples_[slot].visible;
            }
        }
        auto visible=std::make_shared<Mask>(placements_.size());
        if(!visible->empty()) {
            std::call_once(built_,[this] { build_index(); });
            visit(1,capacity_,*visible,aperture);
        }
        ++sample_work_.materialized;
        // Publish only the completed proof. Allocation/index failures leave
        // both prior samples readable and the next request able to retry.
        latest_sample_^=1;
        samples_[latest_sample_]={aperture,visible};
        return visible;
    }

    SampleWork sample_work() const {
        std::lock_guard lock(samples_mutex_);
        return sample_work_;
    }

private:
    // Only a render-side spatial query builds the index. A texture rebind on
    // EE reads the immutable placements without touching the render cache.
    void build_index() const {
        nodes_.resize(2*capacity_);
        for(std::size_t i=0;i<placements_.size();++i) {
            const auto &p=placements_[i];
            nodes_[capacity_+i]=RoomBounds::placement(*p.mesh.geometry,p.anchor);
        }
        // The last group may have only a left child. Padding is not an
        // unknown placement and must not pollute a real parent's bounds.
        auto count=placements_.size();
        for(auto level=capacity_;level>1;level/=2) {
            for(std::size_t i=0;i<count/2;++i)
                nodes_[level/2+i]=RoomBounds::combine(nodes_[level+2*i],nodes_[level+2*i+1]);
            if(count%2)nodes_[level/2+count/2]=nodes_[level+count-1];
            count=(count+1)/2;
        }
    }

    void visit(std::size_t node,std::size_t width,std::span<std::uint8_t> output,
               const RoomAperture &aperture) const {
        // A certified enclosing interval also certifies all descendants.
        // Partial or numerically uncertain intervals still descend; only an
        // uncertain leaf must be included without a proof of containment.
        const auto coverage=aperture.classify(nodes_[node]);
        if(coverage==RoomAperture::Coverage::outside)return;
        if(coverage==RoomAperture::Coverage::inside || width==1) {
            std::ranges::fill(output,std::uint8_t{1});
            return;
        }
        const auto half=width/2;
        visit(2*node,half,output.first(std::min(half,output.size())),aperture);
        if(output.size()>half)visit(2*node+1,half,output.subspan(half),aperture);
    }

    const std::vector<RoomPlacement> placements_;
    const std::size_t capacity_;
    mutable std::once_flag built_;
    mutable std::vector<RoomBounds> nodes_;
    struct Sample {
        std::optional<RoomAperture> aperture;
        std::shared_ptr<const Mask> visible;
    };
    mutable std::mutex samples_mutex_;
    mutable std::array<Sample,2> samples_;
    mutable unsigned latest_sample_{};
    mutable SampleWork sample_work_;
};

} // namespace ps2::scene_source
