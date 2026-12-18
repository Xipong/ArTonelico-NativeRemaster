#pragma once

#include "raster.hpp"
#include "../scene_snapshot_batch.hpp"
#include "at1_effect_geometry.hpp"

namespace ps2::renderer::gpu::hw::internal {

// Source copies, damage repair and sampled effects all rasterize the
// projected unit-W vertices. Scale their extrema once, retaining a physical
// pixel for transform and raster rounding on each side.
struct ScreenExtent {
    std::array<float,2> lo,hi;
    bool finite=true;

    explicit ScreenExtent(std::span<const Vtx> vertices) noexcept
        :lo{vertices.front().x,vertices.front().y},hi(lo) {
        for(const auto &v:vertices) {
            if(!std::isfinite(v.x) || !std::isfinite(v.y)) {
                finite=false;
                break;
            }
            lo[0]=std::min(lo[0],v.x);
            lo[1]=std::min(lo[1],v.y);
            hi[0]=std::max(hi[0],v.x);
            hi[1]=std::max(hi[1],v.y);
        }
    }

    bool inside(unsigned width,unsigned height) const noexcept {
        return finite && lo[0]>=0 && lo[1]>=0 && double(hi[0])<=width && double(hi[1])<=height;
    }

    scene_snapshot_batch::Rect clip(scene_snapshot_batch::Rect scissor,std::array<double,2> scale,
                                    bool *clipped=nullptr,float dx=0) const noexcept {
        if(!finite)return scissor;
        std::array box{scissor.x,scissor.y,scissor.w,scissor.h};
        for(unsigned axis=0;axis<2;++axis) {
            const float shift=axis ? 0.f : dx;
            const auto left=std::floor((lo[axis]+shift)*scale[axis])-scene_snapshot_batch::raster_pad;
            const auto right=std::ceil((hi[axis]+shift)*scale[axis])+scene_snapshot_batch::raster_pad;
            const auto first=std::max(double(box[axis]),left);
            const auto end=std::min(double(box[axis])+box[axis+2],right);
            if(end<=first)return {};
            if(clipped && (first!=left || end!=right))*clipped=true;
            box[axis]=static_cast<std::uint32_t>(first);
            box[axis+2]=static_cast<std::uint32_t>(end-first);
        }
        return {box[0],box[1],box[2],box[3]};
    }
};

inline scene_snapshot_batch::Rect sampled_screen_bounds(std::span<const Vtx> vertices,
        scene_snapshot_batch::Rect scissor,unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) noexcept {
    if(vertices.empty() || !scissor.area())return {};
    if(!logical_w || !logical_h)return scissor;
    return ScreenExtent(vertices).clip(scissor,{double(width)/logical_w,double(height)/logical_h});
}

// Projected cells can have fractional edges even when their source XY
// are integers. Snap the four edges once per quad, after projection.
inline unsigned projected_sample_start(float edge,unsigned pixels,unsigned logical) {
    return unsigned(std::clamp(std::ceil(double(edge)*pixels/logical-.5),0.,double(pixels)));
}

inline bool snap_screen_cell(std::span<Vtx,6> quad,unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) {
    const auto edge=[](float at,unsigned pixels,unsigned logical) {
        return float(double(projected_sample_start(at,pixels,logical))*logical/pixels);
    };
    const float x0=edge(quad[0].x,width,logical_w),x1=edge(quad[4].x,width,logical_w);
    const float y0=edge(quad[0].y,height,logical_h),y1=edge(quad[4].y,height,logical_h);
    quad[0].x=quad[2].x=quad[5].x=x0;
    quad[1].x=quad[3].x=quad[4].x=x1;
    quad[0].y=quad[1].y=quad[3].y=y0;
    quad[2].y=quad[4].y=quad[5].y=y1;
    return x0!=x1 && y0!=y1;
}

inline void snap_screen_cells(std::span<Vtx> cells,unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) {
    for(;!cells.empty();cells=cells.subspan(6))
        snap_screen_cell(cells.first<6>(),width,height,logical_w,logical_h);
}

// Both authored and sampled lines interpolate attributes once per source
// cell. A moving effect still references the original setup's Z origin.
inline void append_screen_cells(std::vector<Vtx> &out,const ScenePrimitive &r,unsigned setup,
        unsigned clip_x,unsigned clip_y,bool raw_depth,unsigned depth_origin) {
    const auto *line=std::get_if<ScenePrimitive::Line>(&r.geometry);
    const auto *point=std::get_if<ScenePrimitive::Point>(&r.geometry);
    if(!line && !point)return;
    const auto steps=line ? line->steps : 0u;
    float previous_x=INFINITY,previous_y=INFINITY;
    for(unsigned k=0;k<std::max(steps,1u);++k) {
        const float t=steps ? float(k)/steps : 0.f;
        const auto coord=[&](unsigned i) {
            return line ? std::round(line->first[i]+(line->last[i]-line->first[i])*t) : float(point->position[i]);
        };
        const float x=coord(0),y=coord(1);
        // A wider viewport must not resurrect source-scissored steps.
        if(x<float(clip_x&65535u) || x>float(clip_x>>16) || y<float(clip_y&65535u) || y>float(clip_y>>16) ||
           (x==previous_x && y==previous_y))continue;
        previous_x=x;
        previous_y=y;
        auto rgba=r.rgba[0];
        auto stq=r.stq[0];
        float fog=r.fog[0];
        if(line) {
            const auto channel=[&](unsigned a,unsigned b) {
                volatile float product=(float(b)-float(a))*t;
                return unsigned(float(a)+product);
            };
            rgba=0;
            for(unsigned shift=0;shift<32;shift+=8)
                rgba|=channel((r.rgba[0]>>shift)&255u,(r.rgba[1]>>shift)&255u)<<shift;
            for(unsigned i=0;i<3;++i)stq[i]=stq[i]*(1-t)+r.stq[1][i]*t;
            fog=float(channel(r.fog[0],r.fog[1]));
        }
        const float dz=line ? std::floor(r.depth_delta[0]*t) : 0.f;
        const auto begin=out.size();
        corner(out,x,y,double(r.depth)+dz,rgba,stq[0],stq[1],stq[2],fog,setup);
        // Preserve -0 on the first step of a descending line.
        if(raw_depth)out.back().z=r.depth==depth_origin ? dz : float(double(r.depth)-depth_origin+dz);
        const auto cell=out.back();
        out.resize(begin+6,cell);
        out[begin+1].x=out[begin+3].x=out[begin+4].x=x+1;
        out[begin+2].y=out[begin+4].y=out[begin+5].y=y+1;
    }
}

// One immutable source shape, with the original vertex ordering and material
// chart. A sampled buffer contains only these small moving shapes; static
// Screen geometry and all texture/setup buffers retain their allocations.
struct EffectRaster {
    std::shared_ptr<const screen_source::EffectGeometry> geometry;
    std::vector<Vtx> authored_vertices;
    std::array<std::uint8_t,3> indices{};
    ScenePrimitive::Kind kind{};
    std::array<int,2> origin{};
    std::array<std::uint32_t,2> source_scissor{};
    unsigned width{},height{},logical_w{},logical_h{},depth_origin{};
    float x_scale{1};
    bool fixed_uv{},smooth{},raw_depth{},cell_centers{},feedback_edges{};
    bool translation_base{}; // proved once against the authored vertex bytes

