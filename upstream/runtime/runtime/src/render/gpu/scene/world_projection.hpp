#pragma once

#include "bindings.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

scene_snapshot_batch::Rect clamp_world_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &state,
        const std::array<float,2> &lo,const std::array<float,2> &hi);

scene_snapshot_batch::Rect particle_sample_bounds(scene_snapshot_batch::Rect box,const WorldUniform &packed);

// Project the immutable resource's bounds to limit ordered snapshots.
// Both source and sampled draws project and rasterize the fan's surviving
// corners on the GPU.
enum class WorldBoundsUse { raster, visibility_test };
template<WorldBoundsUse use=WorldBoundsUse::raster>
scene_snapshot_batch::Rect world_sample_bounds(const WorldInstance &node,const WorldUniform &state,
                                                const scene_source::Camera &camera) {
    const auto &clip=node.scissor;
    auto box=scene_snapshot_batch::Rect{clip[0],clip[1],clip[2],clip[3]};
    const auto multiply=[](const scene_source::Matrix &matrix,const scene_source::Vector &v,bool magnitude=false) {
        scene_source::Vector result{};
        for (unsigned row=0;row<4;++row) for (unsigned col=0;col<4;++col)
            result[row]+=magnitude ? std::abs(matrix[col][row])*std::abs(v[col]) : matrix[col][row]*v[col];
        return result;
    };
    const bool billboard=(unsigned(state.xy_kind[2])&1u)==0;
    auto basis=state.billboard;
    if(billboard)basis[3]=multiply(camera.view,basis[3]);
    auto magnitude_basis=state.billboard;
    if(billboard)magnitude_basis[3]=multiply(camera.view,magnitude_basis[3],true);
    std::array<float,2> lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
    // Flat field quads have only four distinct AABB corners.
    const auto corners=node.mesh->bounds[0][2]==node.mesh->bounds[1][2] ? 4u : 8u;
    for (unsigned corner=0;corner<corners;++corner) {
        scene_source::Vector local{};
        for (unsigned axis=0;axis<3;++axis) local[axis]=node.mesh->bounds[(corner>>axis)&1u][axis];
        local[3]=1;
        const auto view=multiply(billboard ? basis : camera.view,multiply(state.model,local));
        const auto p=multiply(camera.projection,view);
        if (!scene_source::finite(p) || p[3]<=0.f) return box; // near crossing: GPU owns clipping
        scene_source::Vector error{};
        // An emptiness query can stop at any covered corner. Snapshots and
        // repair need the full conservative projected interval.
        if (use==WorldBoundsUse::visibility_test && !corner) {
            const float x=scene_project_x(p[0]/p[3]-state.xy_kind[0]/16.f,
                                          unsigned(state.rect[0]),state.rect[3]);
            const float y=p[1]/p[3]-state.xy_kind[1]/16.f;
            const auto px=double(x)*state.parameters[1]/state.rect[0];
            const auto py=double(y)*state.rect[2]/state.rect[1];
            if (px>=box.x && px<double(box.x)+box.w && py>=box.y && py<double(box.y)+box.h)
                return box;
        }
        // Bound either matrix grouping used by the CPU and shader, as in
        // indirect_visible. A cancellation or a near-plane crossing keeps the draw.
        const auto view_bound=multiply(billboard ? magnitude_basis : camera.view,
                                       multiply(state.model,local,true),true);
        const auto clip_bound=multiply(camera.projection,view_bound,true);
        for (unsigned axis=0;axis<4;++axis) error[axis]=clip_bound[axis]*0x1p-12f+1.e-6f;
        if (!scene_source::finite(error) || !(p[3]>2.f*error[3])) return box;
        for (unsigned axis=0;axis<2;++axis) {
            const float projected=p[axis]/p[3];
            float value=(projected*16.f-state.xy_kind[axis])/16.f;
            if (!axis) value=scene_project_x(value,unsigned(state.rect[0]),state.rect[3]);
            const float quotient=(error[axis]+std::abs(projected)*error[3])/(p[3]-error[3]);
            const float aperture=axis ? 1.f : state.rect[3];
            // The shader snaps to 1/16 logical pixel before applying the aperture.
            const float padding=(quotient+1.f/16.f)*aperture+0x1p-16f*(std::abs(value)+state.rect[axis]);
            if (!std::isfinite(value) || !std::isfinite(padding)) return box;
            lo[axis]=std::min(lo[axis],value-padding); hi[axis]=std::max(hi[axis],value+padding);
        }
    }
    return clamp_world_sample_bounds(box,state,lo,hi);
}

