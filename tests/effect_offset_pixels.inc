// Independent material/pixel oracle at the native sample centers. Positions,
// UVs, color, order, masking and filtering come from actual retail GIF/GS
// assembly. No native recipe, HSE builder or renderer formula is called here.
// The palette/checker is the explicitly generated source fixture, not retail
// asset data. This is a material witness, not a claim about GS raster coverage
// at its different sample convention or an acceptance image from the game.
#include <cmath>
#include <string>

namespace offset_reference {
using Pixel=std::array<std::uint8_t,4>;
using Color=std::array<double,4>;
constexpr unsigned side=256;

Color texel(int x,int y) {
    x&=255;y&=255;
    if ((x+y)%5==0) return {};
    return ((x/2+y/2)&1) ? Color{0,0,248,128} : Color{248,0,0,128};
}
template<class Tap> Color sample(double u,double v,bool linear,Tap texel) {
    u/=16;v/=16;
    if (!linear) return texel(int(std::floor(u)),int(std::floor(v)));
    u-=.5;v-=.5;
    const auto x=int(std::floor(u)),y=int(std::floor(v));
    const auto fx=u-x,fy=v-y;
    const auto a=texel(x,y),b=texel(x+1,y),c=texel(x,y+1),d=texel(x+1,y+1);
    Color out{};
    // The retained GS sampler's blend4 rounds filtered source bytes before
    // modulation. Do this in raw RGB/alpha128 space, independently of the
    // native renderer's normalized texture upload or hardware sampler.
    for (unsigned k=0;k<4;++k)
        out[k]=std::floor((a[k]*(1-fx)+b[k]*fx)*(1-fy)+(c[k]*(1-fx)+d[k]*fx)*fy+.5);
    return out;
}
Color sample(double u,double v,bool linear) { return sample(u,v,linear,texel); }
double edge(const ps2::gs::Vertex &a,const ps2::gs::Vertex &b,double x,double y) {
    return (double(b.x)-a.x)*(y-a.y)-(double(b.y)-a.y)*(x-a.x);
}
bool top_left(const ps2::gs::Vertex &a,const ps2::gs::Vertex &b) {
    return b.y<a.y || (b.y==a.y && b.x>a.x);
}
bool inside(double e,const ps2::gs::Vertex &a,const ps2::gs::Vertex &b) {
    return e>0 || (e==0 && top_left(a,b));
}

void write(const char *original,const std::vector<ps2::gs::gpu::OffsetPrimitive> &draws) {
    std::vector<Pixel> pixels(side*side);
    unsigned triangles=0,hse_sprites=0,overlays=0;
    for (const auto &p:draws) {
        if (!(p.prim&16)) continue; // the source clear is the zero initialization
        const auto tbp=p.context.tex0&0x3fff;
        if (tbp==0x3800) continue; // the separately verified final consumer
        assert(tbp==0xa00 || tbp==0x1000 || tbp==0x1400 || tbp==0x1800);
        assert(p.context.alpha==0x8000000044ull && !(p.context.frame>>32));
        assert(((p.context.frame>>24)&63)==2 && (p.context.clamp&15)==0);
        assert(p.context.tex1==0 || p.context.tex1==0x60);
        assert(p.texa==0x8000008080ull);
        const auto ox=unsigned(p.context.xyoffset&0xffff),oy=unsigned((p.context.xyoffset>>32)&0xffff);
        assert(ox==1920*16 && oy==1920*16);
        auto vertices=p.vertices;
        double area=0;
        if ((p.prim&7)==4) {
            assert(p.needed==3 && tbp==0xa00);++triangles;
            area=edge(vertices[0],vertices[1],vertices[2].x,vertices[2].y);
            if (area<0) { std::swap(vertices[1],vertices[2]);area=-area; }
            assert(area>0);
        } else {
            assert((p.prim&7)==6 && p.needed==2);
            if (tbp==0xa00) ++hse_sprites; else ++overlays;
        }
        for (unsigned y=0;y<side;++y) for (unsigned x=0;x<side;++x) {
            const auto px=double(ox)+x*16+8,py=double(oy)+y*16+8;
            double u,v;
            if (area) {
                const auto ea=edge(vertices[1],vertices[2],px,py),eb=edge(vertices[2],vertices[0],px,py),
                    ec=edge(vertices[0],vertices[1],px,py);
                if (!inside(ea,vertices[1],vertices[2]) || !inside(eb,vertices[2],vertices[0]) ||
                    !inside(ec,vertices[0],vertices[1])) continue;
                u=(ea*vertices[0].u+eb*vertices[1].u+ec*vertices[2].u)/area;
                v=(ea*vertices[0].v+eb*vertices[1].v+ec*vertices[2].v)/area;
            } else {
                const auto &a=vertices[0],&b=vertices[1];
                if (px<a.x || px>=b.x || py<a.y || py>=b.y) continue;
                u=a.u+(px-a.x)*(double(b.u)-a.u)/(double(b.x)-a.x);
                v=a.v+(py-a.y)*(double(b.v)-a.v)/(double(b.y)-a.y);
            }
            auto &d=pixels[y*side+x];
            if (p.context.test&(1ull<<14)) {
                const bool expected=(p.context.test&(1ull<<15))!=0;
                if ((d[3]!=0)!=expected) continue;
            }
            const auto shift=tbp==0xa00 ? 0 : int((tbp-0x1000)/0x400)*7;
            const auto s=sample(u,v,p.context.tex1!=0,[&](int x,int y){return texel(x+shift,y);});
            const auto &color=vertices[0];
            assert(std::ranges::all_of(std::span(vertices).first(p.needed),[&](const auto &v){
                return color.r==v.r && color.g==v.g && color.b==v.b && color.a==v.a;
            }));
            const std::array tint{color.r,color.g,color.b,color.a};
            const auto a=std::floor(s[3]*tint[3]/128);
            for (unsigned channel=0;channel<3;++channel) {
                const auto c=std::min(255.,std::floor(s[channel]*tint[channel]/128));
                const auto blended=std::clamp(std::floor((c-d[channel])*a/128)+d[channel],0.,255.);
                d[channel]=std::uint8_t(blended)&248;
            }
            d[3]=a>=128 ? 255 : 0;
        }
    }
    assert(triangles==0 && hse_sprites==1 && overlays==1);
    assert(std::ranges::any_of(pixels,[](const Pixel &p){return p[0] || p[2];}));
    assert(std::ranges::any_of(pixels,[](const Pixel &p){return !p[0] && !p[2] && !p[3];}));
    std::ofstream file(std::string(original)+".producer.rgba.bin",std::ios::binary);
    assert(file.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(Pixel)));
    // The source's final consumer reads the packed CT16 result with TEXA
    // AEM=1 and both alpha choices=128. Its mask therefore derives from
    // each texel's nonzero packed color or alpha before linear filtering.
    constexpr unsigned width=640,height=448;
    constexpr Pixel background{32,48,64,255};
    std::vector<Pixel> scene(width*height,background);
    const auto surface=[&](int x,int y) {
        const auto &p=pixels[(y&255)*256+(x&255)];
        return Color{double(p[0]),double(p[1]),double(p[2]),
            (p[0] || p[1] || p[2] || p[3]) ? 128. : 0.};
    };
    unsigned consumers=0;bool visible_rgb=false;
    for (const auto &p:draws) {
        if (!(p.prim&16) || (p.context.tex0&0x3fff)!=0x3800) continue;
        ++consumers;
        assert((p.prim&7)==6 && p.needed==2);
        assert(((p.context.frame>>24)&63)==2 && !(p.context.frame>>32));
        assert((p.context.frame&511)==0 && p.context.test==0x50000);
        assert((p.context.zbuf>>32)==1 && (p.context.clamp&15)==0);
        assert(p.context.alpha==0x8000000044ull || p.context.alpha==0x8000000048ull);
        assert(p.texa==0x8000008080ull && ((p.context.tex0>>34)&7)==1);
        const auto ox=unsigned(p.context.xyoffset&0xffff),oy=unsigned((p.context.xyoffset>>32)&0xffff);
        assert(ox==1728*16 && oy==1824*16);
        const auto &a=p.vertices[0],&b=p.vertices[1];
        visible_rgb=a.a>1;
        assert(a.x<b.x && a.y<b.y && a.z==b.z && a.z<=65535);
        assert(a.r==b.r && a.g==b.g && a.b==b.b && a.a==b.a);
        const auto box=p.context.scissor;
        const unsigned left=box&2047,right=(box>>16)&2047,top=(box>>32)&2047,bottom=(box>>48)&2047;
        if (left!=31 || top!=19 || right!=610 || bottom!=411)
            std::fprintf(stderr,"offset source scissor %u %u %u %u (%llx)\n",left,top,right,bottom,static_cast<unsigned long long>(box));
        assert(left==31 && top==19 && right==610 && bottom==411);
        const std::array tint{a.r,a.g,a.b,a.a};
        for (unsigned y=top;y<height && y<=bottom;++y) for (unsigned x=left;x<width && x<=right;++x) {
            const auto px=double(ox)+x*16+8,py=double(oy)+y*16+8;
            if (px<a.x || px>=b.x || py<a.y || py>=b.y) continue;
            const auto u=a.u+(px-a.x)*(double(b.u)-a.u)/(double(b.x)-a.x);
            const auto v=a.v+(py-a.y)*(double(b.v)-a.v)/(double(b.y)-a.y);
            const auto s=sample(u,v,p.context.tex1!=0,surface);
            const auto alpha=std::floor(s[3]*tint[3]/128);
            auto &d=scene[y*width+x];
            for (unsigned channel=0;channel<3;++channel) {
                const auto color=std::min(255.,std::floor(s[channel]*tint[channel]/128));
                const auto subtract=p.context.alpha==0x8000000044ull ? d[channel] : 0;
                const auto blended=std::clamp(std::floor((color-subtract)*alpha/128)+d[channel],0.,255.);
                d[channel]=std::uint8_t(blended)&248;
            }
            d[3]=alpha>=128 ? 255 : 0;
        }
    }
    assert(consumers==1);
    assert(std::ranges::any_of(scene,[](const Pixel &p){return p!=Pixel{32,48,64,255};}));
    // Alpha one with additive blending can quantize to the existing RGB5
    // value while still replacing alpha. The higher-opacity cases must
    // also prove visible color, independently of that alpha-only write.
    if (visible_rgb) assert(std::ranges::any_of(scene,[](const Pixel &p){return p[0]!=32 || p[1]!=48 || p[2]!=64;}));
    std::ofstream scene_file(std::string(original)+".scene.rgba.bin",std::ios::binary);
    assert(scene_file.write(reinterpret_cast<const char*>(scene.data()),scene.size()*sizeof(Pixel)));
}
} // namespace offset_reference
