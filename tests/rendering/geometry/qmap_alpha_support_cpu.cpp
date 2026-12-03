#include "native_image_resources.hpp"
#include "qmap_alpha_support.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {
using namespace ps2::renderer::gpu::hw;
namespace coverage=qmap_alpha_support;
namespace scene=ps2::scene_source;
constexpr int extent=32;
constexpr std::array faces{std::array{0u,1u,2u},std::array{1u,2u,3u}};

std::vector<std::uint32_t> decode_palette(unsigned foreground,unsigned background=0) {
    native_image::Image indices;
    indices.format=0x13;
    indices.width=indices.height=extent;
    indices.samples.resize(extent*extent);
    native_image::Palette palette;
    palette.valid.set(0);
    palette.valid.set(1);
    palette.valid.set(2);
    palette.entries[0]=0x00b1cafeu|(background<<24);
    palette.entries[1]=(foreground<<24)|0x003820ffu;
    palette.entries[2]=0x8056789au;
    for(unsigned y=10;y<23;++y)for(unsigned x=5;x<14;++x)
        indices.samples[y*extent+x]=(x==5 || x==13) ? 1u : 2u;
    for(unsigned y=6;y<19;++y)for(unsigned x=20;x<25;++x)
        indices.samples[y*extent+x]=1;
    auto rgba=native_image::decode(indices,&palette,0,false,extent,extent);
    assert(rgba);
    return std::move(*rgba);
}

coverage::Image archive_opacity(const std::vector<std::uint32_t> &pixels) {
    coverage::Image image;
    assert(image.allocate(extent,extent));
    for(unsigned i=0;i<pixels.size();++i)image.set_alpha(i,pixels[i]>>24);
    return image;
}

std::array<std::uint32_t,60> authored_setup(unsigned mode) {
    std::array<std::uint32_t,60> setup{};
    setup[0]=2u|8u|16u|64u|512u|2048u|8192u|16384u;
    setup[3]=1;
    setup[7]=5u|(1u<<4)|(2u<<8)|(1u<<14)|(1u<<18)|(mode<<24)|(mode<<26);
    setup[8]=64;
    setup[14]=0x13;
    setup[15]=5u|(5u<<8);
    setup[18]=setup[19]=(mode==3 ? 31u : 1u)|(mode==2 ? 30u<<16 : 0u);
    return setup;
}

unsigned reference_address(int value,unsigned mode) {
    if(mode==0 || mode==3) {
        while(value<0)value+=extent;
        return unsigned(value%extent);
    }
    if(mode==1)return value<0 ? 0u : unsigned(value>=extent ? extent-1 : value);
    return value<1 ? 1u : unsigned(value>=extent-1 ? extent-2 : value);
}

unsigned reference_alpha(const std::vector<std::uint32_t> &pixels,coverage::Point uv,unsigned mode) {
    const auto sample=[&](unsigned x,unsigned y) {
        return double(pixels[reference_address(int(std::floor(uv[0]-.5))+int(x),mode)+
            extent*reference_address(int(std::floor(uv[1]-.5))+int(y),mode)]>>24);
    };
    const double u=uv[0]-.5-std::floor(uv[0]-.5),v=uv[1]-.5-std::floor(uv[1]-.5);
    return unsigned(std::floor((1-v)*((1-u)*sample(0,0)+u*sample(1,0))+
                               v*((1-u)*sample(0,1)+u*sample(1,1))+.5));
}

struct Pixel {
    unsigned color,depth;
    bool operator==(const Pixel &) const = default;
};

struct Drawn {
    unsigned pass,size,first,instance;
    coverage::Scissor scissor;
    bool operator==(const Drawn &) const = default;
};

struct NativePassCommands {
    std::vector<Drawn> draws;
    coverage::Scissor current{};
    unsigned pass{};
    void vertices(unsigned,unsigned) {}
    void binding(unsigned,unsigned,const std::uint32_t *,unsigned=1) {}
    void blend(double) {}
    void scissor(const std::uint32_t *s) { std::copy_n(s,4,current.begin()); }
    void pipeline(unsigned value) {pass=value;}
    void draw(unsigned size,unsigned first,unsigned instance) {draws.push_back({pass,size,first,instance,current});}
};

namespace draw_trace {
struct Trace {unsigned coverage_passes{};};
inline Trace *current{};
}

struct PaintFixture {
    unsigned vertices{},material{},camera{},camera_offset{};
    std::array<std::uint32_t,2> material_offsets{};
    coverage::Scissor scissor{0,0,3200,1800};
    std::optional<std::array<coverage::Scissor,2>> coverage_scissors;
    std::array<unsigned,4> pipelines{1,2};
    double blend_constant{};
    bool blend{},paired_coverage{};
    unsigned first=12,count=6,instance=3;
#include "qmap_world_paint.inc"
};