// The ordinary model vertex program composes its camera and object transform.
// Its fixed-point XY chart depends only on those uniforms and the geometry.
// Snapshot sampling is pixel-local, so a conservative raster box covers
// both previous attachments without changing their ordered update.
class WorldSnapshotProjection {
    struct Interval {
        double center{},error{};
        double low() const {return center-error;}
        double high() const {return center+error;}
    };
    using Corner=std::array<Interval,3>; // GS X/Y and positive homogeneous W
    std::array<std::array<double,4>,3> chart_{},magnitude_{};
    std::array<float,4> clip_{};
    bool check_clip_{},check_winding_{};
    // Strip and fan primitives reuse two source corners. Retain even failed
    // projections, so a pole/clip boundary does not cause repeated work.
    std::array<std::optional<Corner>,3> corners_{};
    unsigned next_triangle_{};

    // Covers f32 dot-product composition, division and contraction over the
    // bounded chart, including hardware which flushes subnormal intermediates.
    static double margin(double magnitude) {return magnitude*0x1p-16+0x1p-20;}
    static bool bounded(const scene_source::Vector &v) {
        return std::ranges::all_of(v,[](float n) {return std::abs(n)<=0x1p24f;});
    }
    static Interval difference(Interval a,Interval b) {
        const auto error=a.error+b.error;
        return {a.center-b.center,error+margin(std::abs(a.center)+std::abs(b.center)+error)};
    }
    static Interval product(Interval a,Interval b) {
        const auto error=std::abs(a.center)*b.error+std::abs(b.center)*a.error+a.error*b.error;
        return {a.center*b.center,error+margin(std::abs(a.center*b.center)+error)};
    }

    template<bool envelope>
    std::optional<Corner> project_gs_interval(const scene_source::Vector &position,
            const scene_source::Vector &upper) const {
        std::array<double,4> point{position[0],position[1],position[2],1},radius{};
        for (unsigned col=0;col<3;++col) {
            if (!(std::abs(point[col])<=0x1p24))return {};
            if constexpr(envelope) {
                if (!(std::abs(upper[col])<=0x1p24 && position[col]<=upper[col]))return {};
                radius[col]=(double(upper[col])-point[col])*.5;
                point[col]+=radius[col];
            }
        }
        Corner result;
        for (unsigned row=0;row<3;++row) {
            double value=0,magnitude=0,spread=0;
            for (unsigned col=0;col<4;++col) {
                value+=chart_[row][col]*point[col];
                magnitude+=magnitude_[row][col]*(std::abs(point[col])+radius[col]);
                if constexpr(envelope)spread+=std::abs(chart_[row][col])*radius[col];
            }
            result[row]={value,spread+margin(magnitude)};
        }
        const auto w=result[2];
        if (w.low()<=0x1p-20) return {};
        for (unsigned axis=0;axis<2;++axis) {
            const auto v=result[axis];
            const auto center=v.center/w.center;
            const auto error=(v.error+std::abs(center)*w.error)/w.low();
            result[axis]={center,error+margin(std::abs(center)+error)};
        }
        return result;
    }

    std::optional<Corner> project_gs(const scene_source::Vector &position) const {
        return project_gs_interval<false>(position,position);
    }

    static bool unwrapped(const Corner &corner) {
        return corner[0].low()>=0 && corner[0].high()<4096 &&
               corner[1].low()>=0 && corner[1].high()<4096;
    }

    template<bool envelope>
    std::optional<Corner> project(const scene_source::Vector &position,
            const scene_source::Vector &upper) const {
        auto result=project_gs_interval<envelope>(position,upper);
        // Raster coordinates wrap at the edge of the GS 12.4 chart.
        if (result && !unwrapped(*result)) return {};
        return result;
    }

    std::optional<Corner> project(const scene_source::Vector &position) const {
        return project<false>(position,position);
    }