    std::array<std::uint32_t,14> recipe() const noexcept {
        return {std::uint32_t(kind),std::uint32_t(indices[0])|(std::uint32_t(indices[1])<<8)|(std::uint32_t(indices[2])<<16),
            std::uint32_t(origin[0]),std::uint32_t(origin[1]),source_scissor[0],source_scissor[1],
            width,height,logical_w,logical_h,depth_origin,std::bit_cast<std::uint32_t>(x_scale),
            unsigned(fixed_uv)|(unsigned(smooth)<<1)|(unsigned(raw_depth)<<2)|(unsigned(cell_centers)<<3)|(unsigned(feedback_edges)<<4),
            authored_vertices.empty() ? 0u : authored_vertices.front().si&0xc0000000u};
    }

    std::array<float,2> triangle_xy(const screen_source::Vertex &v) const noexcept {
        const auto x=(float(v.x)-float(origin[0]))/16.f;
        const auto y=(float(v.y)-float(origin[1]))/16.f;
        return {float(::at1::camera::project_x(x,logical_w,x_scale)),y};
    }

    Vtx triangle_vertex(const screen_source::EffectSample &sample,std::uint32_t setup,unsigned i) const {
        const auto &v=sample.vertices[indices[i]];
        const auto xy=triangle_xy(v);
        const auto rgba=smooth ? v.rgba : sample.vertices[indices[2]].rgba;
        Vtx out{};
        out.x=xy[0];out.y=xy[1];
        out.z=raw_depth ? float(std::int64_t(v.z)-depth_origin) : float(std::min(v.z,0xffffffu))/16777216.f;
        out.r=float(rgba&255u);out.g=float((rgba>>8)&255u);out.b=float((rgba>>16)&255u);out.a=float(rgba>>24);
        out.s=fixed_uv ? float(v.u) : v.s;out.t=fixed_uv ? float(v.v) : v.t;out.q=fixed_uv ? 1.f : v.q;
        out.fog=float(v.fog);out.si=setup;
        return out;
    }

