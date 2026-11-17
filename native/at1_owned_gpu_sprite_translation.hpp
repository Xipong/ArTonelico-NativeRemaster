#pragma once
// Arithmetic on already-owned, source-authenticated scale-1 sprite captures.
// No scene/resource/camera ownership inference and no live GPU dispatch.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <vector>
#include <utility>
namespace at1::owned_gpu_sprite_translation {
inline float scalar(std::uint32_t word){float value;std::memcpy(&value,&word,4);return value;}
inline bool interpolate(std::span<const std::uint32_t>a,std::span<const std::uint32_t>b,
                        std::uint64_t elapsed,std::uint64_t duration,
                        std::vector<std::uint32_t>&out)noexcept{
 try {
    constexpr unsigned stride=28,count=13;
    if(a.size()!=stride*count||b.size()!=a.size()||!duration||duration>100000000||elapsed>duration)return false;
    std::int64_t common=0;
    for(unsigned i=0;i<count;++i){const auto p=i*stride;
        if(a[p+1]!=1||b[p+1]!=1)return false; // no triangles, RT, HD or specialized flags
        for(unsigned j=0;j<stride;++j)if(j!=2&&j!=3&&j!=4&&a[p+j]!=b[p+j])return false;
        for(const auto record:{a.subspan(p,stride),b.subspan(p,stride)}){
            const auto x=scalar(record[4]),y=scalar(record[5]),w=scalar(record[6]),h=scalar(record[7]);
            if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(w)||!std::isfinite(h)||
               x<0||y<0||w<=0||h<=0||x+w>640||y+h>448||std::trunc(x*16)!=x*16||std::ceil(x)>=std::ceil(x+w)||std::ceil(y)>=std::ceil(y+h))return false;
            // Refuse clipped boxes; the narrow source fixture is wholly inside this viewport.
            if(record[2]!=(std::uint32_t(std::ceil(x))|(std::uint32_t(std::ceil(y))<<16))||
               record[3]!=(std::uint32_t(std::ceil(x+w)-1)|(std::uint32_t(std::ceil(y+h)-1)<<16)))return false;
        }
        const auto dx=std::int64_t(scalar(b[p+4])*16)-std::int64_t(scalar(a[p+4])*16);
        if(dx < -64||dx>64||(i&&dx!=common))return false;common=dx;
    }
    const auto source=elapsed==duration?b:a;
    std::vector<std::uint32_t> candidate(source.begin(),source.end());
    if(!elapsed||elapsed==duration){out=std::move(candidate);return true;}
    for(unsigned i=0;i<count;++i){auto*r=candidate.data()+i*stride;
        const auto start=std::int64_t(scalar(r[4])*16);
        const float x=float(start+common*std::int64_t(elapsed)/std::int64_t(duration))/16;
        const float w=scalar(r[6]);std::memcpy(r+4,&x,4);
        r[2]=(r[2]&0xffff0000u)|std::uint32_t(std::ceil(x));
        r[3]=(r[3]&0xffff0000u)|std::uint32_t(std::ceil(x+w)-1);
    }
    out=std::move(candidate);return true;
 }catch(const std::bad_alloc&){return false;}
}
}
