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
std::vector<u32> data;
u32 arrayLength(const std::vector<u32>*d){return u32(d->size());}
struct Setup {u32 hd=0,tw=0,th=0,modes=0,flags=0,minu=0,maxu=0,minv=0,maxv=0;};
constexpr u32 F_BILINEAR=16384;
bool has(Setup s,u32 f){return (s.flags&f)!=0;}
u32 mode(Setup s,u32 sh,u32 n){return (s.modes>>sh)&((1u<<n)-1);}
u32 blend4(u32 a,u32 b,u32 c,u32 d,f32 x,f32 y){
    u32 v=0;for(u32 k=0;k<32;k+=8){f32 aa=f32((a>>k)&255),bb=f32((b>>k)&255),cc=f32((c>>k)&255),dd=f32((d>>k)&255);
        auto top=aa+(bb-aa)*x,bottom=cc+(dd-cc)*x;v|=u32(clamp(top+(bottom-top)*y+0.5f,0.f,255.f))<<k;}return v;
}
#include "native_hd_sampling_cpu.hpp"
unsigned checks=0;
void check(bool ok,const char*why){++checks;if(!ok)throw std::runtime_error(why);}
void bind(const at1::hd::Image&im,u32 sw,u32 sh,u32 ox=0,u32 oy=0){
    data={8,im.width,im.height,ox,oy,sw,sh,im.format};data.insert(data.end(),im.blocks.begin(),im.blocks.end());
}
int main(){try{
    Setup s;
    // 1000 reproducible BC blocks per format: every color/alpha selector,
    // both BC1/BC3 endpoint orders and BC3's cross-u32 alpha index.
    u32 seed=29;auto random=[&](){seed=seed*1664525u+1013904223u;return seed;};
    for(u32 fmt:{1u,2u,3u})for(unsigned n=0;n<1000;++n){
        at1::hd::Image im;im.width=im.height=4;im.format=fmt;
        std::vector<u32> blocks(fmt==1?2u:4u);
        for(auto &word:blocks) word=random();
        im.blocks=std::move(blocks);
        bind(im,1,1);
        for(u32 y=0;y<4;++y)for(u32 x=0;x<4;++x)check(hd_tap(s,i32(x),i32(y))==at1::hd::decode_texel(im,x,y),"WGSL BC tap differs from independent CPU oracle");
    }
    at1::hd::Image im;im.width=im.height=4;im.format=3;im.blocks={128u,0u,0x07e0f800u,0xe4e4e4e4u};bind(im,1,1);
    auto a=sample_hd(s,0.125f,0.125f),b=sample_hd(s,0.375f,0.125f);
    check(a!=b && (a&0xffffffu)==255u && (b&0xffffffu)==0xff00u,"4x fractional coordinates collapsed to native floor");
    check((a>>24)==128,"raw alpha changed");
    check(sample_hd(s,1.125f,0.125f)==a && sample_hd(s,-0.875f,0.125f)==a,"repeat signed tap/period mismatch");
    s.modes=1u<<24;check(sample_hd(s,-1.f,0.125f)==a,"clamp left edge mismatch");
    s.flags=F_BILINEAR;check((sample_hd(s,0.25f,0.125f)&0xffffffu)==0x8080u,"HD half-texel/bilinear mismatch");
    // Whole native-coordinate modes are applied to every HD tap, preserving
    // the subpixel within the wrapped texel rather than flooring it away.
    for(int p=-20;p<60;++p){
        check(hd_wrap(p,4,8,0,0,0)==((p%32)+32)%32,"repeat mismatch");
        check(hd_wrap(p,4,8,1,0,0)==clamp(p,0,31),"clamp mismatch");
        check(hd_wrap(p,4,8,2,2,4)==clamp(p,8,19),"region clamp mismatch");
        int native=int(std::floor(float(p)/4)),sub=p-native*4;
        check(hd_wrap(p,4,8,3,3,16)==int((u32(native)&3u)|16u)*4+sub,"region repeat mismatch");
    }
    bind(im,1,1,16,8);s={};s.tw=5;s.th=4;s.modes=(2u<<24)|(2u<<26);s.minu=s.maxu=16;s.minv=s.maxv=8;
    check(sample_hd(s,16.125f,8.125f)==a && sample_hd(s,16.375f,8.125f)==b,"current region origin/fractional phase mismatch");
    std::printf("NATIVE_HD_SAMPLING_CPU PASS checks=%u WGSL_lowering=arithmetic_only GPU_validation=NOT_RUN\n",checks);return 0;
}catch(const std::exception&e){std::fprintf(stderr,"NATIVE_HD_SAMPLING_CPU FAIL %s\n",e.what());return 1;}}
