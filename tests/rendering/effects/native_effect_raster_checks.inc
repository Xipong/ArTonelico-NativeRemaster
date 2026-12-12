#include "render/gpu/setup.hpp"

namespace ps2::renderer::gpu {
// Compare the retained compiler to the production source vertex compiler,
// including its source setup, channel rounding and physical sample edges.
static void effect_raster_checks() {
    using namespace hw;
    using namespace hw::live;
    using screen_source::EffectSample;
    unsigned cases=0;
    for(unsigned physical=0;physical<2;++physical)for(float scale:{1.f,.75f}) {
        scene_reset(true);
        scene_extent(physical ? 101u : 64u,physical ? 79u : 48u,64,48,scale!=1.f,scale);
        for(unsigned kind=0;kind<4;++kind)for(bool smooth:{false,true})for(bool fixed:{false,true})
        for(bool raw:{false,true})for(unsigned variation=0;variation<3;++variation)
        for(unsigned feedback=0;feedback<(kind==1 ? 2u : 1u);++feedback) {
            if(feedback && variation==2)continue;
            EffectSample sample;sample.count=kind==0 ? 3u : kind==3 ? 1u : 2u;
            const std::array<int,2> origin{512,384};
            sample.vertices[0]={origin[0]+65u,origin[1]+83u,raw ? 0xefffffffu : 0x7fffffu,0x231dc7e1u,7,43,.013f,257.234f,.517f,241};
            sample.vertices[1]={origin[0]+446u,origin[1]+191u,raw ? 0x10000003u : 3u,0xe5f12309u,201,101,17.713f,.217f,1.391f,3};
            sample.vertices[2]={origin[0]+157u,origin[1]+497u,raw ? 0x80000007u : 0xffffffu,0x806040c0u,37,11,3.719f,2.911f,.271f,113};
            if(variation==1)std::swap(sample.vertices[0],sample.vertices[1]);
            if(variation==2) {
                // Include source-scissor rejection and negative logical XY.
                // This is the numerical compiler; scene_batch retains an
                // invisible carrier when this endpoint has no cells.
                sample.vertices[0].x=0;sample.vertices[0].y=0;
                sample.vertices[1].x=16;sample.vertices[1].y=16;
            }
            std::array<renderer::Vertex,3> source{};
            for(unsigned i=0;i<sample.count;++i) {
                const auto &v=sample.vertices[i];auto &out=source[i];
                out.x=v.x;out.y=v.y;out.z=v.z;out.r=v.rgba;out.g=v.rgba>>8;out.b=v.rgba>>16;out.a=v.rgba>>24;
                out.u=v.u;out.v=v.v;out.s=v.s;out.t=v.t;out.q=v.q;out.f=v.fog;
            }
            const auto x=[&](unsigned i){return (float(source[i].x)-origin[0])/16.f;};
            const auto y=[&](unsigned i){return (float(source[i].y)-origin[1])/16.f;};
            constexpr std::array<std::uint32_t,2> scissor{63u<<16,47u<<16};
            ScenePrimitive shape;
            if(kind==0) {
                int box[4];
                if(!prim_setup::triangle(shape,box,source.data(),origin[0],origin[1],1.f,scissor[0],scissor[1],fixed,smooth))
                    throw std::runtime_error("effect compiler parity triangle unexpectedly degenerate");
            } else if(kind==1) {
                shape.geometry=ScenePrimitive::Rectangle{{x(0),y(0)},{x(1)-x(0),y(1)-y(0)}};
                prim_setup::corner_attrs(shape,0,source[0],fixed,nullptr);
                prim_setup::corner_attrs(shape,1,source[1],fixed,nullptr);shape.depth=source[1].z;
            } else if(kind==2) {
                shape.geometry=ScenePrimitive::Line{{x(0),y(0)},{x(1),y(1)},unsigned(std::max(std::abs(x(1)-x(0)),std::abs(y(1)-y(0))))};
                prim_setup::corner_attrs(shape,0,source[0],fixed,smooth ? nullptr : &source[1]);
                prim_setup::corner_attrs(shape,1,source[1],fixed,nullptr);
                shape.depth=source[0].z;shape.depth_delta[0]=float(std::int64_t(source[1].z)-source[0].z);
            } else {
                shape.geometry=ScenePrimitive::Point{{int(x(0)),int(y(0))}};
                prim_setup::corner_attrs(shape,0,source[0],fixed,nullptr);shape.depth=source[0].z;
            }
            LV.vertices.clear();LV.setups.assign(kHwSetup,0);LV.setups[10]=scissor[0];LV.setups[11]=scissor[1];
            const std::uint32_t flags=kind<2 ? 0xc0000000u : 0u;
            if(kind<2)scene_shape_vertices(shape,flags,raw);
            else scene_discrete_shape_vertices(shape,flags,raw);
            for(auto &v:LV.vertices)v.x=scene_project_x(v.x);
            if(feedback && !scene_feedback_target_edges(0,shape,false))
                throw std::runtime_error("effect compiler parity feedback unexpectedly empty");
            if(kind>=2)scene_discrete_target_edges(0,SC.chart().width,SC.chart().height,64,48);

            EffectRaster effect;effect.kind=shape.kind();effect.origin=origin;effect.indices={0,1,2};
            effect.source_scissor=scissor;effect.width=SC.chart().width;effect.height=SC.chart().height;
            effect.logical_w=64;effect.logical_h=48;effect.depth_origin=shape.depth;effect.x_scale=scale;
            effect.fixed_uv=fixed;effect.smooth=smooth;effect.raw_depth=raw;effect.feedback_edges=feedback;
            const auto actual=effect.compile(sample,flags);
            if(actual.size()!=LV.vertices.size())throw std::runtime_error("effect compiler changed source vertex count");
            Vtx sentinel{};sentinel.x=-123.25f;sentinel.y=719.5f;sentinel.si=0x789;
            std::vector<Vtx> appended{sentinel};effect.compile_into(sample,flags,appended);
            if(appended.size()!=actual.size()+1 || std::memcmp(&appended.front(),&sentinel,sizeof(Vtx)) ||
               (!actual.empty() && std::memcmp(appended.data()+1,actual.data(),actual.size()*sizeof(Vtx))))
                throw std::runtime_error("effect compiler changed an earlier range while appending");
            for(unsigned i=0;i<actual.size();++i)if(std::memcmp(&actual[i],&LV.vertices[i],sizeof(Vtx))) {
                const auto &a=actual[i],&b=LV.vertices[i];
                std::fprintf(stderr,"effect parity kind=%u smooth=%u fixed=%u raw=%u variation=%u feedback=%u scale=%g physical=%u vertex=%u actual=(%g %g %g %g %g %g %g %g %g %g %g %u) expected=(%g %g %g %g %g %g %g %g %g %g %g %u)\n",
                    kind,unsigned(smooth),unsigned(fixed),unsigned(raw),variation,feedback,scale,physical,i,
                    a.x,a.y,a.z,a.r,a.g,a.b,a.a,a.s,a.t,a.q,a.fog,a.si,
                    b.x,b.y,b.z,b.r,b.g,b.b,b.a,b.s,b.t,b.q,b.fog,b.si);
                throw std::runtime_error("retained effect compiler changed exact source vertex arithmetic");
            }
            ++cases;
        }
    }
    // At 4x resolution a 3/4-width projected logical cell owns three
    // physical samples even when both X endpoints share the integer part.
    EffectRaster cell;
    cell.width=256;
    cell.height=192;
    cell.logical_w=64;
    cell.logical_h=48;
    cell.x_scale=.75f;
    cell.source_scissor={63u<<16,47u<<16};
    cell.indices={0,1,2};
    EffectSample sample;
    sample.vertices[1].x=16;
    for(auto kind:{ScenePrimitive::Kind::point,ScenePrimitive::Kind::line}) {
        cell.kind=kind;
        sample.count=kind==ScenePrimitive::Kind::point ? 1u : 2u;
        const auto quad=cell.compile(sample,0);
        if(quad.size()!=6 || quad[0].x!=8.f || quad[4].x!=8.75f || quad[4].y!=1.f)
            throw std::runtime_error("widescreen projection dropped a fractional effect cell");
    }
    scene_reset(true);
    std::cout<<"PASS effect vertex compiler: "<<cases<<" exact source parity cases, triangle/sprite/line/point, fixed/STQ, raw depth, wide and fractional physical charts\n";
}
} // namespace ps2::renderer::gpu
