// Independent scalar raster/material oracle. All vertices, primitive order,
// addresses, state and texture roles come from the production GS assembler
// reading the actual retail HSE/fan/final stream. Native recipes and geometry
// builders are absent. A separate passthrough pipeline rasterizes source
// fan XY/UV at the native pixel centers; the scalar oracle owns every texture
// read, material calculation, destination test and ordered surface write.
#include <cmath>
#include <fstream>
#include <string>
#include "effect_external_uv_wgpu.hpp"

namespace external_reference {
using Pixel=std::array<std::uint8_t,4>;
using Color=std::array<double,4>;
struct Surface {
    unsigned width{},height{},format{};
    std::vector<Pixel> pixels;
};
const std::vector<external_uv::Raster> &rasterized_fans(
        const std::vector<ps2::gs::gpu::ExternalPrimitive> &primitives) {
    std::vector<external_uv::Primitive> geometry;
    for (const auto &p:primitives) {
        if ((p.prim&7)!=5) continue;
        assert(p.needed==3);
        external_uv::Primitive triangle{};
        triangle.count=3;triangle.width=640;triangle.height=448;
        const auto ox=unsigned(p.context.xyoffset&65535),oy=unsigned((p.context.xyoffset>>32)&65535);
        for (unsigned i=0;i<3;++i) {
            const auto &v=p.vertices[i];
            triangle.vertices[i]={float(double(int(v.x)-int(ox))/5120.-1.),
                float(1.-double(int(v.y)-int(oy))/3584.),v.u/4096.f,v.v/4096.f};
        }
        geometry.push_back(triangle);
    }
    // Formats, alpha and filtering change the scalar material calculation,
    // but not this source geometry. Reuse only byte-identical source inputs.
    struct Entry {
        std::vector<external_uv::Primitive> geometry;
        std::vector<external_uv::Raster> pixels;
    };
    static std::vector<Entry> cache;
    for (const auto &entry:cache) if (entry.geometry==geometry) return entry.pixels;
    auto pixels=external_uv::rasterize(geometry);
    assert(pixels.size()==geometry.size());
    return cache.emplace_back(std::move(geometry),std::move(pixels)).pixels;
}
double edge(const ps2::gs::Vertex &a,const ps2::gs::Vertex &b,double x,double y) {
    return (double(b.x)-a.x)*(y-a.y)-(double(b.y)-a.y)*(x-a.x);
}
Color image_texel(int x,int y) {
    x&=255;y&=255;
    if ((x/8+y/8)%5==0) return {};
    return ((x/16+y/16)&1) ? Color{0,0,248,128} : Color{248,0,0,128};
}
Color sample(const Surface *source,double u,double v,bool linear) {
    const auto texel=[&](int x,int y)->Color {
        if (!source) return image_texel(x,y);
        const auto &p=source->pixels[(unsigned(y)&255)*256+(unsigned(x)&255)];
        // TEXA128/128/AEM1 on a CT16(S) source tests the whole packed
        // texel, including RGB that survived a transparent alpha write.
        return {double(p[0]),double(p[1]),double(p[2]),double((p[0]|p[1]|p[2]|p[3]) ? 128 : 0)};
    };
    u/=16;v/=16;
    if (!linear) return texel(int(std::floor(u)),int(std::floor(v)));
    u-=.5;v-=.5;const auto x=int(std::floor(u)),y=int(std::floor(v));
    const auto fx=u-x,fy=v-y;
    const auto a=texel(x,y),b=texel(x+1,y),c=texel(x,y+1),d=texel(x+1,y+1);
    Color out{};
    for (unsigned k=0;k<4;++k)
        out[k]=std::floor((a[k]*(1-fx)+b[k]*fx)*(1-fy)+(c[k]*(1-fx)+d[k]*fx)*fy+.5);
    return out;
}

void write(const char *path,const std::vector<ps2::gs::gpu::ExternalPrimitive> &primitives) {
    std::array<Surface,3> surfaces{{{640,448,0,{}},{256,256,2,{}},{256,256,10,{}}}};
    const auto fan=std::ranges::find_if(primitives,[](const auto &p){return (p.prim&7)==5;});
    assert(fan!=primitives.end());
    const auto format=unsigned((fan->context.frame>>24)&63);
    assert(format==0 || format==1 || format==2 || format==10);
    const bool date=(fan->context.test&(1ull<<14))!=0,datm=(fan->context.test&(1ull<<15))!=0;
    const auto seed_alpha=std::uint8_t(date && !datm ? 0 : format<2 ? 128 : 255);
    surfaces[0].format=format;surfaces[0].pixels.assign(640*448,Pixel{32,64,96,seed_alpha});
    for (unsigned i=1;i<3;++i) surfaces[i].pixels.resize(256*256);
    const auto &raster=rasterized_fans(primitives);
    unsigned fans=0,paint=0,consumers=0,clears=0;
    for (const auto &p:primitives) {
        const auto page=unsigned(p.context.frame&511);
        const unsigned target=page==0x20 ? 0 : page==0x3800/32 ? 1 : page==0x3000/32 ? 2 : 99;
        assert(target<3);auto &output=surfaces[target];
        assert(((p.context.frame>>24)&63)==output.format && !(p.context.frame>>32));
        if (!(p.prim&16)) { assert(target!=0);++clears;continue; }
        assert((p.prim&0x140)==0x140 && p.texa==0x8000008080ull && (p.context.clamp&15)==0);
        assert((p.context.tex0>>34&7)==1); // TCC RGBA, TFX MODULATE
        assert(p.context.tex1==0 || p.context.tex1==0x60);
        assert((p.context.zbuf>>32)&1); // source never writes any target depth
        const auto tbp=unsigned(p.context.tex0&16383);
        const Surface *texture=nullptr;
        if (tbp==0x3000) { texture=&surfaces[2];++fans;assert(target==0 && (p.prim&7)==5); }
        else if (tbp==0x3800) { texture=&surfaces[1];++consumers;assert(target==0); }
        else { assert(tbp==0xa00 && target==2);++paint; }
        const auto ox=double(p.context.xyoffset&65535),oy=double((p.context.xyoffset>>32)&65535);
        auto vertices=p.vertices;
        double area=0;
        if (p.needed==3) {
            area=edge(vertices[0],vertices[1],vertices[2].x,vertices[2].y);
            if (area<0) { std::swap(vertices[1],vertices[2]);area=-area; }
            if (area==0) continue;
        } else assert(p.needed==2 && (p.prim&7)==6);
        auto xmin=vertices[0].x,xmax=xmin,ymin=vertices[0].y,ymax=ymin;
        for (int i=1;i<p.needed;++i) {
            xmin=std::min(xmin,vertices[i].x);xmax=std::max(xmax,vertices[i].x);
            ymin=std::min(ymin,vertices[i].y);ymax=std::max(ymax,vertices[i].y);
        }
        const int l=std::max(0,int(std::floor((xmin-ox)/16))),r=std::min(int(output.width),int(std::ceil((xmax-ox)/16)));
        const int t=std::max(0,int(std::floor((ymin-oy)/16))),b=std::min(int(output.height),int(std::ceil((ymax-oy)/16)));
        const auto &color=vertices[p.needed-1];
        for (int i=0;i<p.needed;++i)
            assert(vertices[i].r==color.r && vertices[i].g==color.g && vertices[i].b==color.b && vertices[i].a==color.a);
        const std::array<unsigned,4> tint{color.r,color.g,color.b,color.a};
        for (int y=t;y<b;++y) for (int x=l;x<r;++x) {
            const auto clip=p.context.scissor;
            if (x<int(clip&2047) || x>int((clip>>16)&2047) || y<int((clip>>32)&2047) || y>int((clip>>48)&2047)) continue;
            const auto px=ox+x*16+8,py=oy+y*16+8;
            double u,v;
            if (area) {
                assert(tbp==0x3000 && (p.prim&7)==5);
                // The independent passthrough rasterizer consumes only the
                // retail primitive's XY/UV. It supplies PC sample coverage
                // and hardware affine interpolation, avoiding a fictitious
                // double-precision interpolator in this material oracle.
                const auto &samples=raster.at(fans-1);
                if (x<int(samples.left) || y<int(samples.top) ||
                    x>=int(samples.left+samples.width) || y>=int(samples.top+samples.height)) continue;
                const auto uv=samples.uv[(y-samples.top)*samples.width+x-samples.left];
                if (!std::isfinite(uv[0])) {assert(!std::isfinite(uv[1]));continue;}
                assert(std::isfinite(uv[1]));u=uv[0];v=uv[1];
            } else {
                const auto &a=vertices[0],&z=vertices[1];
                if (px<a.x || px>=z.x || py<a.y || py>=z.y) continue;
                u=a.u+(px-a.x)*(double(z.u)-a.u)/(double(z.x)-a.x);
                v=a.v+(py-a.y)*(double(z.v)-a.v)/(double(z.y)-a.y);
            }
            auto &d=output.pixels[unsigned(y)*output.width+x];
            if (p.context.test&(1ull<<14)) {
                if (output.format==1) continue;
                const bool expected=(p.context.test&(1ull<<15))!=0;
                if ((d[3]>=128)!=expected) continue;
            }
            const auto sampled=sample(texture,u,v,p.context.tex1!=0);
            Color s{};for (unsigned k=0;k<4;++k) s[k]=std::min(255.,std::floor(sampled[k]*tint[k]/128+.0001));
            const auto alpha=p.context.alpha&255;
            assert(alpha==0x44 || alpha==0x48);
            for (unsigned k=0;k<3;++k) {
                const auto subtract=alpha==0x44 ? double(d[k]) : 0.;
                const auto blended=std::clamp(std::floor((s[k]-subtract)*s[3]/128)+d[k],0.,255.);
                d[k]=std::uint8_t(blended);
                if (output.format==2 || output.format==10) d[k]&=248;
            }
            if (output.format==2 || output.format==10) d[3]=s[3]>=128 ? 255 : 0;
            else if (output.format==0) d[3]=std::uint8_t(s[3]);
        }
    }
    assert(clears==2 && paint==1 && fans==200 && consumers==1);
    const auto &pixels=surfaces[0].pixels;
    if (!(format==1 && date))
        assert(std::ranges::any_of(pixels,[](const Pixel &p){return p[0]!=32 || p[2]!=96;}));
    std::ofstream out(std::string(path)+".rgba.bin",std::ios::binary);
    assert(out.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(Pixel)));
}
} // namespace external_reference