    bool prove_translation_base() const {
        if(kind!=ScenePrimitive::Kind::triangle || authored_vertices.size()!=3 || feedback_edges || cell_centers ||
           !geometry || std::ranges::any_of(indices,[&](unsigned i){return i>=geometry->count;}))return false;
        const screen_source::EffectSample sample{geometry->endpoint,geometry->count};
        for(unsigned i=0;i<3;++i) {
            const auto v=triangle_vertex(sample,authored_vertices[i].si,i);
            if(std::memcmp(&v,&authored_vertices[i],sizeof(Vtx)))return false;
        }
        return true;
    }

    struct Translation {
        std::uint32_t packed{};
        scene_snapshot_batch::Rect bounds;
    };

    // The sample itself remains the image/dependency oracle. A common shift
    // can be encoded in the direct draw's firstInstance without a uniform
    // update. Certify *every* vertex against the original float arithmetic;
    // deformations, changed attributes and unrepresentable offsets fall back.
    std::optional<Translation> translation(const screen_source::EffectSample &sample,
            scene_snapshot_batch::Rect scissor) const {
        if(!translation_base || sample.count!=geometry->count)return {};
        auto attributes=sample;
        for(unsigned i=0;i<sample.count;++i) {
            attributes.vertices[i].x=geometry->endpoint[i].x;
            attributes.vertices[i].y=geometry->endpoint[i].y;
        }
        if(!screen_source::same_effect_upload(attributes,{geometry->endpoint,geometry->count}))return {};
        std::array<Vtx,3> positions{};
        std::array<int,2> delta{};
        for(unsigned i=0;i<3;++i) {
            const auto xy=triangle_xy(sample.vertices[indices[i]]);
            const auto &base=authored_vertices[i];
            const std::array before{base.x,base.y};
            for(unsigned axis=0;axis<2;++axis) {
                if(!std::isfinite(xy[axis]) || !std::isfinite(before[axis]))return {};
                if(!i) {
                    const auto units=(double(xy[axis])-double(before[axis]))*64.0;
                    if(units<-16384.0 || units>16383.0 || std::trunc(units)!=units)return {};
                    delta[axis]=int(units);
                }
                const auto shifted=before[axis]+float(delta[axis])*(1.f/64.f);
                if(std::bit_cast<std::uint32_t>(shifted)!=std::bit_cast<std::uint32_t>(xy[axis]))return {};
            }
            positions[i].x=xy[0];positions[i].y=xy[1];
        }
        const auto bounds=sampled_screen_bounds(positions,scissor,width,height,logical_w,logical_h);
        if(!bounds.area())return {};
        // Two biased signed 15-bit fields keep gl_InstanceIndex nonnegative.
        const auto packed=std::uint32_t(delta[0]+16384)|(std::uint32_t(delta[1]+16384)<<15);
        return Translation{packed,bounds};
    }