    // Some programs reject the entire triangle when a corner fails their
    // clip test. If CPU intervals straddle a threshold at any corner, the
    // ordinary full-bounds path covers even a mixed rejected vertex.
    int inside(const Corner &corner) const {
        const std::array tests{product(difference(corner[0],{2048,0}),{clip_[0],0}),
            product(difference(corner[1],{2048,0}),{clip_[1],0}),difference({clip_[2],0},corner[2])};
        const auto limit=std::abs(clip_[3]);
        bool uncertain=false;
        for (const auto &test:tests) {
            if (test.low()>limit || test.high()<-limit) return -1;
            uncertain|=test.high()>=limit || test.low()<=-limit;
        }
        return uncertain ? 0 : 1;
    }

    template<bool line=false>
    static scene_snapshot_batch::Rect raster_box(scene_snapshot_batch::Rect full,
            const WorldUniform &state,const auto &...corner) {
        std::array<float,2> lo,hi;
        for (unsigned axis=0;axis<2;++axis) {
            // Fixed-point GS positions can truncate down by one subpixel.
            const auto bias=double(state.xy_kind[axis])/16;
            const double low=std::min({corner[axis].low()...})-bias-1.0/16;
            const double high=std::max({corner[axis].high()...})-bias;
            // world_discrete_vertex expands the snapped endpoints in logical
            // coordinates before applying the widescreen aperture.
            lo[axis]=float(line ? std::floor(low)-1 : low);
            hi[axis]=float(line ? std::ceil(high)+2 : high);
        }
        const auto center=state.rect[0]*0.5f;
        lo[0]=std::fma(lo[0]-center,state.rect[3],center);
        hi[0]=std::fma(hi[0]-center,state.rect[3],center);
        return clamp_world_sample_bounds(full,state,lo,hi);
    }

public:
    struct Primitive {
        scene_snapshot_batch::Footprint footprint{};
        std::array<unsigned,3> indices{};
    };

