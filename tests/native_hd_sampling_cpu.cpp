// CPU execution of mechanically lowered production WGSL arithmetic, not a WGSL
// validator or graphics device. Generated snippet is byte-bound by the runner.
#include "at1_hd_textures.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>
using u32=std::uint32_t;using i32=std::int32_t;using f32=float;
using std::clamp;using std::min;using std::max;using std::floor;
struct U3 {u32 x,y,z;explicit U3(u32 a):x(a),y(a),z(a){} U3(u32 a,u32 b,u32 c):x(a),y(b),z(c){}};
U3 operator+(U3 a,U3 b){return U3(a.x+b.x,a.y+b.y,a.z+b.z);}
U3 operator*(U3 a,u32 b){return U3(a.x*b,a.y*b,a.z*b);}
U3 operator/(U3 a,u32 b){return U3(a.x/b,a.y/b,a.z/b);}
template<class T> T select(T a,T b,bool c){return c?b:a;}
// Only the vector operations used by the extracted WGSL body. No texture
// address, decode, phase or interpolation rule is reimplemented here.
template<class T> struct vec2 {
    T x,y;
    explicit vec2(T v):x(v),y(v){}
    vec2(T a,T b):x(a),y(b){}
    template<class U> explicit vec2(vec2<U> v):x(T(v.x)),y(T(v.y)){}
    vec2 operator+(vec2 v) const {return {x+v.x,y+v.y};}
    vec2 operator+(T v) const {return *this+vec2(v);}
    vec2 operator-(vec2 v) const {return {x-v.x,y-v.y};}
    vec2 operator-(T v) const {return *this-vec2(v);}
    vec2 operator*(vec2 v) const {return {x*v.x,y*v.y};}
    vec2 operator/(vec2 v) const {return {x/v.x,y/v.y};}
    vec2 operator&(vec2 v) const {return {x&v.x,y&v.y};}
    vec2 operator<<(vec2 v) const {return {x<<v.x,y<<v.y};}
    vec2 operator>>(vec2 v) const {return {x>>v.x,y>>v.y};}
};
template<class T> vec2<T> clamp(vec2<T> v,vec2<T> lo,vec2<T> hi){return {clamp(v.x,lo.x,hi.x),clamp(v.y,lo.y,hi.y)};}
vec2<f32> floor(vec2<f32> v){return {floor(v.x),floor(v.y)};}
template<class T> struct vec4 {
    T x,y,z,w;
    explicit vec4(T v):x(v),y(v),z(v),w(v){}
    vec4(T a,T b,T c,T d):x(a),y(b),z(c),w(d){}
    template<class U> explicit vec4(vec4<U> v):x(T(v.x)),y(T(v.y)),z(T(v.z)),w(T(v.w)){}
    vec4 operator+(vec4 v) const {return {x+v.x,y+v.y,z+v.z,w+v.w};}
    vec4 operator-(vec4 v) const {return {x-v.x,y-v.y,z-v.z,w-v.w};}
    vec4 operator*(T v) const {return {x*v,y*v,z*v,w*v};}
};
vec4<f32> clamp(vec4<f32> v,vec4<f32> lo,vec4<f32> hi){return {clamp(v.x,lo.x,hi.x),clamp(v.y,lo.y,hi.y),clamp(v.z,lo.z,hi.z),clamp(v.w,lo.w,hi.w)};}
vec4<f32> floor(vec4<f32> v){return {floor(v.x),floor(v.y),floor(v.z),floor(v.w)};}
std::vector<u32> scene_arena, texture_pixels;
std::array<u32,46> setups;
u32 arrayLength(const std::vector<u32>*d){return u32(d->size());}
#include "native_hd_sampling_cpu.hpp"
unsigned checks=0;
void check(bool ok,const char*why){++checks;if(!ok)throw std::runtime_error(why);}
u32 pack(vec4<f32> v){return u32(v.x)|(u32(v.y)<<8)|(u32(v.z)<<16)|(u32(v.w)<<24);}
u32 sample(f32 u,f32 v,bool linear=false,vec4<f32> world_bounds=vec4<f32>(0)){
    return pack(pc_hd_sample(0,{u,v},linear,world_bounds));
}
void bind(const at1::hd::Image&im,u32 sw,u32 sh,u32 ox=0,u32 oy=0,bool resident=false){
    scene_arena={8,im.width,im.height,ox,oy,sw,sh,im.format};
    scene_arena.insert(scene_arena.end(),im.blocks.begin(),im.blocks.end());
    texture_pixels=scene_arena;
    auto &inactive=resident?scene_arena:texture_pixels;
    std::fill(inactive.begin()+8,inactive.end(),0u);
    setups.fill(0);
    setups[41]=resident?524288u:0u;
}
int main(){try{
    // 1000 reproducible BC blocks per format: every color/alpha selector,
    // both BC1/BC3 endpoint orders and BC3's cross-u32 alpha index.
    u32 seed=29;auto random=[&](){seed=seed*1664525u+1013904223u;return seed;};
    for(bool resident:{false,true})for(u32 fmt:{1u,2u,3u})for(unsigned n=0;n<1000;++n){
        at1::hd::Image im;im.width=im.height=4;im.format=fmt;
        std::vector<u32> blocks(fmt==1?2u:4u);
        for(auto &word:blocks) word=random();
        im.blocks=std::move(blocks);
        bind(im,1,1,0,0,resident);
        const auto texture=pc_hd_texture(0);
        for(u32 y=0;y<4;++y)for(u32 x=0;x<4;++x)check(pack(pc_hd_tap(texture,{i32(x),i32(y)}))==at1::hd::decode_texel(im,x,y),"WGSL BC tap differs from independent CPU oracle");
    }
    at1::hd::Image im;im.width=im.height=4;im.format=3;im.blocks={128u,0u,0x07e0f800u,0xe4e4e4e4u};bind(im,1,1);
    auto a=sample(0.125f,0.125f),b=sample(0.375f,0.125f);
    check(a!=b && (a&0xffffffu)==255u && (b&0xffffffu)==0xff00u,"4x fractional coordinates collapsed to native floor");
    check((a>>24)==128,"raw alpha changed");
    check(sample(1.125f,0.125f)==a && sample(-0.875f,0.125f)==a,"repeat signed tap/period mismatch");
    setups[7]=1u<<24;check(sample(-1.f,0.125f)==a,"clamp left edge mismatch");
    check((sample(0.25f,0.125f,true)&0xffffffu)==0x8080u,"HD half-texel/bilinear mismatch");
    // Whole native-coordinate modes are applied to every HD tap, preserving
    // the subpixel within the wrapped texel rather than flooring it away.
    for(int p=-20;p<60;++p){
        check(pc_hd_wrap(p,4,8,0,0,0)==((p%32)+32)%32,"repeat mismatch");
        check(pc_hd_wrap(p,4,8,1,0,0)==clamp(p,0,31),"clamp mismatch");
        check(pc_hd_wrap(p,4,8,2,2,4)==clamp(p,8,19),"region clamp mismatch");
        int native=int(std::floor(float(p)/4)),sub=p-native*4;
        check(pc_hd_wrap(p,4,8,3,3,16)==int((u32(native)&3u)|16u)*4+sub,"region repeat mismatch");
    }
    bind(im,1,1,16,8);setups[15]=5u|(4u<<8);setups[7]=(2u<<24)|(2u<<26);
    setups[18]=16u|(16u<<16);setups[19]=8u|(8u<<16);
    check(sample(16.125f,8.125f)==a && sample(16.375f,8.125f)==b,"current region origin/fractional phase mismatch");
    for(bool resident:{false,true}){
        bind(im,1,1,0,0,resident);
        const auto first=sample(0.125f,0.125f),last=sample(0.875f,0.125f);
        check(first!=last,"bounds witnesses must have distinct edge colors");
        setups[41]|=4u;
        check(sample(-0.125f,0.125f)==first && sample(1.125f,0.125f)==last,
              "packed guest bounds lost native subtexel clipping");
        bind(im,1,1,16,8,resident);
        setups[15]=5u|(4u<<8); // the source page must contain the replacement origin
        setups[41]|=4u|262144u;
        setups[43]=setups[44]=3u|(3u<<16); // must be replaced by explicit world bounds
        check(sample(15.875f,8.125f,false,{16,8,16,8})==first &&
              sample(17.125f,8.125f,false,{16,8,16,8})==last,
              "explicit world bounds lost image origin or native subtexel clipping");
        bind(im,1,1,0,0,resident);
        setups[41]|=4u|262144u;
        check(sample(1.125f,0.125f,false,{0,0,1,0})==first,
              "world bounds prevented authored repeat across the guest page edge");
        auto &active=resident?texture_pixels:scene_arena;
        active.pop_back();
        check(pack(pc_hd_tap(pc_hd_texture(0),{0,0}))==0,
              "BC payload bounds used the inactive image buffer length");
    }
    std::printf("NATIVE_HD_SAMPLING_CPU PASS checks=%u WGSL_lowering=arithmetic_only GPU_validation=NOT_RUN\n",checks);return 0;
}catch(const std::exception&e){std::fprintf(stderr,"NATIVE_HD_SAMPLING_CPU FAIL %s\n",e.what());return 1;}}