    struct Morph {
        std::shared_ptr<const screen_source::EffectSegment> segment;
        std::uint32_t phase{};
        scene_snapshot_batch::Rect bounds;
        std::shared_ptr<const screen_source::EffectPerspectiveKeys> perspective;
    };

    static std::uint32_t morph_component(std::uint32_t a,std::uint32_t b,std::uint32_t phase,
                                         std::uint32_t rounding=0) noexcept {
        // a,b are <=65535. Their weighted sum fits uint32, with rounding
        // used only for byte colors. This is the exact shader integer path.
        return (a*(65536u-phase)+b*phase+rounding)>>16;
    }

    static std::uint32_t morph_rgba(std::uint32_t a,std::uint32_t b,std::uint32_t phase) noexcept {
        std::uint32_t result{};
        for(unsigned shift=0;shift<32;shift+=8)
            result|=morph_component((a>>shift)&255u,(b>>shift)&255u,phase,32768u)<<shift;
        return result;
    }

    static bool same_morph_attributes(const Vtx &a,const Vtx &b) noexcept {
        return std::bit_cast<std::uint32_t>(a.z)==std::bit_cast<std::uint32_t>(b.z) &&
            std::bit_cast<std::uint32_t>(a.s)==std::bit_cast<std::uint32_t>(b.s) &&
            std::bit_cast<std::uint32_t>(a.t)==std::bit_cast<std::uint32_t>(b.t) &&
            std::bit_cast<std::uint32_t>(a.q)==std::bit_cast<std::uint32_t>(b.q) &&
            std::bit_cast<std::uint32_t>(a.fog)==std::bit_cast<std::uint32_t>(b.fog);
    }