    static bool bounded_viewport(const WorldUniform &state) {
        return bounded(state.xy_kind) && state.rect[3]>0 && state.rect[3]<=2 &&
            std::ranges::all_of(std::array{state.rect[0],state.rect[1],state.rect[2],state.parameters[1]},
                [](float extent) {return extent>=1 && extent<=16384;});
    }
    static bool supports(const WorldUniform &state) {
        return state.xy_kind[3]==0 && !state.parameters[2] && !state.floor_info[0] && bounded_viewport(state);
    }
    static bool supports(const WorldUniform &state,const WorldModelUniform &model) {
        const auto program=model.info[0];
        // Program 5 deforms position. Program 4 clips against a preceding shape.
        return program<=11 && program!=4 && program!=5 && bounded(model.clip) &&
            std::ranges::all_of(model.camera,bounded) && std::ranges::all_of(state.model,bounded);
    }
    // HiP rejects a whole primitive if any corner fails |clip.z - W| <= |clip.w|.
    // Bound W over the resident mesh's local XYZ box before preparing the draw.
    // This uses neither screen coordinates nor a reciprocal, so negative W
    // and the GS fixed-point wrap need no special cases.
    static bool outside_bounded_model_clip(const WorldMesh &mesh,const WorldUniform &state,
            const WorldModelUniform &model,const std::array<unsigned,4> &scissor) {
        if (!mesh.finite_depth_positions || !bounded(mesh.bounds[0]) || !bounded(mesh.bounds[1])) return false;
        // Most rigid strips share the camera chart directly. Identity
        // columns contribute exactly one term to both interval sums.
        const bool identity=state.model==world_chart_identity;
        double low=0,high=0,magnitude=0;
        for (unsigned col=0;col<4;++col) {
            double coefficient=0,absolute=0;
            if(identity) {
                coefficient=model.camera[col][3];absolute=std::abs(coefficient);
            } else for (unsigned i=0;i<4;++i) {
                const auto term=double(model.camera[i][3])*state.model[col][i];
                coefficient+=term;absolute+=std::abs(term);
            }
            // world_unskinned_clip always uses 1 for the local W coordinate.
            const double a=col==3 ? 1.0 : mesh.bounds[0][col],b=col==3 ? 1.0 : mesh.bounds[1][col];
            low+=std::min(coefficient*a,coefficient*b);
            high+=std::max(coefficient*a,coefficient*b);
            magnitude+=absolute*std::max(std::abs(a),std::abs(b));
        }
        const double origin=model.clip[2],limit=std::abs(model.clip[3]);
        // Cover both f32 dot products and the shader's rounded subtraction.
        const auto error=margin(magnitude+std::abs(origin));
        if (origin-high>limit+error || origin-low < -limit-error) return true;

        // HiP tests the projected endpoints before converting XY to wrapped
        // 12.4 raster coordinates. One rejected endpoint suppresses the entire
        // expanded line. A strip shares its preceding endpoint at each step.
        if (mesh.arity!=6)return false;
        const auto endpoints=mesh.line_clip.verified(mesh.count);
        if (endpoints.empty())return false; // no proof: ordinary GPU rasterization owns visibility
        const bool strip=mesh.line_clip.strip;
        const WorldSnapshotProjection projection(state,model);
        const scene_snapshot_batch::Rect full{scissor[0],scissor[1],scissor[2],scissor[3]};
        const bool viewport=bounded_viewport(state);
        const auto rejected=[&](const auto &corner) { return corner && projection.inside(*corner)<0; };
        std::optional<Corner> first;
        for (std::size_t i=0;i+1<endpoints.size();i+=strip ? 1u : 2u) {
            if (!strip || !i) first=projection.project_gs(endpoints[i]);
            auto second=projection.project_gs(endpoints[i+1]);
            if (!rejected(first) && !rejected(second)) {
                if (!viewport || !first || !second || !unwrapped(*first) || !unwrapped(*second) ||
                    raster_box<true>(full,state,*first,*second).area()) return false;
            }
            first=second;
        }
        return true;
    }
    // A rigid HiP triangle is visible only if all three corners pass the
    // original clip test. When that test implies positive W and unwrapped
    // GS coordinates, each scissor edge is a plane in local space. This
    // also works for a mesh whose *box* crosses W=0.
    static bool outside_clipped_scissor(const scene_source::Matrix &chart,const scene_source::Vector &clip,
            scene_snapshot_batch::Rect scissor,const WorldUniform &state,const WorldMeshTraits &mesh) {
        const double limit=std::abs(clip[3]);
        if (!bounded(clip) || !(clip[2]-limit>margin(std::abs(clip[2])+limit)) ||
            !mesh.finite_depth_positions || !bounded(mesh.bounds[0]) || !bounded(mesh.bounds[1]) ||
            state.rect[3]<0.0625f || std::abs(state.xy_kind[0])>65535 || std::abs(state.xy_kind[1])>65535)
            return false;
        const std::array<double,2> begin{double(scissor.x),double(scissor.y)};
        const std::array<double,2> end{begin[0]+scissor.w,begin[1]+scissor.h};
        for (unsigned axis=0;axis<2;++axis) {
            // The accepted raw quotient is strictly inside [0,4096), even
            // allowing for f32 rounding in (quotient - 2048) * clip[axis].
            const double scale=std::abs(clip[axis]);
            if (!(scale>=0x1p-16 && scale*2047.75>limit))continue;
            const double logical=state.rect[axis],physical=axis ? state.rect[2] : state.parameters[1];
            const double aperture=axis ? 1.0 : state.rect[3],center=axis ? 0.0 : logical*0.5;
            for (const int side : {1,-1}) {
                // Expand before undoing the viewport, aperture and GS 12.4
                // conversion. Keep the same raster margin as raster_box.
                const double pixel=side==1 ? begin[axis]-4 : end[axis]+4;
                const double edge=(pixel*logical/physical-center)/aperture+center+
                    double(state.xy_kind[axis])/16-side*0.25;
                double upper=0,magnitude=0;
                for (unsigned col=0;col<4;++col) {
                    const double a=col==3 ? 1.0 : mesh.bounds[0][col],b=col==3 ? 1.0 : mesh.bounds[1][col];
                    const double weighted_w=edge*chart[col][3];
                    const double coefficient=side*(chart[col][axis]-weighted_w);
                    upper+=std::max(coefficient*a,coefficient*b);
                    magnitude+=(std::abs(chart[col][axis])+std::abs(weighted_w))*std::max(std::abs(a),std::abs(b));
                }
                // Cover the shader's separate rounded dot products and
                // multiplication by reciprocal W, including cancellation.
                if (upper < -margin(magnitude))return true;
            }
        }
        return false;
    }
    static bool supports_field(const WorldUniform &state,const scene_source::Camera &camera) {
        // Bound the longer projection / view (or billboard basis) / model chain
        // so f32 intermediate products cannot overflow before cancellation.
        const auto bounded_matrix=[](const auto &matrix) {
            return std::ranges::all_of(matrix,[](const auto &column) {
                return std::ranges::all_of(column,[](float n) {return std::abs(n)<=0x1p16f;});
            });
        };
        return bounded_matrix(state.model) && bounded_matrix(camera.view) && bounded_matrix(camera.projection) &&
            ((unsigned(state.xy_kind[2])&1u) || bounded_matrix(state.billboard));
    }
    explicit WorldSnapshotProjection(const scene_source::Matrix &sampled_chart) {
        // The shader receives these precise coefficients from the pose buffer.
        constexpr std::array rows{0u,1u,3u};
        for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col) {
            chart_[row][col]=sampled_chart[col][rows[row]];
            magnitude_[row][col]=std::abs(chart_[row][col]);
        }
    }
    WorldSnapshotProjection(const WorldUniform &state,const WorldModelUniform &model)
        :clip_(model.clip),check_clip_(model.info[0]!=0),
         check_winding_(model.info[0]==1 || model.info[0]==2 || model.info[0]==3 || model.info[0]==6 || model.info[0]==9) {
        constexpr std::array rows{0u,1u,3u};
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col)
            for (unsigned i=0;i<4;++i) {
                const auto term=double(model.camera[i][rows[row]])*state.model[col][i];
                chart_[row][col]+=term;
                magnitude_[row][col]+=std::abs(term);
            }
    }
    WorldSnapshotProjection(const WorldUniform &state,const scene_source::Camera &camera) {
        constexpr std::array rows{0u,1u,3u};
        const bool billboard=(unsigned(state.xy_kind[2])&1u)==0;
        std::array<std::array<double,4>,3> view{},magnitude{};
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col) {
            for (unsigned i=0;i<4;++i) {
                double coefficient=billboard ? state.billboard[col][i] : camera.view[col][i];
                double bound=std::abs(coefficient);
                if (billboard && col==3) {
                    // The shader transforms only the anchor by the camera view.
                    coefficient=bound=0;
                    for (unsigned k=0;k<4;++k) {
                        const auto term=double(camera.view[k][i])*state.billboard[3][k];
                        coefficient+=term;bound+=std::abs(term);
                    }
                }
                const double projection=camera.projection[i][rows[row]];
                view[row][col]+=projection*coefficient;
                magnitude[row][col]+=std::abs(projection)*bound;
            }
        }
        for (unsigned row=0;row<3;++row) for (unsigned col=0;col<4;++col)
            for (unsigned i=0;i<4;++i) {
                chart_[row][col]+=view[row][i]*state.model[col][i];
                magnitude_[row][col]+=magnitude[row][i]*std::abs(double(state.model[col][i]));
            }
    }
    // Raster writes from an undeformed rigid mesh fit its immutable local
    // envelope under the sampled pose. A pole, wrap or uncertain primitive
    // rejection (which can emit a sentinel vertex) still owns the scissor.
    scene_snapshot_batch::Rect rigid_bounds(scene_snapshot_batch::Rect full,
            const WorldUniform &state,const WorldMeshTraits &mesh) const {
        if (!mesh.finite_depth_positions || check_winding_)return full;
        const auto box=project<true>(mesh.bounds[0],mesh.bounds[1]);
        if (!box || (check_clip_ && inside(*box)!=1))return full;
        return raster_box(full,state,*box);
    }
    template<bool bounds_only=false>
    Primitive primitive(scene_snapshot_batch::Rect full,const WorldUniform &state,
            const scene_source::WorldGeometry &mesh,unsigned triangle) {
        using Topology=scene_source::WorldTopology;
        const auto local=mesh.topology==Topology::triangles ? triangle*3 : triangle;
        const unsigned first=mesh.topology==Topology::fan ? 0 : local;
        Primitive result{{full,{},false},{first,local+1,local+2}};
        if (triangle && triangle==next_triangle_ && mesh.topology!=Topology::triangles) {
            if (mesh.topology==Topology::strip) corners_[0]=corners_[1];
            corners_[1]=corners_[2];
        } else {
            corners_[0]=project(mesh.vertex(first).local);
            corners_[1]=project(mesh.vertex(local+1).local);
        }
        corners_[2]=project(mesh.vertex(local+2).local);
        next_triangle_=triangle+1;
        const auto &[a,b,c]=corners_;
        if (!a || !b || !c) return result;
        if (check_clip_) {
            const std::array clips{inside(*a),inside(*b),inside(*c)};
            if (std::ranges::find(clips,-1)!=clips.end()) return {};
            if (std::ranges::find(clips,0)!=clips.end()) return result;
        }
        if (check_winding_) {
            const auto left=product(difference((*b)[0],(*a)[0]),difference((*c)[1],(*a)[1]));
            const auto right=product(difference((*b)[1],(*a)[1]),difference((*c)[0],(*a)[0]));
            const auto area=difference(left,right);
            const bool reversed=mesh.topology==Topology::strip && (triangle&1u);
            if (reversed ? area.low()>0 : area.high()<0) return {};
            if (area.low()<=0 && area.high()>=0) return result;
        }
        result.footprint.bounds=raster_box(full,state,*a,*b,*c);
        if constexpr (bounds_only)return result;

        // Include GS truncation, the aperture/viewport f32 operations and
        // reserve a quarter pixel for raster rounding. Only unclipped
        // vertices may participate in a shared-edge proof.
        const auto center=state.rect[0]*0.5f;
        const std::array<double,2> extent{state.parameters[1],state.rect[2]};
        const std::array density{extent[0]/state.rect[0],extent[1]/state.rect[1]};
        result.footprint.inside=true;
        // Every source corner has a bounded, positive-W projection and passed
        // the program's clip/winding tests. The raster VS emits screen XY with
        // W=1, so clipping to the viewport can only remove part of this hull.
        // A shared-edge proof still requires all original vertices inside.
        result.footprint.hull=true;
        for (unsigned i=0;i<3;++i) {
            const auto &corner=*corners_[i];
            std::array<double,2> pixel{};
            for (unsigned axis=0;axis<2;++axis) {
                const auto bias=double(state.xy_kind[axis])/16;
                const auto aperture=axis ? 1.0 : double(state.rect[3]);
                const auto origin=axis ? 0.0 : double(center);
                const auto v=(corner[axis].center-bias-origin)*aperture+origin;
                pixel[axis]=v*density[axis];
                const auto error=(corner[axis].error+1.0/16)*aperture*density[axis]+
                    (std::abs(corner[axis].center)+std::abs(bias)+2*origin+
                     double(state.rect[axis]))*aperture*density[axis]*0x1p-20;
                const auto margin=error+0.25;
                result.footprint.error=std::max(result.footprint.error,margin);
                result.footprint.inside &= pixel[axis]>margin && pixel[axis]<extent[axis]-margin;
            }
            result.footprint.xy[i]={pixel[0],pixel[1]};
        }
        return result;
    }

    static bool disjoint(const Primitive &a,const Primitive &b,const scene_source::WorldGeometry &mesh) {
        using namespace scene_snapshot_batch;
        if (!snapshot_conflict(a.footprint.bounds,color,b.footprint.bounds,color)) return true;
        if (!a.footprint.inside || !b.footprint.inside) return false;
        // Equal CPU projections alone do not prove an invariant GPU edge:
        // distinct source points could round to the same chart position.
        // The ordinary model shader's position depends only on local XYZ
        // and the shared uniforms, and its clip-space output is invariant.
        for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) {
            if (a.footprint.xy[i]!=b.footprint.xy[j] || a.indices[i]==b.indices[j]) continue;
            const auto &p=mesh.vertex(a.indices[i]).local;
            const auto &q=mesh.vertex(b.indices[j]).local;
            for (unsigned axis=0;axis<3;++axis)
                if (std::bit_cast<std::uint32_t>(p[axis])!=std::bit_cast<std::uint32_t>(q[axis])) return false;
        }
        return scene_snapshot_batch::disjoint(a.footprint,b.footprint);
    }
};

} // namespace live
} // namespace ps2::renderer::gpu::hw
