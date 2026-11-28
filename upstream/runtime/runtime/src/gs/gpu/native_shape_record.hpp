#pragma once
#include "at1_geometry.hpp"
#include <algorithm>
#include <cmath>

namespace ps2::at1_geometry::raster {
// Float source geometry enters the existing native material/shape ABI
// directly. No XYZ register, unsigned coordinate, or 1/16 pixel roundtrip.
inline bool make_record(const Shape &s,std::uint32_t *r,int box[4],float samples,
                        unsigned scissor_x,unsigned scissor_y,bool fst,bool iip) noexcept {
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    const unsigned prim=s.prim&7;
    const unsigned expected=prim==0?1:prim==1||prim==6?2:prim==3?3:0;
    if(!expected||s.count!=expected||!std::isfinite(samples)||samples<1)return false;
    for(unsigned i=0;i<s.count;++i){
        const auto &v=s.vertices[i];
        if(!std::isfinite(v.x)||!std::isfinite(v.y)||std::abs(v.x)>65536||std::abs(v.y)>65536||
           !std::isfinite(v.u)||!std::isfinite(v.v)||!std::isfinite(v.q)||v.fog>255)return false;
    }
    const auto bits=[](float v){return std::bit_cast<std::uint32_t>(v);};
    const auto &a=s.vertices[0],&b=s.vertices[expected>1?1:0],&c=s.vertices[expected-1];
    float lx=std::min({a.x,b.x,c.x}),ly=std::min({a.y,b.y,c.y}),
          hx=std::max({a.x,b.x,c.x}),hy=std::max({a.y,b.y,c.y});
    int x0=0,y0=0,x1=0,y1=0;
    switch(prim){
    case 3:{
        const float area=(b.x-a.x)*(c.y-a.y)-(c.x-a.x)*(b.y-a.y);
        if(!std::isfinite(area)||area==0||!std::isfinite(1.f/area))return false;
        r[1]=0;r[4]=bits(a.x);r[5]=bits(a.y);r[6]=bits(b.x);r[7]=bits(b.y);r[8]=bits(c.x);r[9]=bits(c.y);
        r[10]=bits(1.f/area);
        const float sign=area>0?1.f:-1.f;
        auto inclusive=[&](const Vertex &u,const Vertex &v){
            const auto gx=(u.y-v.y)*sign,gy=(v.x-u.x)*sign;
            return gx>0||(gx==0&&gy>0);
        };
        r[27]=(inclusive(b,c)?1u:0)|(inclusive(c,a)?2u:0)|(inclusive(a,b)?4u:0);
        x0=int(std::floor(std::ceil(lx*samples)/samples));y0=int(std::floor(std::ceil(ly*samples)/samples));
        x1=int(std::ceil(hx))-1;y1=int(std::ceil(hy))-1;
        break;
    }
    case 6:
        if(a.x==b.x||a.y==b.y)return false;
        r[1]=1;r[4]=bits(a.x);r[5]=bits(a.y);r[6]=bits(b.x-a.x);r[7]=bits(b.y-a.y);
        x0=int(std::ceil(lx));y0=int(std::ceil(ly));x1=int(std::ceil(hx))-1;y1=int(std::ceil(hy))-1;
        break;
    case 1:
        r[1]=2;r[4]=bits(a.x);r[5]=bits(a.y);r[6]=bits(b.x);r[7]=bits(b.y);
        r[8]=unsigned(std::max(std::abs(b.x-a.x),std::abs(b.y-a.y)));
        x0=int(std::floor(lx))-1;y0=int(std::floor(ly))-1;x1=int(std::ceil(hx))+1;y1=int(std::ceil(hy))+1;
        break;
    case 0:
        r[1]=3;x0=x1=int(a.x);y0=y1=int(a.y);
        r[4]=unsigned(x0);r[5]=unsigned(y0);break;
    }
    for(unsigned i=0;i<s.count;++i){
        const auto &v=s.vertices[i];
        r[12+i]=(!iip&&(prim==1||prim==3))?c.rgba:v.rgba;
        r[15+3*i]=bits(v.u);r[16+3*i]=bits(v.v);r[17+3*i]=bits(fst?1.f:v.q);
        r[11]|=v.fog<<(8*i);
    }
    r[24]=prim==6?b.z:a.z;
    if(prim==1||prim==3)r[25]=bits(float(std::int64_t(b.z)-a.z));
    if(prim==3)r[26]=bits(float(std::int64_t(c.z)-a.z));
    box[0]=std::max({0,int(scissor_x&65535),x0});
    box[1]=std::max({0,int(scissor_y&65535),y0});
    box[2]=std::min({2047,int(scissor_x>>16),x1});
    box[3]=std::min({2047,int(scissor_y>>16),y1});
    return true;
}
} // namespace ps2::at1_geometry::raster