    // General deformation and color fade can keep both endpoint operands
    // resident. The usual homogeneous CPU sampler remains authoritative:
    // this specialization is selected only when integer interpolation of
    // the two *quantized* keys reproduces its exact selected raster values.
    // In particular, changing perspective or camera need not be linear.
    std::optional<Morph> morph(const screen_source::EffectSample &sample,
            const screen_source::EffectInterval &interval,scene_snapshot_batch::Rect scissor) const {
        if(!translation_base || !interval.segment || !std::isfinite(interval.phase) ||
           interval.phase<0.f || interval.phase>1.f || (x_scale!=1.f && x_scale!=.75f) ||
           logical_w>65535 || std::ranges::any_of(origin,[](int n){return n<-65535 || n>65535;}))return {};
        const auto &segment=*interval.segment;
        const screen_source::EffectSample from{segment.from.endpoint,segment.from.count},to{segment.to.endpoint,segment.to.count};
        if(!visual_state::ordered(segment.begin,segment.end) ||
           from.count!=geometry->count || to.count!=from.count || sample.count!=from.count)return {};
        bool rigid=true;
        const auto dx=std::int64_t(to.vertices[indices[0]].x)-from.vertices[indices[0]].x;
        const auto dy=std::int64_t(to.vertices[indices[0]].y)-from.vertices[indices[0]].y;
        std::array<Vtx,3> target;
        for(unsigned i=0;i<3;++i) {
            const auto idx=indices[i],color_idx=smooth ? idx : indices[2];
            const auto &a=from.vertices[idx],&b=to.vertices[idx],&c=sample.vertices[idx];
            if(a.x>65535 || a.y>65535 || b.x>65535 || b.y>65535 || c.x>65535 || c.y>65535)return {};
            rigid &= std::int64_t(b.x)-a.x==dx && std::int64_t(b.y)-a.y==dy &&
                from.vertices[color_idx].rgba==to.vertices[color_idx].rgba;
            const auto first=triangle_vertex(from,0,i),last=triangle_vertex(to,0,i);
            target[i]=triangle_vertex(sample,0,i);
            if(!same_morph_attributes(first,last) || !same_morph_attributes(first,target[i]))return {};
        }
        // A changing W requires a rational, not screen-linear, key pair.
        // Prepare its immutable numerators once on the render owner.
        std::shared_ptr<const screen_source::EffectPerspectiveKeys> perspective;
        if(auto *sampler=visual_state::active_scene_sampler)
            perspective=sampler->effect_perspective(interval.segment,[&] {return screen_source::effect_perspective_keys(segment);});
        else if(auto keys=screen_source::effect_perspective_keys(segment))
            perspective=std::make_shared<const screen_source::EffectPerspectiveKeys>(*keys);
        // A rigid shift with constant weights has a cheaper one-key path.
        if(rigid && !perspective)return {};
        const auto q=int(std::lround(double(interval.phase)*65536.0));
        for(const auto correction:{0,-1,1}) {
            if((q==0 || q==65536) && correction)continue;
            if(q+correction<0 || q+correction>65536)continue;
            const auto phase=std::uint32_t(q+correction);
            bool exact=true;
            for(unsigned i=0;i<3 && exact;++i) {
                const auto idx=indices[i],color_idx=smooth ? idx : indices[2];
                const auto &a=from.vertices[idx],&b=to.vertices[idx],&c=sample.vertices[idx];
                auto x=morph_component(a.x,b.x,phase),y=morph_component(a.y,b.y,phase);
                if(perspective) {
                    const auto &key=perspective->points[idx];
                    x=screen_source::effect_rational_component(key.numerator[0],key.numerator[2],key.weights,phase);
                    y=screen_source::effect_rational_component(key.numerator[1],key.numerator[3],key.weights,phase);
                }
                const auto rgba=morph_rgba(from.vertices[color_idx].rgba,to.vertices[color_idx].rgba,phase);
                const int ix=(int(x)-origin[0])*(x_scale==1.f ? 4 : 3)+(x_scale==1.f ? 0 : int(logical_w)*8);
                const int iy=(int(y)-origin[1])*4;
                exact=x==c.x && y==c.y && rgba==sample.vertices[color_idx].rgba &&
                    std::bit_cast<std::uint32_t>(float(ix)*(1.f/64.f))==std::bit_cast<std::uint32_t>(target[i].x) &&
                    std::bit_cast<std::uint32_t>(float(iy)*(1.f/64.f))==std::bit_cast<std::uint32_t>(target[i].y);
            }
            if(exact) {
                const auto bounds=sampled_screen_bounds(target,scissor,width,height,logical_w,logical_h);
                if(bounds.area())return Morph{interval.segment,phase,bounds,perspective};
                return {};
            }
        }
        return {};
    }

    std::array<EffectMorphVertex,3> morph_vertices(const screen_source::EffectSegment &segment,std::uint32_t setup) const {
        const screen_source::EffectSample from{segment.from.endpoint,segment.from.count},to{segment.to.endpoint,segment.to.count};
        const std::array chart{std::uint32_t(origin[0]),std::uint32_t(origin[1]),x_scale==1.f ? 4u : 3u,
            x_scale==1.f ? 0u : logical_w*8u};
        std::array<EffectMorphVertex,3> vertices;
        for(unsigned i=0;i<3;++i) {
            const auto idx=indices[i],color_idx=smooth ? idx : indices[2];
            const auto &a=from.vertices[idx],&b=to.vertices[idx];
            const auto base=triangle_vertex(from,setup,i);
            vertices[i]={{a.x|(a.y<<16),b.x|(b.y<<16),from.vertices[color_idx].rgba,to.vertices[color_idx].rgba},
                base.z,chart,base.s,base.t,base.q,base.fog,setup};
        }
        return vertices;
    }

