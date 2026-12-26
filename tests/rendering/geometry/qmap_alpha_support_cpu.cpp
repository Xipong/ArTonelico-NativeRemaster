#include "texture_coverage.hpp"
#include "native_image_resources.hpp"
#include "qmap_alpha_support.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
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
    auto pixels=std::make_shared<native_image::ImagePixels>();
    indices.pixels=pixels;
    pixels->packed.resize(extent*extent);
    native_image::Palette palette;
    palette.valid.set(0);
    palette.valid.set(1);
    palette.valid.set(2);
    palette.entries[0]=0x00b1cafeu|(background<<24);
    palette.entries[1]=(foreground<<24)|0x003820ffu;
    palette.entries[2]=0x8056789au;
    for(unsigned y=5;y<27;++y) {
        const unsigned left=y<16 ? 4 : 20;
        for(unsigned x=left;x<left+6;++x)
            pixels->packed[y*extent+x]=(x==left || x==left+5) ? 1u : 2u;
    }
    auto rgba=native_image::decode(indices,&palette,0,false,extent,extent);
    assert(rgba);
    return std::move(*rgba);
}

coverage::Image archive_opacity(const std::vector<std::uint32_t> &pixels) {
    coverage::Image image;
    assert(image.allocate(extent,extent));
    for(unsigned i=0;i<pixels.size();++i) if(pixels[i]>>24)image.set_nonzero(i);
    return image;
}

std::array<std::uint32_t,44> authored_setup(unsigned mode) {
    std::array<std::uint32_t,44> setup{};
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
        unsigned mode,std::span<const coverage::Scissor> scissors) {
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
            const auto visits=std::ranges::count_if(scissors,[&](const auto &scissor) {
                return unsigned(x)>=scissor[0] && unsigned(x)<scissor[0]+scissor[2] &&
                       unsigned(y)>=scissor[1] && unsigned(y)<scissor[1]+scissor[3];
            });
            assert(visits<=1);
            if(visits)continue;
            const auto alpha=reference_alpha(pixels,{
                uv[ia][0]+n*(uv[ib][0]-uv[ia][0])+m*(uv[ic][0]-uv[ia][0]),
                uv[ia][1]+n*(uv[ib][1]-uv[ia][1])+m*(uv[ic][1]-uv[ia][1])},mode);
            const Pixel prior{32u+unsigned(x+y)%128u,580u+unsigned(y)%41u};
            const auto source=reference_overlay(prior,alpha,unsigned(a.z+n*(b.z-a.z)+m*(c.z-a.z)));
            assert(alpha==0 && source==prior);
            ++rejected;
        }
    }
    return rejected;
}

// Check every returned edge against individual bilinear cells, including
// charts that cross packed-word, texture, repeat and region boundaries.
void compare_packed_support() {
    for(const unsigned width:{1u,15u,63u,64u,65u,133u}) {
        constexpr unsigned height=13;
        for(unsigned phase:{0u,1u,2u,3u}) {
            coverage::Image image;
            assert(image.allocate(width,height));
            const auto opaque=[&](unsigned x,unsigned y) {
                return (x+width*y+phase*29)%67==0;
            };
            for(unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x)
                if(opaque(x,y))image.set_nonzero(y*width+x);
            for(unsigned u=0;u<4;++u) for(unsigned v=0;v<4;++v) for(int start:{-9,0,4,67}) {
                const coverage::Chart chart{{start+.25f,-2.5f,start+65.75f,14.25f},
                    {coverage::AddressAxis{128,u,u==3 ? 85u : 2u,u==3 ? 8u : 105u},
                     coverage::AddressAxis{16,v,v==3 ? 5u : 1u,v==3 ? 2u : 11u}}};
                const coverage::Bounds visible{{chart.extrema[0],chart.extrema[1]},
                                                {chart.extrema[2],chart.extrema[3]}};
                const auto actual=image.support(chart);
                assert(actual);
                bool has_samples=false;
                for(int y=-4;y<=14;++y) for(int x=start-2;x<=start+66;++x) {
                    const coverage::Point lo{std::max(double(x),visible.low[0]),std::max(double(y),visible.low[1])};
                    const coverage::Point hi{std::min(double(x+2),visible.high[0]),std::min(double(y+2),visible.high[1])};
                    if(lo[0]>hi[0] || lo[1]>hi[1])continue;
                    bool hit=false;
                    for(int dy:{0,1}) for(int dx:{0,1})
                        hit|=opaque(chart.axes[0].address(x+dx,width),chart.axes[1].address(y+dy,height));
                    if(!hit)continue;
                    has_samples=true;
                    assert(std::ranges::any_of(std::span(actual->regions).first(actual->count),[&](const auto &part) {
                        return part.low[0]<=lo[0] && part.low[1]<=lo[1] && part.high[0]>=hi[0] && part.high[1]>=hi[1];
                    }));
                }
                if(has_samples)assert(actual->count);
            }
        }
    }
}

void fractional_chart_edges() {
    coverage::Image image;
    assert(image.allocate(16,16));
    image.set_nonzero(5*16+5);
    constexpr coverage::AddressAxis clamp{16,1,0,0};
    // Texel (5,5) supports [4,7] on both axes. The same tapped cells
    // can intersect an authored chart, touch its edge, or miss it entirely.
    for(const float start:{7.25f,6.75f,7.f,7.125f,6.875f}) {
        const auto footprint=image.support({{start,4.125f,10.f,6.875f},{clamp,clamp}});
        assert(footprint && footprint->count==unsigned(start<=7.f));
        if(footprint->count) {
            const coverage::Bounds expected{{start,4.125},{7.,6.875}};
            assert(footprint->bounds()==expected);
        }
    }
}