void check_gate_order() {
    PaintFixture painter;
    constexpr coverage::Scissor core{100,30,40,50},fringe{10,15,320,500};
    painter.coverage_scissors=std::array{core,fringe};
    NativePassCommands regular;
    painter.paint(regular);
    assert((regular.draws==std::vector<Drawn>{{1,6,12,3,core},{2,6,12,3,fringe}}));
    NativePassCommands paired;
    painter.paired_coverage=true;
    painter.paint(paired);
    assert((paired.draws==std::vector<Drawn>{{1,3,12,3,core},{2,6,12,3,fringe},{1,3,15,3,core}}));
}

Pixel reference_overlay(Pixel prior,unsigned opacity,unsigned depth) {
    if(depth<prior.depth)return prior;
    prior.color=(180*opacity+prior.color*(128-opacity)+64)/128;
    if(opacity>=64)prior.depth=depth;
    return prior;
}

struct ScreenPoint { float x,y,z; };

unsigned compare_pixels(const scene::WorldGeometry &geometry,const coverage::UvQuad &uv,
        const std::vector<std::uint32_t> &pixels,const scene::Vector &anchor,const scene::Camera &camera,
        const std::array<float,4> &viewport,unsigned width,const std::array<float,4> &origin,
        unsigned mode,coverage::Scissor common,const std::array<coverage::Scissor,2> &bands) {
    std::array<ScreenPoint,4> screen;
    for(unsigned i=0;i<4;++i) {
        const auto vertex=geometry.vertices[i].local;
        const float ax=camera.view[0][0]*anchor[0]+camera.view[1][0]*anchor[1]+camera.view[2][0]*anchor[2]+camera.view[3][0];
        const float ay=camera.view[0][1]*anchor[0]+camera.view[1][1]*anchor[1]+camera.view[2][1]*anchor[2]+camera.view[3][1];
        const auto logical=[](float xy,float offset) {return (std::trunc(xy*16.f)-offset)/16.f;};
        const float x=logical((camera.projection[0][0]*(vertex[0]+ax)+camera.projection[3][0])/1024.f,origin[0]);
        const float y=logical((camera.projection[1][1]*(vertex[1]+ay)+camera.projection[3][1])/1024.f,origin[1]);
        const float mid=viewport[0]/2;
        screen[i]={(mid+(x-mid)*viewport[3])*float(width)/viewport[0],y*viewport[2]/viewport[1],vertex[2]+600.f};
    }

    unsigned rejected=0;
    const auto contains=[](coverage::Scissor s,unsigned x,unsigned y) {
        return x>=s[0] && x<s[0]+s[2] && y>=s[1] && y<s[1]+s[3];
    };
    // Sample the original raster directly from its projected screen vertices.
    // Prior color and depth vary across pixels so a bad crop can lose either.
    for(const auto &[ia,ib,ic]:faces) {
        const auto a=screen[ia],b=screen[ib],c=screen[ic];
        const auto min_x=std::max(0,int(std::floor(std::min({a.x,b.x,c.x}))));
        const auto min_y=std::max(0,int(std::floor(std::min({a.y,b.y,c.y}))));
        const auto max_x=std::min(int(width),int(std::ceil(std::max({a.x,b.x,c.x}))));
        const auto max_y=std::min(int(viewport[2]),int(std::ceil(std::max({a.y,b.y,c.y}))));
        const double determinant=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
        for(int y=min_y;y<max_y;++y)for(int x=min_x;x<max_x;++x) {
            const double n=((x+.5-a.x)*(c.y-a.y)-(y+.5-a.y)*(c.x-a.x))/determinant;
            const double m=((y+.5-a.y)*(b.x-a.x)-(x+.5-a.x)*(b.y-a.y))/determinant;
            if(n<0 || m<0 || n+m>1.)continue;
            const auto alpha=reference_alpha(pixels,{
                uv[ia][0]+n*(uv[ib][0]-uv[ia][0])+m*(uv[ic][0]-uv[ia][0]),
                uv[ia][1]+n*(uv[ib][1]-uv[ia][1])+m*(uv[ic][1]-uv[ia][1])},mode);
            const Pixel prior{32u+unsigned(x+y)%128u,580u+unsigned(y)%41u};
            const auto depth=unsigned(a.z+n*(b.z-a.z)+m*(c.z-a.z));
            const auto source=reference_overlay(prior,alpha,depth);
            if(!contains(common,x,y))assert(alpha==0 && source==prior);
            const bool pass=alpha>=64;
            const auto &active=bands[pass ? 0u : 1u];
            const bool visible=contains(active,x,y);
            assert(alpha==0 || visible);
            const auto bounded=visible ? reference_overlay(prior,alpha,depth) : prior;
            assert(bounded==source);
            // A new Z owner is visible to an equal-depth draw and rejects
            // the next farther, positive-alpha layer at this sample.
            if(depth>0) {
                assert(reference_overlay(bounded,96,depth)==reference_overlay(source,96,depth));
                assert(reference_overlay(bounded,96,depth-1)==reference_overlay(source,96,depth-1));
            }
            rejected+=!contains(bands[0],x,y)+!contains(bands[1],x,y);
        }
    }
    return rejected;
}