    std::array<EffectPerspectiveVertex,3> perspective_vertices(const Morph &morph,std::uint32_t setup) const {
        const auto &segment=*morph.segment;
        const screen_source::EffectSample from{segment.from.endpoint,segment.from.count},to{segment.to.endpoint,segment.to.count};
        const std::array chart{std::uint32_t(origin[0]),std::uint32_t(origin[1]),x_scale==1.f ? 4u : 3u,
            x_scale==1.f ? 0u : logical_w*8u};
        std::array<EffectPerspectiveVertex,3> vertices;
        for(unsigned i=0;i<3;++i) {
            const auto idx=indices[i],color_idx=smooth ? idx : indices[2];
            const auto &key=morph.perspective->points[idx];
            const auto base=triangle_vertex(from,setup,i);
            vertices[i]={key.numerator,base.z,chart,base.s,base.t,base.q,base.fog,setup,
                {from.vertices[color_idx].rgba,to.vertices[color_idx].rgba},key.weights};
        }
        return vertices;
    }

    bool camera_recipe() const noexcept {
        return translation_base && kind==ScenePrimitive::Kind::triangle && !raw_depth &&
            (x_scale==1.f || x_scale==.75f) && logical_w<=65535 &&
            std::ranges::all_of(origin,[](int n){return n>=-65535 && n<=65535;});
    }
    scene_snapshot_batch::Rect camera_bounds(const std::array<double,4> &raw,
                                               scene_snapshot_batch::Rect scissor) const noexcept {
        std::array<Vtx,2> corners{};
        for(unsigned i=0;i<2;++i) {
            const auto x=(raw[2*i]-origin[0])/16.;
            const auto y=(raw[2*i+1]-origin[1])/16.;
            // Bound the final conversion to logical float and its projection.
            const auto apron=i ? 1.f : -1.f;
            corners[i].x=float(::at1::camera::project_x(x,logical_w,x_scale))+apron;
            corners[i].y=float(y)+apron;
        }
        return sampled_screen_bounds(corners,scissor,width,height,logical_w,logical_h);
    }
    std::array<EffectCameraVertex,3> camera_vertices(const screen_source::EffectCameraInput &camera,
                                                     std::uint32_t setup) const {
        const auto &from=camera.first(*geometry),&to=camera.last(*geometry);
        const screen_source::EffectSample a{from.endpoint,from.count},b{to.endpoint,to.count};
        const std::array chart{std::uint32_t(origin[0]),std::uint32_t(origin[1]),x_scale==1.f ? 4u : 3u,
            x_scale==1.f ? 0u : logical_w*8u};
        std::array<EffectCameraVertex,3> result;
        for(unsigned i=0;i<3;++i) {
            const auto x=triangle_vertex(a,setup,i),y=triangle_vertex(b,setup,i);
            const auto index=indices[i],color=smooth ? index : indices[2];
            result[i]={from.positions[index],to.positions[index],chart,{from.endpoint[color].rgba,to.endpoint[color].rgba},
                {x.s,x.t,x.q},{y.s,y.t,y.q},std::uint32_t(from.endpoint[index].fog)|(std::uint32_t(to.endpoint[index].fog)<<8),
                setup,unsigned(from.depth)|(unsigned(fixed_uv)<<2)};
        }
        return result;
    }