void run() {
    assert(!texture_coverage::may_have_fringe(pc_material::AlphaRange::constant(128)));
    assert(!texture_coverage::may_have_fringe(pc_material::AlphaRange::constant(0)));
    assert(!texture_coverage::may_have_fringe({1,128,true}));
    assert(texture_coverage::may_have_fringe({0,128,true}));
    assert(texture_coverage::may_have_fringe({}));
    constexpr Pixel prior{32,20};
    assert(reference_overlay(prior,0,500)==prior);
    assert(reference_overlay(prior,1,500).color!=prior.color && reference_overlay(prior,63,500).depth==prior.depth);
    assert(reference_overlay(prior,64,500).depth==500);
    const coverage::UvQuad whole{{{0,0},{32,0},{0,32},{32,32}}};
    const auto palette_chart=coverage::authored_chart(authored_setup(0).data(),whole);
    assert(palette_chart);
    auto old_palette=archive_opacity(decode_palette(40));
    auto new_palette=archive_opacity(decode_palette(40,1));
    assert(old_palette.support(*palette_chart)->bounds()!=new_palette.support(*palette_chart)->bounds());
    auto empty=archive_opacity(std::vector<std::uint32_t>(extent*extent));
    assert(empty.support(*palette_chart) && !empty.support(*palette_chart)->count);
    unsigned zero_pixels=0;
    for(unsigned alpha:{1u,63u,64u,128u})for(unsigned mode=0;mode<4;++mode) {
        const auto pixels=decode_palette(alpha);
        const auto image=archive_opacity(pixels);
        auto setup=authored_setup(mode);
        auto raster=pc_material::decode(setup.data());
        assert(texture_coverage::zero_opacity_is_inert(raster));
        for(unsigned coordinates:{0u,16u})for(unsigned flip:{0u,2u,8u,64u,1024u,8192u,16384u}) {
            auto state=setup;
            state[0]^=coordinates|flip;
            auto flags=state[0];
            texture_coverage::prepare(flags,pc_material::decode(state.data()));
            assert(flags==(state[0]|(flip ? 0u : texture_coverage::filter_padding)));
        }
        auto stq=setup;
        stq[0]&=~16u;
        assert(!coverage::authored_chart(stq.data(),whole)); // No affine UV crop for ST/Q.
        for(unsigned reference:{0u,1u,64u,255u})for(unsigned fail:{0u,1u,2u,3u}) {
            stq[7]=(setup[7]&~0x30u)|(fail<<4);
            stq[8]=reference;
            auto flags=stq[0];
            texture_coverage::prepare(flags,pc_material::decode(stq.data()));
            assert(bool(flags&texture_coverage::filter_padding)==(reference && fail==1));
        }
        auto pabe=raster;
        pabe.flags|=1024u;
        assert(!texture_coverage::zero_opacity_is_inert(pabe));
        auto additive=raster;
        additive.blend_b=2;
        auto unchanged=setup[0];
        texture_coverage::prepare(unchanged,additive);
        assert(unchanged==setup[0]);
        raster.reference=0;
        assert(!texture_coverage::zero_opacity_is_inert(raster));
        raster.reference=64;
        raster.alpha_fail=2;
        assert(!texture_coverage::zero_opacity_is_inert(raster));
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
            auto support=image.support(*chart);
            assert(support);
            auto bounds=coverage::local_bounds(geometry,uv,support->bounds());
            assert(bounds);
            setup[36]=1;
            assert(!coverage::authored_chart(setup.data(),uv));
            setup[36]=0;setup[25]=1048576u;
            assert(!coverage::authored_chart(setup.data(),uv));
            setup[25]=0;
            if (!irregular) {
                auto rectangle=geometry;
                rectangle.vertices[1]=rectangle.vertices[3];
                rectangle.vertices.resize(2);
                rectangle.count=2;
                rectangle.topology=scene::WorldTopology::rectangle;
                const auto sprite_uv=coverage::source_uv(rectangle);
                assert(sprite_uv==uv);
                setup[25]=4u|262144u;
                assert(coverage::authored_chart(setup.data(),sprite_uv)==chart);
                setup[25]=0;
                const auto sprite_bounds=coverage::local_bounds(rectangle,sprite_uv,support->bounds());
                assert(sprite_bounds && sprite_bounds->original==bounds->original &&
                       sprite_bounds->support==bounds->support);
            }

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
                const auto shape=coverage::local_coverage(geometry,uv,*support);
                assert(shape && shape->count==2);
                const auto part=[&](unsigned i) {
                    return coverage::project({shape->regions[i],shape->outer.original},
                        anchor,camera,viewport,float(width),origin,crop);
                };
                const auto sparse=coverage::raster_coverage(part(0),part(1),crop);
                assert(sparse.count>=2);
                std::uint64_t area=0;
                for(auto strip:std::span(sparse.strips).first(sparse.count))area+=std::uint64_t(strip[2])*strip[3];
                assert(area<std::uint64_t(crop[2])*crop[3]);
                zero_pixels+=compare_pixels(geometry,uv,pixels,anchor,camera,viewport,width,origin,mode,
                                            std::span(sparse.strips).first(sparse.count));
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

int main() {compare_packed_support();fractional_chart_edges();run();}