void run() {
    check_gate_order();
    constexpr Pixel prior{32,20};
    assert(reference_overlay(prior,0,500)==prior);
    assert(reference_overlay(prior,1,500).color!=prior.color && reference_overlay(prior,63,500).depth==prior.depth);
    assert(reference_overlay(prior,64,500).depth==500);
    const coverage::UvQuad whole{{{0,0},{32,0},{0,32},{32,32}}};
    const auto palette_chart=coverage::authored_chart(authored_setup(0).data(),whole);
    assert(palette_chart);
    auto old_palette=archive_opacity(decode_palette(40));
    auto new_palette=archive_opacity(decode_palette(40,1));
    const auto original_palette=old_palette.coverage(*palette_chart);
    const auto replacement_palette=new_palette.coverage(*palette_chart);
    assert(original_palette.positive && !replacement_palette.positive);
    assert(original_palette.depth_writing && replacement_palette.depth_writing);
    assert(original_palette.color_only && !replacement_palette.color_only);
    unsigned zero_pixels=0;
    for(unsigned alpha:{1u,63u,64u,128u})for(unsigned mode=0;mode<4;++mode) {
        const auto pixels=decode_palette(alpha);
        const auto image=archive_opacity(pixels);
        auto setup=authored_setup(mode);
        auto raster=pc_material::decode(setup.data());
        assert(coverage::zero_opacity_is_inert(raster));
        raster.reference=0;
        assert(!coverage::zero_opacity_is_inert(raster));
        raster.reference=64;
        raster.alpha_fail=2;
        assert(!coverage::zero_opacity_is_inert(raster));
        for(bool mirror:{false,true})for(bool irregular:{false,true}) {
            scene::WorldGeometry geometry;
            geometry.count=4;
            geometry.topology=scene::WorldTopology::strip;
            for(unsigned i=0;i<4;++i) {
                auto &vertex=geometry.vertices[i];
                vertex.local={(i&1u) ? 135.f : -127.f,(i&2u) ? 83.f : -67.f,
                              (i&2u) ? -3.f : 17.f,1.f};
                vertex.uv={(bool(i&1u)!=mirror) ? 30.f : 2.f,(i&2u) ? 31.f : 1.f};
                if(irregular && i==3)vertex.uv[0]+=(mirror ? 1.f : -1.f);
            }
            const auto uv=coverage::source_uv(geometry);
            auto chart=coverage::authored_chart(setup.data(),uv);
            assert(chart);
            const auto support=image.coverage(*chart);
            assert(support.positive);
            auto bounds=coverage::local_bounds(geometry,uv,*support.positive);
            assert(bounds);
            const auto band_bounds=[&](const auto &band) {
                return band ? coverage::local_bounds(geometry,uv,*band,1.) : std::nullopt;
            };
            const auto core=band_bounds(support.depth_writing);
            const auto fringe=band_bounds(support.color_only);
            assert(core && fringe);
            setup[52]=1;
            assert(!coverage::authored_chart(setup.data(),uv));
            setup[52]=0;setup[41]=1048576u;
            assert(!coverage::authored_chart(setup.data(),uv));
            setup[41]=0;

            for(const auto hor_plus:{1.f,.75f,.5625f})for(unsigned width:{641u,1599u}) {
                const std::array viewport{640.f,448.f,float(width/2+21),hor_plus};
                const std::array origin{32768.f,32768.f,0.f,0.f};
                const scene::Vector anchor{14.9375f,-27.125f,64.5f,1.f};
                const coverage::Scissor full{0,0,width,unsigned(viewport[2])};
                scene::Camera camera;
                camera.view={{{1.f,0.f,0.f,0.f},{0.f,.85f,.15f,0.f},{0.f,-.25f,1.f,0.f},
                              {25.875f,-13.125f,0.f,1.f}}};
                camera.projection={{{1280.f,0.f,0.f,0.f},{0.f,1280.f,0.f,0.f},{0.f,0.f,-1280.f,0.f},
                                    {(2048.f+320.f)*1024.f,(2048.f+224.f)*1024.f,0.f,1024.f}}};
                const auto crop=coverage::project(*bounds,anchor,camera,viewport,float(width),origin,full);
                assert(crop!=full);
                const std::array bands{
                    coverage::project(*core,anchor,camera,viewport,float(width),origin,crop),
                    coverage::project(*fringe,anchor,camera,viewport,float(width),origin,crop),
                };
                if(alpha<64)assert(bands[0]!=crop);
                zero_pixels+=compare_pixels(geometry,uv,pixels,anchor,camera,viewport,width,origin,mode,crop,bands);
                const coverage::Scissor interior{crop[0]+crop[2]/3,crop[1]+crop[3]/3,crop[2]/3,crop[3]/3};
                assert(coverage::project(*bounds,anchor,camera,viewport,float(width),origin,interior)==interior);
                camera.projection[2][3]=.1f;
                assert(coverage::project(*bounds,anchor,camera,viewport,float(width),origin,full)==full);
            }
        }
    }
    assert(zero_pixels>100000u);
}
}

int main() {run();}
