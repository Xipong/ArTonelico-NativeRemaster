#pragma once

#include "raster.hpp"
#include "../scene_snapshot_batch.hpp"
#include "at1_effect_geometry.hpp"

namespace ps2::renderer::gpu::hw::internal {

// The same conservative physical raster apron as ordinary Screen admission.
// Use the vertices actually supplied to the unit-W raster program, after
// widescreen projection and logical-cell/feedback edge adjustments. A
// nonfinite coordinate cannot authorize narrowing or skipping a draw.
inline scene_snapshot_batch::Rect sampled_screen_bounds(std::span<const Vtx> vertices,
        scene_snapshot_batch::Rect scissor,unsigned width,unsigned height,unsigned logical_w,unsigned logical_h) noexcept {
    if(vertices.empty() || !scissor.area())return {};
    if(!logical_w || !logical_h)return scissor;
    std::array<double,2> lo{vertices.front().x,vertices.front().y},hi=lo;
    for(const auto &v:vertices) {
        if(!std::isfinite(v.x) || !std::isfinite(v.y))return scissor;
        lo[0]=std::min(lo[0],double(v.x));hi[0]=std::max(hi[0],double(v.x));
        lo[1]=std::min(lo[1],double(v.y));hi[1]=std::max(hi[1],double(v.y));
    }
    const std::array ratio{double(width)/logical_w,double(height)/logical_h};
    std::array<std::uint32_t,4> box{scissor.x,scissor.y,scissor.w,scissor.h};
    for(unsigned axis=0;axis<2;++axis) {
        const auto first=std::max(double(box[axis]),std::floor(lo[axis]*ratio[axis])-scene_snapshot_batch::raster_pad);
        const auto end=std::min(double(box[axis])+box[axis+2],std::ceil(hi[axis]*ratio[axis])+scene_snapshot_batch::raster_pad);
        if(end<=first)return {};
        box[axis]=static_cast<std::uint32_t>(first);
        box[axis+2]=static_cast<std::uint32_t>(end-first);
    }
    return {box[0],box[1],box[2],box[3]};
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
                const auto edge=[](float at,unsigned pixels,unsigned logical) {
                    const auto sample=std::clamp(std::ceil(double(at)*pixels/logical-.5),0.,double(pixels));
                    return float(sample*logical/pixels);
                };
                const auto x_edge=[&](float at) {
                    return edge(float(::at1::camera::project_x(std::ceil(at),logical_w,x_scale)),width,logical_w);
                };
                const auto x0=x_edge(left),x1=x_edge(right);
                const auto y0=edge(std::ceil(top),height,logical_h),y1=edge(std::ceil(bottom),height,logical_h);
                const std::array<std::array<float,2>,6> xy{{{x0,y0},{x1,y0},{x0,y1},{x1,y0},{x1,y1},{x0,y1}}};
                for(unsigned i=0;i<xy.size();++i) {out[begin+i].x=xy[i][0];out[begin+i].y=xy[i][1];}
            }
        } else {
            const auto &a=vertex(0),&b=kind==ScenePrimitive::Kind::line ? vertex(1) : a;
            const auto x0=x(a),y0=y(a),dx=x(b)-x0,dy=y(b)-y0;
            const auto steps=kind==ScenePrimitive::Kind::line ? unsigned(std::max(std::abs(dx),std::abs(dy))) : 0u;
            if(steps>8192)return;
            const auto first=uv(a),last=uv(b);
            const auto channel=[](unsigned first,unsigned last,float phase) {
                const auto delta=float(last)-float(first);
                volatile float product=delta*phase;
                return unsigned(float(first)+product);
            };
            float previous_x=INFINITY,previous_y=INFINITY;
            for(unsigned k=0;k<std::max(steps,1u);++k) {
                const auto t=steps ? float(k)/steps : 0.f;
                const auto px=kind==ScenePrimitive::Kind::line ? std::round(x0+dx*t) : std::trunc(x0);
                const auto py=kind==ScenePrimitive::Kind::line ? std::round(y0+dy*t) : std::trunc(y0);
                if(px<float(source_scissor[0]&65535u) || px>float(source_scissor[0]>>16) ||
                   py<float(source_scissor[1]&65535u) || py>float(source_scissor[1]>>16) ||
                   (px==previous_x && py==previous_y))continue;
                previous_x=px;previous_y=py;
                auto rgba=b.rgba;
                if(smooth) {
                    rgba=0;
                    for(unsigned shift=0;shift<32;shift+=8)
                        rgba|=channel((a.rgba>>shift)&255u,(b.rgba>>shift)&255u,t)<<shift;
                }
                const auto delta=float(std::int64_t(b.z)-std::int64_t(a.z));
                const auto dz=std::floor(delta*t);
                const auto depth=std::uint32_t(std::clamp(double(a.z)+dz,0.,double(UINT32_MAX)));
                // The source exports its rounded delta independently from
                // integer Z, including -0 for a descending line's first cell.
                const auto relative=a.z==depth_origin ? dz : float(double(a.z)-depth_origin+double(dz));
                const std::array stq{first[0]*(1-t)+last[0]*t,first[1]*(1-t)+last[1]*t,first[2]*(1-t)+last[2]*t};
                const auto fog=float(channel(a.fog,b.fog,t));
                emit(px,py,depth,rgba,stq,fog,relative);emit(px+1,py,depth,rgba,stq,fog,relative);emit(px,py+1,depth,rgba,stq,fog,relative);
                emit(px+1,py,depth,rgba,stq,fog,relative);emit(px+1,py+1,depth,rgba,stq,fog,relative);emit(px,py+1,depth,rgba,stq,fog,relative);
            }
            const auto edge=[](float at,unsigned pixels,unsigned logical) {
                const auto clipped=unsigned(std::clamp(at,0.f,float(logical)));
                const auto cell=(2ull*clipped*pixels+logical-1)/(2ull*logical);
                return float(double(cell)*logical/pixels);
            };
            for(auto &v:std::span(out).subspan(begin)) {v.x=edge(v.x,width,logical_w);v.y=edge(v.y,height,logical_h);}
        }
    }

    std::vector<Vtx> compile(const screen_source::EffectSample &sample,std::uint32_t setup) const {
        std::vector<Vtx> out;
        compile_into(sample,setup,out);
        return out;
    }
};

} // namespace ps2::renderer::gpu::hw::internal