    void compile_into(const screen_source::EffectSample &sample,std::uint32_t setup,std::vector<Vtx> &out) const {
        const auto begin=out.size();
        const auto vertex=[&](unsigned i)->const screen_source::Vertex & {return sample.vertices[indices[i]];};
        const auto x=[&](const auto &v){return (float(v.x)-float(origin[0]))/16.f;};
        const auto y=[&](const auto &v){return (float(v.y)-float(origin[1]))/16.f;};
        const auto uv=[&](const auto &v){return std::array{fixed_uv ? float(v.u) : v.s,fixed_uv ? float(v.v) : v.t,fixed_uv ? 1.f : v.q};};
        const auto raw_z=[&](std::uint32_t z){return float(std::int64_t(z)-depth_origin);};
        const auto emit=[&](float px,float py,std::uint32_t z,std::uint32_t rgba,std::array<float,3> stq,float fog,float dz) {
            Vtx v{};
            v.x=float(::at1::camera::project_x(px,logical_w,x_scale));v.y=py;
            v.z=raw_depth ? dz : float(std::min(z,0xffffffu))/16777216.f;
            v.r=float(rgba&255u);v.g=float((rgba>>8)&255u);v.b=float((rgba>>16)&255u);v.a=float(rgba>>24);
            v.s=stq[0];v.t=stq[1];v.q=stq[2];v.fog=fog;v.si=setup;out.push_back(v);
        };
        if(kind==ScenePrimitive::Kind::triangle) {
            for(unsigned i=0;i<3;++i)out.push_back(triangle_vertex(sample,setup,i));
        } else if(kind==ScenePrimitive::Kind::rectangle) {
            const auto &a=vertex(0),&b=vertex(1);
            const auto left=x(a),top=y(a),right=x(b),bottom=y(b);
            auto first=uv(a),last=uv(b);
            if(cell_centers && right!=left && bottom!=top) {
                const auto du=.5f*(last[0]-first[0])/(right-left),dv=.5f*(last[1]-first[1])/(bottom-top);
                first[0]-=du;last[0]-=du;first[1]-=dv;last[1]-=dv;
            }
            const auto quad=[&](float px,float py,float s,float t){emit(px,py,b.z,b.rgba,{s,t,last[2]},float(b.fog),raw_z(b.z));};
            quad(left,top,first[0],first[1]);quad(right,top,last[0],first[1]);quad(left,bottom,first[0],last[1]);
            quad(right,top,last[0],first[1]);quad(right,bottom,last[0],last[1]);quad(left,bottom,first[0],last[1]);
            if(feedback_edges) {
                auto quad_vertices=std::span(out).subspan(begin).first<6>();
                quad_vertices[0].x=float(::at1::camera::project_x(std::ceil(left),logical_w,x_scale));
                quad_vertices[0].y=std::ceil(top);
                quad_vertices[4].x=float(::at1::camera::project_x(std::ceil(right),logical_w,x_scale));
                quad_vertices[4].y=std::ceil(bottom);
                snap_screen_cell(quad_vertices,width,height,logical_w,logical_h);
            }
        } else {
            const auto &a=vertex(0);
            ScenePrimitive shape;
            shape.depth=a.z;
            shape.rgba[0]=a.rgba;
            shape.stq[0]=uv(a);
            shape.fog[0]=a.fog;
            if(kind==ScenePrimitive::Kind::line) {
                const auto &b=vertex(1);
                const auto length=std::max(std::abs(x(b)-x(a)),std::abs(y(b)-y(a)));
                if(length>8192)return;
                shape.geometry=ScenePrimitive::Line{{x(a),y(a)},{x(b),y(b)},unsigned(length)};
                shape.depth_delta[0]=float(std::int64_t(b.z)-a.z);
                if(!smooth)shape.rgba[0]=b.rgba;
                shape.rgba[1]=b.rgba;
                shape.stq[1]=uv(b);
                shape.fog[1]=b.fog;
            } else shape.geometry=ScenePrimitive::Point{{int(x(a)),int(y(a))}};
            append_screen_cells(out,shape,setup,source_scissor[0],source_scissor[1],raw_depth,depth_origin);
            auto cells=std::span(out).subspan(begin);
            for(auto &v:cells)v.x=float(::at1::camera::project_x(v.x,logical_w,x_scale));
            snap_screen_cells(cells,width,height,logical_w,logical_h);
        }
    }

    std::vector<Vtx> compile(const screen_source::EffectSample &sample,std::uint32_t setup) const {
        std::vector<Vtx> out;
        compile_into(sample,setup,out);
        return out;
    }
};

} // namespace ps2::renderer::gpu::hw::internal
