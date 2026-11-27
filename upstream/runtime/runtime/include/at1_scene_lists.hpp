#pragma once

#include "at1_scene_visibility.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>

// Native owners of the retail scene collections. The guest frame is the
// continuation record: a yielding game callback can unwind the host stack and
// re-enter the same native owner without losing its ordinal or material cache.
// Object callbacks still have their original arguments, return PCs and order.
// The generated EE list/projection bodies are not an execution fallback.
namespace ps2::at1_scene_lists {
namespace detail {
inline constexpr std::array<unsigned,10> saved_model_regs{16,17,18,19,20,21,22,23,30,31};
inline constexpr unsigned display=0xade9c0;

inline bool invoke(Cpu &c,unsigned target,unsigned continuation,unsigned depth) {
    set32(c.r[31],continuation);
    c.pc=target;
    if(depth<kMaxDepth) dispatch(c,0,depth+1);
    return c.pc==continuation;
}
inline bool pause(Cpu &c,unsigned continuation) {
    if(c.budget>=0 || !preempt(c)) return false;
    c.pc=continuation|kUnwind;
    return true;
}
inline void save(Cpu &c,unsigned bytes,unsigned at,std::span<const unsigned> regs) {
    set32(c.r[29],c.r[29].w[0]-bytes);
    for(unsigned i=0;i<regs.size();++i) st64(c.r[29].w[0]+at+8*i,c.r[regs[i]].d[0]);
}
inline void restore(Cpu &c,unsigned bytes,unsigned at,std::span<const unsigned> regs) {
    const auto sp=c.r[29].w[0];
    for(unsigned i=0;i<regs.size();++i) c.r[regs[i]].d[0]=ld64(sp+at+8*i);
    set32(c.r[29],sp+bytes);
    c.pc=c.r[31].w[0];
}
inline void material(Cpu &c,unsigned object) {
    const auto value=ld32(object+308);
    c.budget-=3;
    if(value!=c.r[20].w[0]) {
        set32(c.r[20],value);
        st32(object+44,value);
        c.budget-=2;
    }
}
inline void packet_args(Cpu &c) {
    set32(c.r[4],ld32(0xade9a0));
    c.r[5].d[0]=c.r[6].d[0]=0;
}
inline void zero_args(Cpu &c) { c.r[4].d[0]=c.r[5].d[0]=0; }
inline void camera_args(Cpu &c,bool background) {
    c.f[12]=ld32(0xa7ec00);
    c.f[13]=ld32(0xa7ec04);
    c.f[14]=ld32(0xa7ec08);
    if(background) c.f[14]=fp::ee::mul(c.fcr31,c.f[14],c.f[20]);
    c.f[15]=ld32(0xa77af0);
}
inline void transform(Cpu &c,unsigned source,unsigned destination) {
    ld128(source&~15u,c.vu0.vf[4]);
    vu::mulabc4<0>(c.vu0,15,16,c.vu0.vf[4].w[0]);
    vu::maddabc4<0>(c.vu0,15,17,c.vu0.vf[4].w[1]);
    vu::maddabc4<0>(c.vu0,15,18,c.vu0.vf[4].w[2]);
    vu::maddbc4<1>(c.vu0,15,destination,19,c.vu0.vf[4].w[3]);
}
inline void camera_matrix(Cpu &c,unsigned model) {
    for(unsigned column=0;column<4;++column) ld128(0xc26930+16*column,c.vu0.vf[4+column]);
    for(unsigned column=0;column<4;++column) {
        ld128((model+16*column)&~15u,c.vu0.vf[8]);
        vu::mulabc4<0>(c.vu0,15,4,c.vu0.vf[8].w[0]);
        vu::maddabc4<0>(c.vu0,15,5,c.vu0.vf[8].w[1]);
        vu::maddabc4<0>(c.vu0,15,6,c.vu0.vf[8].w[2]);
        vu::maddbc4<1>(c.vu0,15,16+column,7,c.vu0.vf[8].w[3]);
    }
}
inline bool axis(std::int32_t lo,std::int32_t hi,std::int32_t first,std::int32_t last) {
    return lo<first ? first<hi : (last<hi ? lo<last : true);
}
} // namespace detail

// Eight-corner projection and admission, shared by every model type, including
// animated, skinned, billboard and custom far-plane records. The transform
// updater remains a simulation callback; no material graph whitelist controls
// whether an object is allowed to enter the native viewport.
inline void project_model(Cpu &c,unsigned pc,unsigned depth) {
    constexpr std::array<unsigned,5> saved{16,17,18,19,31};
    const auto finish=[&](bool rejected) {
        set32(c.r[2],rejected);
        c.budget-=7;
        detail::restore(c,208,160,saved);
    };
    if(pc==0x14f4bc) {
        detail::save(c,208,160,saved);
        c.r[17].d[0]=c.r[4].d[0];
        c.r[18].d[0]=c.r[19].d[0]=0;
        set32(c.r[16],c.r[4].w[0]+320);
        c.r[4].d[0]=c.r[16].d[0];
        c.budget-=12;
        if(!detail::invoke(c,0x151898,0x14f4ec,depth)) return;
        pc=0x14f4ec;
    }
    if(pc==0x14f4ec) {
        detail::camera_matrix(c,c.r[16].w[0]);
        c.budget-=29;
        if(ld32(c.r[17].w[0]+288)) { finish(false); return; }
        c.r[13].d[0]=0;
        set32(c.r[12],0xc26870);
        set32(c.r[11],65536);
        c.budget-=5;
        pc=0x14f574;
    }
    if(pc!=0x14f574) { bad_entry(c,pc); return; }

    const bool wide=at1_widescreen::session().native_ui_active();
    const auto sp=c.r[29].w[0],object=c.r[17].w[0];
    while(c.r[13].w[0]<8) {
        const auto vertex=sp+16*c.r[13].w[0];
        detail::transform(c,object+144+16*c.r[13].w[0],5);
        vu::div(c.vu0,c.vu0.vf[0].w[3],c.vu0.vf[5].w[3]);
        c.r[8].d[0]=0x450e000045140000ull;
        c.r[9].d[0]=0x44e4000044d80000ull;
        c.vu0.vf[29]=c.r[8];
        c.vu0.vf[30]=c.r[9];
        ctc2(c,16,0);
        vu::mulbc4<0>(c.vu0,14,5,5,c.vu0.q);
        vu::sub4<0>(c.vu0,13,7,5,30);
        vu::sub4<1>(c.vu0,12,7,29,5);
        vu::ftoi4(c.vu0,15,6,5,4);
        vu::ftoi4(c.vu0,3,6,5,0);
        st128(vertex&~15u,c.vu0.vf[6]);
        const auto x=c.vu0.vf[6].sw[0],y=c.vu0.vf[6].sw[1];
        const auto custom=ld32(object+304);
        const bool point_inside=wide ? at1_scene_visibility::overlaps_apron(x,x,y,y)
                                     : (cfc2(c,16)&192u)==0;
        c.budget-=32;
        if(point_inside) {
            c.budget-=3;
            if(!custom) { c.budget-=2; finish(false); return; }
            c.f[1]=fp::cvt_s_w(c.vu0.vf[6].w[3]);
            c.f[0]=ld32(custom+36);
            fpu_compare(c,fp::key(c.f[1])<=fp::key(c.f[0]));
            c.budget-=8;
            if(c.fcr31&kFpuCondition) { finish(false); return; }
            c.budget-=1;
        }
        c.f[1]=fp::cvt_s_w(c.vu0.vf[6].w[3]);
        c.f[0]=ld32(custom ? custom+36 : 0xc26870+456);
        fpu_compare(c,fp::key(c.f[0])<fp::key(c.f[1]));
        c.budget-=custom ? 10 : 9;
        if(c.fcr31&kFpuCondition) set32(c.r[18],c.r[18].w[0]+1);
        c.budget-=5;
        if(c.vu0.vf[6].sw[3]<0) {
            st32(vertex,65536u-c.vu0.vf[6].w[0]);
            st32(vertex+4,65536u-c.vu0.vf[6].w[1]);
            set32(c.r[19],c.r[19].w[0]+1);
            c.budget-=7;
        }
        set32(c.r[13],c.r[13].w[0]+1);
        c.budget-=3;
        if(c.r[13].w[0]<8 && detail::pause(c,0x14f574)) return;
    }
    c.budget-=3;
    if(c.r[18].w[0]==8) { finish(true); return; }
    c.budget-=3;
    if(c.r[19].w[0]==8) { finish(true); return; }

    Reg128 lo{},hi{},corner{};
    ld128(sp,lo); hi=lo;
    for(unsigned i=1;i<8;++i) {
        ld128(sp+16*i,corner);
        for(unsigned lane=0;lane<4;++lane) {
            lo.sw[lane]=std::min(lo.sw[lane],corner.sw[lane]);
            hi.sw[lane]=std::max(hi.sw[lane],corner.sw[lane]);
        }
    }
    st128(sp+128,lo); st128(sp+144,hi);
    c.budget-=104;
    bool visible;
    if(wide) visible=at1_scene_visibility::overlaps_apron(lo.sw[0],hi.sw[0],lo.sw[1],hi.sw[1]);
    else {
        visible=true;
        for(unsigned lane=0;lane<2;++lane)
            visible&=detail::axis(lo.sw[lane],hi.sw[lane],
                std::bit_cast<std::int32_t>(ld32(0x592da0+4*lane)),
                std::bit_cast<std::int32_t>(ld32(0x592db0+4*lane)));
    }
    c.budget-=40;
    finish(!visible);
}

// The unsorted passes own selection before projection, camera setup, shared
// material caching and the transition into the depth-sorted passes.
inline void render_models(Cpu &c,unsigned pc,unsigned depth) {
    for(;;) switch(pc) {
    case 0x14fe1c:
        detail::save(c,96,0,detail::saved_model_regs);
        st32(c.r[29].w[0]+80,c.f[20]);
        c.r[17].d[0]=c.r[4].d[0]; c.r[18].d[0]=c.r[5].d[0];
        c.r[30].d[0]=0; set32(c.r[22],detail::display); set32(c.r[20],~0u);
        c.budget-=20;
        c.r[19].d[0]=0; c.budget-=2;
        if(ld32(detail::display+48)) {
            set32(c.r[4],detail::display);
            if(!detail::invoke(c,0x10694c,0x14fe74,depth)) return;
            pc=0x14fe74;
        } else {
            if(!detail::invoke(c,0x32d808,0x14fe84,depth)) return;
            pc=0x14fe84;
        }
        continue;
    case 0x14fe74: c.r[19].d[0]=0; c.budget-=2; [[fallthrough]];
    case 0x14fe84:
        c.r[16].d[0]=0; c.budget-=2;
        if(c.r[18].sd[0]<=0) { pc=0x14ff28; continue; }
        set32(c.r[21],5); set32(c.r[23],0xa7ec00); c.f[20]=ld32(0xa77aec);
        c.budget-=7; pc=0x14fea8; continue;
    case 0x14fea8: {
        const auto object=ld32(c.r[17].w[0]+4*c.r[16].w[0]);
        c.budget-=5;
        if(ld32(object+88)!=5) { pc=0x14ff18; continue; }
        c.budget-=2;
        if(c.r[19].d[0]) { pc=0x14feec; continue; }
        detail::camera_args(c,true); c.budget-=9;
        if(!detail::invoke(c,0x12c888,0x14fee8,depth)) return;
        pc=0x14fee8; continue;
    }
    case 0x14fee8: c.budget-=1; [[fallthrough]];
    case 0x14feec: {
        const auto object=ld32(c.r[17].w[0]+4*c.r[16].w[0]);
        detail::material(c,object); set32(c.r[19],1); c.budget-=6;
        set32(c.r[4],object);
        if(!detail::invoke(c,0x14fccc,0x14ff18,depth)) return;
        pc=0x14ff18; continue;
    }
    case 0x14ff18:
        set32(c.r[16],c.r[16].w[0]+1); c.budget-=4;
        if(c.r[16].sd[0]<c.r[18].sd[0]) {
            if(detail::pause(c,0x14fea8)) return;
            pc=0x14fea8; continue;
        }
        [[fallthrough]];
    case 0x14ff28:
        c.budget-=2;
        if(!c.r[19].d[0]) { pc=0x14ffd4; continue; }
        set32(c.r[4],detail::display); c.r[5].d[0]=0; c.budget-=2;
        if(!detail::invoke(c,0x10ec9c,0x14ff38,depth)) return;
        pc=0x14ff38; continue;
    case 0x14ff38:
        set32(c.r[4],detail::display); c.budget-=2;
        if(!detail::invoke(c,0x10694c,0x14ff40,depth)) return;
        pc=0x14ff40; continue;
    case 0x14ff40:
        detail::packet_args(c); c.budget-=5;
        if(!detail::invoke(c,0x33fa78,0x14ff54,depth)) return;
        pc=0x14ff54; continue;
    case 0x14ff54:
        detail::zero_args(c); c.budget-=3;
        if(!detail::invoke(c,0x33dd00,0x14ff60,depth)) return;
        pc=0x14ff60; continue;
    case 0x14ff60:
        c.budget-=5;
        if(std::bit_cast<std::int32_t>(ld32(0xadea24))>=-1) {
            c.budget-=2;
            if(!detail::invoke(c,0x32d5b8,0x14ff7c,depth)) return;
        }
        pc=0x14ff7c; continue;
    case 0x14ff7c:
        set32(c.r[4],detail::display); set32(c.r[5],2); c.budget-=3;
        if(!detail::invoke(c,0x10ec9c,0x14ff88,depth)) return;
        pc=0x14ff88; continue;
    case 0x14ff88:
        set32(c.r[4],detail::display); c.budget-=2;
        if(!detail::invoke(c,0x10694c,0x14ff90,depth)) return;
        pc=0x14ff90; continue;
    case 0x14ff90:
        detail::packet_args(c); c.budget-=5;
        if(!detail::invoke(c,0x33fa78,0x14ffa4,depth)) return;
        pc=0x14ffa4; continue;
    case 0x14ffa4:
        detail::zero_args(c); c.budget-=3;
        if(!detail::invoke(c,0x33dd00,0x14ffb0,depth)) return;
        pc=0x14ffb0; continue;
    case 0x14ffb0:
        detail::camera_args(c,false); c.budget-=9;
        if(!detail::invoke(c,0x12c888,0x14ffd4,depth)) return;
        pc=0x14ffd4; continue;
    case 0x14ffd4:
        c.r[16].d[0]=0; c.budget-=2;
        pc=c.r[18].sd[0]<=0 ? 0x150030 : 0x14ffe0; continue;
    case 0x14ffe0: {
        const auto object=ld32(c.r[17].w[0]+4*c.r[16].w[0]);
        c.budget-=5;
        if(ld32(object+88)) { set32(c.r[30],1); pc=0x150018; continue; }
        detail::material(c,object); set32(c.r[4],object); c.budget-=5;
        if(!detail::invoke(c,0x14fccc,0x150018,depth)) return;
        pc=0x150018; continue;
    }
    case 0x150018:
        set32(c.r[16],c.r[16].w[0]+1); c.budget-=5;
        if(c.r[16].sd[0]<c.r[18].sd[0]) {
            if(detail::pause(c,0x14ffe0)) return;
            pc=0x14ffe0; continue;
        }
        [[fallthrough]];
    case 0x150030:
        detail::packet_args(c); c.budget-=5;
        if(!detail::invoke(c,0x33fa78,0x150044,depth)) return;
        pc=0x150044; continue;
    case 0x150044:
        detail::zero_args(c); c.budget-=3;
        if(!detail::invoke(c,0x33dd00,0x150050,depth)) return;
        pc=0x150050; continue;
    case 0x150050:
        c.budget-=5;
        if(std::bit_cast<std::int32_t>(ld32(0xadea24))>=-1) {
            c.budget-=2;
            if(!detail::invoke(c,0x32d5b8,0x15006c,depth)) return;
        }
        pc=0x15006c; continue;
    case 0x15006c:
        c.budget-=2;
        c.r[16].d[0]=ld64(c.r[29].w[0]);
        if(c.r[30].d[0]) {
            c.r[4].d[0]=c.r[17].d[0]; c.r[5].d[0]=c.r[18].d[0]; c.r[6].d[0]=c.r[20].d[0];
            c.budget-=4;
            if(!detail::invoke(c,0x1500b8,0x150084,depth)) return;
        }
        pc=0x150084; continue;
    case 0x150084:
        c.f[20]=ld32(c.r[29].w[0]+80); c.budget-=13;
        detail::restore(c,96,0,detail::saved_model_regs); return;
    default: bad_entry(c,pc); return;
    }
}

// Stable retail bucket order: reverse insertion within each of the 4096 depth
// buckets, followed by the 2/3, 1 and 4 material passes. Native visibility writes
// the ordinary visibility/depth fields, so every type uses the same list and
// there are no special tagged fringe entries or synthetic zero-depth draws.
inline void sort_models(Cpu &c,unsigned pc,unsigned depth) {
    for(;;) switch(pc) {
    case 0x1500b8:
        detail::save(c,32896,32816,detail::saved_model_regs);
        c.r[18].d[0]=c.r[4].d[0]; c.r[19].d[0]=c.r[5].d[0]; c.r[20].d[0]=c.r[6].d[0];
        set32(c.r[5],c.r[5].w[0]*8); set32(c.r[4],16); c.budget-=20;
        if(!detail::invoke(c,0x100388,0x150108,depth)) return;
        pc=0x150108; continue;
    case 0x150108:
        c.r[23].d[0]=c.r[2].d[0]; c.r[13].d[0]=0; c.budget-=8;
        [[fallthrough]];
    case 0x150110:
        while(c.r[13].w[0]<4095) {
            const auto bucket=c.r[29].w[0]+8*c.r[13].w[0];
            st32(bucket,bucket+8); st32(bucket+4,0);
            set32(c.r[13],c.r[13].w[0]+1); c.budget-=8;
            if(c.r[13].w[0]<4095 && detail::pause(c,0x150110)) return;
        }
        st32(c.r[29].w[0]+32760,0); st32(c.r[29].w[0]+32764,0); c.budget-=5;
        pc=0x150118; continue;
    case 0x150118:
        c.r[17].d[0]=c.r[21].d[0]=0;
        set32(c.r[22],5); set32(c.r[30],c.r[29].w[0]+32784);
        st32(c.r[29].w[0]+32800,c.r[29].w[0]+32768);
        st32(c.r[29].w[0]+32804,c.r[29].w[0]+32784);
        st32(c.r[29].w[0]+32808,c.r[29].w[0]+32768);
        c.budget-=22;
        pc=c.r[19].sd[0]>0 ? 0x150170 : 0x1502b0; continue;
    case 0x150170: {
        set32(c.r[16],c.r[18].w[0]+4*c.r[17].w[0]);
        set32(c.r[4],ld32(c.r[16].w[0]));
        const auto type=ld32(c.r[4].w[0]+88); c.budget-=7;
        if(type==0 || type==5) { pc=0x1502a0; continue; }
        c.budget-=2;
        if(!detail::invoke(c,0x14f4bc,0x150194,depth)) return;
        pc=0x150194; continue;
    }
    case 0x150194: {
        const auto object=ld32(c.r[16].w[0]);
        st32(object+108,c.r[2].d[0]!=0); c.budget-=6;
        if(c.r[2].d[0] || !ld32(object+512)) { pc=0x1502a0; continue; }
        detail::transform(c,object+144,5);
        st128((object+112)&~15u,c.vu0.vf[5]); c.budget-=17;
        const auto sp=c.r[29].w[0];
        if(!c.r[21].d[0]) {
            st128(sp+32768,c.vu0.vf[5]); st128(sp+32784,c.vu0.vf[5]);
            set32(c.r[21],1); c.budget-=16;
        } else {
            ld128(sp+32768,c.vu0.vf[4]);
            vu::mini4(c.vu0,15,4,4,5); st128(sp+32768,c.vu0.vf[4]);
            ld128(sp+32784,c.vu0.vf[4]);
            vu::max4(c.vu0,15,4,4,5); st128(sp+32784,c.vu0.vf[4]); c.budget-=19;
        }
        set32(c.r[4],object);
        const auto type=ld32(object+88); c.budget-=7;
        if(type==1 || type==2) {
            c.budget-=2;
            if(!detail::invoke(c,0x1511f0,0x1502a0,depth)) return;
        }
        pc=0x1502a0; continue;
    }
    case 0x1502a0:
        set32(c.r[17],c.r[17].w[0]+1); c.budget-=4;
        if(c.r[17].sd[0]<c.r[19].sd[0]) {
            if(detail::pause(c,0x150170)) return;
            pc=0x150170; continue;
        }
        [[fallthrough]];
    case 0x1502b0:
        c.f[2]=ld32(c.r[29].w[0]+32796); c.f[1]=ld32(c.r[29].w[0]+32780);
        fpu_compare(c,fp::key(c.f[1])==fp::key(c.f[2])); c.budget-=7;
        if(c.fcr31&kFpuCondition) { c.f[1]=0; c.budget-=1; }
        else {
            c.f[1]=fp::ee::sub(c.fcr31,c.f[1],c.f[2]);
            c.f[0]=ld32(0xa77af4); c.f[1]=fp::ee::div(c.fcr31,c.f[0],c.f[1]); c.budget-=9;
        }
        c.r[17].d[0]=0; c.budget-=4; pc=0x150304; continue;
    case 0x150304:
        while(c.r[17].sd[0]<c.r[19].sd[0]) {
            const auto index=c.r[17].w[0],object=ld32(c.r[18].w[0]+4*index),type=ld32(object+88);
            c.budget-=13;
            if(type && type!=5 && !ld32(object+108) && ld32(object+512)) {
                const auto entry=c.r[23].w[0]+8*index;
                st32(entry+4,index+1);
                c.f[0]=fp::ee::sub(c.fcr31,ld32(object+124),c.f[2]);
                c.f[0]=fp::ee::mul(c.fcr31,c.f[0],c.f[1]); c.f[3]=fp::cvt_w_s(c.f[0]);
                const auto depth_key=std::clamp(std::bit_cast<std::int32_t>(c.f[3]),0,4095);
                const auto bucket=c.r[29].w[0]+8*depth_key;
                st32(entry,ld32(bucket)); st32(bucket,entry); c.budget-=23;
            }
            set32(c.r[17],index+1); c.budget-=4;
            if(c.r[17].sd[0]<c.r[19].sd[0] && detail::pause(c,0x150304)) return;
        }
        c.r[16].d[0]=c.r[29].d[0]; c.r[21].d[0]=0; c.budget-=3;
        pc=0x1503b8; continue;
    case 0x1503b8: case 0x150438: case 0x1504f4: {
        const auto loop=pc;
        const auto start=loop==0x1503b8 ? 0x150404u : loop==0x150438 ? 0x15047cu : 0x150538u;
        const auto done=loop==0x1503b8 ? 0x150410u : loop==0x150438 ? 0x150488u : 0x150544u;
        while(c.r[16].w[0]) {
            const auto ordinal=ld32(c.r[16].w[0]+4); c.budget-=2;
            if(ordinal) {
                set32(c.r[17],ld32(c.r[18].w[0]+4*(ordinal-1)));
                const auto type=ld32(c.r[17].w[0]+88); c.budget-=loop==0x1503b8 ? 8 : 6;
                const bool selected=loop==0x1503b8 ? type==2 || type==3 : type==(loop==0x150438 ? 1u : 4u);
                if(selected) {
                    detail::material(c,c.r[17].w[0]); c.budget-=2;
                    if(!c.r[21].d[0]) {
                        set32(c.r[21],1); c.budget-=2;
                        if(!detail::invoke(c,0x32d808,start,depth)) return;
                    }
                    pc=start; break;
                }
            }
            set32(c.r[16],ld32(c.r[16].w[0])); c.budget-=3;
            if(c.r[16].w[0] && detail::pause(c,loop)) return;
        }
        if(!c.r[16].w[0]) pc=done;
        continue;
    }
    case 0x150404: case 0x15047c: case 0x150538: {
        const auto continuation=pc==0x150404 ? 0x15040cu : pc==0x15047c ? 0x150484u : 0x150540u;
        c.r[4].d[0]=c.r[17].d[0]; c.budget-=2;
        if(!detail::invoke(c,0x14f7c4,continuation,depth)) return;
        pc=continuation; continue;
    }
    case 0x15040c: case 0x150484: case 0x150540: {
        const auto loop=pc==0x15040c ? 0x1503b8u : pc==0x150484 ? 0x150438u : 0x1504f4u;
        set32(c.r[16],ld32(c.r[16].w[0])); c.budget-=3;
        if(c.r[16].w[0] && detail::pause(c,loop)) return;
        pc=loop; continue;
    }
    case 0x150410:
        c.budget-=2;
        if(c.r[21].d[0]) {
            c.budget-=2;
            if(!detail::invoke(c,0x32d5b8,0x150428,depth)) return;
        }
        pc=0x150428; continue;
    case 0x150428:
        c.r[16].d[0]=c.r[29].d[0]; c.r[21].d[0]=0; set32(c.r[19],1); c.budget-=4;
        pc=0x150438; continue;
    case 0x150488:
        c.budget-=2;
        if(!c.r[21].d[0]) { pc=0x1504e4; continue; }
        set32(c.r[4],detail::display); c.r[5].d[0]=0; set32(c.r[6],1); c.budget-=5;
        if(!detail::invoke(c,0x10e8f8,0x1504ac,depth)) return;
        pc=0x1504ac; continue;
    case 0x1504ac:
        set32(c.r[4],detail::display); c.budget-=4;
        if(!detail::invoke(c,0x10694c,0x1504bc,depth)) return;
        pc=0x1504bc; continue;
    case 0x1504bc:
        detail::packet_args(c); c.budget-=5;
        if(!detail::invoke(c,0x33fa78,0x1504d0,depth)) return;
        pc=0x1504d0; continue;
    case 0x1504d0:
        detail::zero_args(c); c.budget-=3;
        if(!detail::invoke(c,0x33dd00,0x1504dc,depth)) return;
        pc=0x1504dc; continue;
    case 0x1504dc:
        c.budget-=2;
        if(!detail::invoke(c,0x32d5b8,0x1504e4,depth)) return;
        pc=0x1504e4; continue;
    case 0x1504e4:
        c.r[16].d[0]=c.r[29].d[0]; c.r[21].d[0]=0; set32(c.r[19],4); c.budget-=4;
        pc=0x1504f4; continue;
    case 0x150544:
        c.budget-=2; set32(c.r[16],0xae0000);
        if(!c.r[21].d[0]) { pc=0x1505a8; continue; }
        set32(c.r[4],detail::display); c.r[5].d[0]=0; set32(c.r[6],3); set32(c.r[7],128); c.budget-=5;
        if(!detail::invoke(c,0x10e6b8,0x150568,depth)) return;
        pc=0x150568; continue;
    case 0x150568:
        set32(c.r[4],detail::display); c.r[5].d[0]=0; set32(c.r[6],1); c.budget-=4;
        if(!detail::invoke(c,0x10e8f8,0x150578,depth)) return;
        pc=0x150578; continue;
    case 0x150578:
        set32(c.r[4],detail::display); c.budget-=2;
        if(!detail::invoke(c,0x10694c,0x150580,depth)) return;
        pc=0x150580; continue;
    case 0x150580:
        detail::packet_args(c); c.budget-=5;
        if(!detail::invoke(c,0x33fa78,0x150594,depth)) return;
        pc=0x150594; continue;
    case 0x150594:
        detail::zero_args(c); c.budget-=3;
        if(!detail::invoke(c,0x33dd00,0x1505a0,depth)) return;
        pc=0x1505a0; continue;
    case 0x1505a0:
        c.budget-=2;
        if(!detail::invoke(c,0x32d5b8,0x1505a8,depth)) return;
        pc=0x1505a8; continue;
    case 0x1505a8:
        c.r[4].d[0]=c.r[23].d[0]; c.budget-=2;
        if(!detail::invoke(c,0x1003c0,0x1505b0,depth)) return;
        pc=0x1505b0; continue;
    case 0x1505b0:
        c.budget-=14; detail::restore(c,32896,32816,detail::saved_model_regs); return;
    default: bad_entry(c,pc); return;
    }
}

inline void collect_models(Cpu &c,unsigned pc,unsigned depth) {
    constexpr std::array<unsigned,4> saved{16,17,18,31};
    if(pc==0x1505e8) {
        detail::save(c,32,0,saved);
        c.r[18].d[0]=c.r[4].d[0]; c.r[16].d[0]=c.r[5].d[0];
        set32(c.r[5],c.r[5].w[0]*4); set32(c.r[4],16); c.budget-=10;
        if(!detail::invoke(c,0x100388,0x150610,depth)) return;
        pc=0x150610;
    }
    if(pc==0x150610) {
        c.r[17].d[0]=c.r[2].d[0]; c.r[13].d[0]=c.r[5].d[0]=0; c.budget-=6;
        pc=0x150628;
    }
    if(pc==0x150628) {
        while(c.r[13].sd[0]<c.r[16].sd[0]) {
            // The retail array gate belongs to its owner header. It is not a
            // per-element visibility test and must not be moved to projection.
            c.budget-=2;
            if(ld32(c.r[18].w[0]+596)) {
                st32(c.r[17].w[0]+4*c.r[13].w[0],c.r[18].w[0]+608*c.r[13].w[0]);
                set32(c.r[5],c.r[5].w[0]+1); c.budget-=6;
            }
            set32(c.r[13],c.r[13].w[0]+1); c.budget-=4;
            if(c.r[13].sd[0]<c.r[16].sd[0] && detail::pause(c,0x150628)) return;
        }
        c.r[4].d[0]=c.r[17].d[0]; c.budget-=2;
        if(!detail::invoke(c,0x14fe1c,0x150660,depth)) return;
        pc=0x150660;
    }
    if(pc==0x150660) {
        c.r[4].d[0]=c.r[17].d[0]; c.budget-=2;
        if(!detail::invoke(c,0x1003c0,0x150668,depth)) return;
        pc=0x150668;
    }
    if(pc==0x150668) { c.budget-=6; detail::restore(c,32,0,saved); return; }
    bad_entry(c,pc);
}

namespace detail {
inline std::uint32_t signed_half(unsigned address) {
    return static_cast<std::uint32_t>(static_cast<std::int16_t>(ld16(address)));
}
inline void init_field(unsigned record,unsigned kind) {
    st16(record+4,static_cast<std::uint16_t>(kind));
    st8(record+6,0); st8(record+7,0);
}
inline unsigned field_record(const Cpu &c) {
    return ld32(c.r[29].w[0]+16)+368*ld32(c.r[29].w[0]+44);
}
inline unsigned field_source(const Cpu &c) {
    return ld32(c.r[29].w[0]+28)+48*c.r[23].w[0];
}
inline void field_args(Cpu &c,unsigned record,unsigned image,unsigned source,
                       unsigned x,unsigned y,unsigned width,unsigned height) {
    set32(c.r[4],record); c.r[5].d[0]=0; set32(c.r[6],image);
    c.f[12]=fp::cvt_s_w(x); c.f[13]=fp::cvt_s_w(y); c.f[14]=0;
    c.f[15]=fp::cvt_s_w(width); c.f[16]=fp::cvt_s_w(height);
    c.f[17]=fp::cvt_s_w(signed_half(image+2));
    c.f[18]=fp::cvt_s_w(signed_half(image+4));
    c.f[19]=fp::cvt_s_w(signed_half(image+6));
    st32(c.r[29].w[0],fp::cvt_s_w(signed_half(image+8)));
    for(unsigned channel=0;channel<4;++channel) c.r[7+channel].d[0]=ld8(source+28+channel);
}
} // namespace detail

inline void init_field_record(Cpu &c,unsigned,unsigned) {
    detail::init_field(c.r[4].w[0],c.r[5].w[0]);
    c.budget-=4; c.pc=c.r[31].w[0];
}

// Expand the complete 55-kind field descriptor table before projection.
// Tiled kinds keep their row/column cursor in the same guest frame; the
// three-piece kind retains its three ordered resource calls and exact limits.
inline void author_fields(Cpu &c,unsigned pc,unsigned depth) {
    for(;;) {
        const auto sp=c.r[29].w[0];
        switch(pc) {
        case 0x159fc4: {
            detail::save(c,176,80,detail::saved_model_regs);
            const auto frame=c.r[29].w[0];
            st32(frame+160,c.f[20]);
            for(unsigned i=0;i<4;++i) st32(frame+16+4*i,c.r[4+i].w[0]);
            st32(frame+32,c.r[9].sd[0]<0 ? 9999 : c.r[9].w[0]);
            if(c.r[6].sd[0]<0) st32(frame+24,9999);
            st32(frame+44,0); set32(c.r[23],c.r[8].sd[0]<0 ? 0 : c.r[8].w[0]);
            c.budget-=36;
            pc=ld32(detail::field_source(c)) ? 0x15a058 : 0x15aa60;
            continue;
        }
        case 0x15a058: {
            const auto source=detail::field_source(c),record=detail::field_record(c);
            detail::init_field(record,ld32(sp+20)); c.budget-=18;
            const auto image_index=static_cast<std::int16_t>(ld16(source+8));
            if(image_index<0) { pc=0x15a9e0; continue; }
            const auto image=ld32(source)+20*static_cast<unsigned>(image_index);
            set32(c.r[22],image);
            const auto x=static_cast<std::uint32_t>(static_cast<std::int16_t>(ld16(source+4)+ld16(image+16)));
            const auto y=static_cast<std::uint32_t>(static_cast<std::int16_t>(ld16(source+6)+ld16(image+18)));
            st32(sp+36,x); st32(sp+40,y);
            const auto kind=static_cast<std::int16_t>(ld16(source+12)); c.budget-=26;
            switch(kind) {
            case 46: case 47: case 48: {
                const auto encoded_x=std::bit_cast<std::int32_t>(ld32(source+16));
                const auto encoded_y=std::bit_cast<std::int32_t>(ld32(source+20));
                const auto scale_x=encoded_x/100000 ? encoded_x/100000 : 1;
                const auto scale_y=encoded_y/100000 ? encoded_y/100000 : 1;
                st32(sp+56,scale_x); set32(c.r[30],scale_y);
                set32(c.r[19],encoded_x%100000); st32(sp+52,encoded_y%100000);
                st32(sp+60,detail::signed_half(image+10)*scale_x);
                st32(sp+64,detail::signed_half(image+12)*scale_y);
                st32(sp+48,0); c.budget-=39;
                pc=encoded_y%100000>0 ? 0x15a250 : 0x15a3fc; continue;
            }
            case 25: {
                const auto left=detail::signed_half(image+6)-detail::signed_half(image+2);
                const auto right=detail::signed_half(image+46)-detail::signed_half(image+42);
                set32(c.r[16],source); set32(c.r[17],left); set32(c.r[21],right);
                set32(c.r[20],ld32(source+16)-left-right); set32(c.r[18],record); set32(c.r[19],368);
                c.f[20]=fp::cvt_s_w(y);
                detail::field_args(c,record,image,source,x,y,left,ld32(source+20)); c.budget-=48;
                if(!detail::invoke(c,0x15b7f8,0x15a5dc,depth)) return;
                pc=0x15a5dc; continue;
            }
            case 0: case 30: case 31: case 32: case 37: case 43:
            case 3: case 5: case 7: case 10: case 50: case 54: break;
            default: pc=0x15a9e0; continue;
            }
            auto width=detail::signed_half(image+10),height=detail::signed_half(image+12);
            if(kind==5 || kind==54) { width=ld32(source+16); height=ld32(source+20); }
            if(kind==50) { width*=ld32(source+16); height*=ld32(source+20); }
            detail::field_args(c,record,image,source,x,y,width,height);
            if(kind==3) {
                const auto mode=ld32(source+16);
                c.f[17]=fp::cvt_s_w(detail::signed_half(image+(mode==1 ? 2 : 6)));
                c.f[18]=fp::cvt_s_w(detail::signed_half(image+(mode==1 || mode==2 ? 8 : 4)));
                c.f[19]=fp::cvt_s_w(detail::signed_half(image+(mode==1 ? 6 : 2)));
                st32(sp,fp::cvt_s_w(detail::signed_half(image+(mode==1 || mode==2 ? 4 : 8))));
            }
            if(kind==7) {
                c.f[1]=ld32(0xa77cd0);
                c.f[15]=fp::ee::mul(c.fcr31,c.f[15],fp::cvt_s_w(ld32(source+16)));
                c.f[15]=fp::ee::mul(c.fcr31,c.f[15],ld32(0x56e288));
                c.f[15]=fp::ee::div(c.fcr31,c.f[15],c.f[1]);
                c.f[16]=fp::ee::mul(c.fcr31,c.f[16],fp::cvt_s_w(ld32(source+20)));
                c.f[16]=fp::ee::mul(c.fcr31,c.f[16],ld32(0x56e28c));
                c.f[16]=fp::ee::div(c.fcr31,c.f[16],c.f[1]);
                c.f[1]=ld32(0xa77cd4);
                c.f[0]=fp::ee::mul(c.fcr31,fp::cvt_s_w(width),c.f[1]);
                c.facc=fp::ee::add(c.fcr31,c.f[12],c.f[0]);
                c.f[12]=fp::ee::msub(c.fcr31,c.facc,c.f[15],c.f[1]);
                c.f[0]=fp::ee::mul(c.fcr31,fp::cvt_s_w(height),c.f[1]);
                c.facc=fp::ee::add(c.fcr31,c.f[13],c.f[0]);
                c.f[13]=fp::ee::msub(c.fcr31,c.facc,c.f[16],c.f[1]);
            }
            unsigned continuation=0x15a9e0;
            if(kind==10) { set32(c.r[16],source); set32(c.r[17],record); continuation=0x15a198; }
            c.budget-=kind==7 ? 74 : kind==3 ? 53 : kind==50 ? 45 : 41;
            if(!detail::invoke(c,0x15b7f8,continuation,depth)) return;
            pc=continuation; continue;
        }
        case 0x15a198:
            c.f[0]=fp::cvt_s_w(ld32(c.r[16].w[0]+16)); st32(c.r[17].w[0]+360,c.f[0]);
            c.f[0]=fp::cvt_s_w(ld32(c.r[16].w[0]+20)); st32(c.r[17].w[0]+364,c.f[0]);
            c.budget-=7; pc=0x15a9e0; continue;
        case 0x15a250:
            c.r[21].d[0]=0; c.budget-=2;
            if(c.r[19].sd[0]<=0) { pc=0x15a3d8; continue; }
            st32(sp+68,ld32(sp+60)*8); st32(sp+72,ld32(sp+64)*8);
            set32(c.r[20],detail::field_source(c)); c.budget-=16;
            [[fallthrough]];
        case 0x15a298: {
            const auto remaining_x=c.r[19].w[0]-c.r[21].w[0];
            const auto remaining_y=ld32(sp+52)-ld32(sp+48);
            const auto width=static_cast<unsigned>(std::min(std::bit_cast<std::int32_t>(remaining_x),std::bit_cast<std::int32_t>(ld32(sp+68))));
            const auto height=static_cast<unsigned>(std::min(std::bit_cast<std::int32_t>(remaining_y),std::bit_cast<std::int32_t>(ld32(sp+72))));
            const auto record=detail::field_record(c),image=c.r[22].w[0];
            set32(c.r[18],record); detail::init_field(record,ld32(sp+20));
            detail::field_args(c,record,image,c.r[20].w[0],ld32(sp+36)+c.r[21].w[0],
                               ld32(sp+40)+ld32(sp+48),width,height);
            // Use EE division helpers for the same signed overflow/zero rules.
            mmi::div(c,0,width,ld32(sp+56)); const auto tile_u=c.lo.w[0];
            if(!ld32(sp+56)) { breakpoint(c,0x15a33c); return; }
            mmi::div(c,0,height,c.r[30].w[0]); const auto tile_v=c.lo.w[0];
            if(!c.r[30].w[0]) { breakpoint(c,0x15a36c); return; }
            c.f[19]=fp::cvt_s_w(detail::signed_half(image+2)+tile_u-1);
            st32(sp,fp::cvt_s_w(detail::signed_half(image+4)+tile_v-1)); c.budget-=68;
            if(!detail::invoke(c,0x15b7f8,0x15a398,depth)) return;
            pc=0x15a398; continue;
        }
        case 0x15a398: {
            st32(c.r[18].w[0],c.r[20].w[0]);
            const auto count=ld32(sp+44)+1; st32(sp+44,count); c.budget-=8;
            if(std::bit_cast<std::int32_t>(count)>std::bit_cast<std::int32_t>(ld32(sp+24))) {
                st32(ld32(sp+16)+368*(count-1),0); c.budget-=7; pc=0x15aa74; continue;
            }
            set32(c.r[21],c.r[21].w[0]+ld32(sp+60)*8); c.budget-=5;
            if(c.r[21].sd[0]<c.r[19].sd[0]) {
                if(detail::pause(c,0x15a298)) return;
                pc=0x15a298; continue;
            }
            [[fallthrough]];
        }
        case 0x15a3d8:
            st32(sp+48,ld32(sp+48)+ld32(sp+64)*8); c.budget-=9;
            if(std::bit_cast<std::int32_t>(ld32(sp+48))<std::bit_cast<std::int32_t>(ld32(sp+52))) {
                if(detail::pause(c,0x15a250)) return;
                pc=0x15a250; continue;
            }
            [[fallthrough]];
        case 0x15a3fc:
            st32(sp+44,ld32(sp+44)-1); c.budget-=4; pc=0x15a9e0; continue;
        case 0x15a5dc: {
            st32(c.r[18].w[0],c.r[16].w[0]); st32(sp+44,ld32(sp+44)+1);
            const auto record=detail::field_record(c); set32(c.r[18],record);
            detail::init_field(record,ld32(sp+20));
            set32(c.r[17],ld32(sp+36)+c.r[17].w[0]);
            detail::field_args(c,record,c.r[22].w[0]+20,c.r[16].w[0],c.r[17].w[0],
                               ld32(sp+40),c.r[20].w[0],ld32(c.r[16].w[0]+20)); c.budget-=45;
            if(!detail::invoke(c,0x15b7f8,0x15a680,depth)) return;
            pc=0x15a680; continue;
        }
        case 0x15a680: {
            st32(c.r[18].w[0],c.r[16].w[0]); st32(sp+44,ld32(sp+44)+1);
            const auto record=detail::field_record(c); set32(c.r[19],record);
            detail::init_field(record,ld32(sp+20)); set32(c.r[17],c.r[17].w[0]+c.r[20].w[0]);
            detail::field_args(c,record,c.r[22].w[0]+40,c.r[16].w[0],c.r[17].w[0],
                               ld32(sp+40),c.r[21].w[0],ld32(c.r[16].w[0]+20)); c.budget-=45;
            if(!detail::invoke(c,0x15b7f8,0x15a9e0,depth)) return;
            pc=0x15a9e0; continue;
        }
        case 0x15a9e0: {
            st32(detail::field_record(c),detail::field_source(c));
            const auto count=ld32(sp+44)+1; st32(sp+44,count);
            set32(c.r[23],c.r[23].w[0]+1); c.budget-=16;
            if(std::bit_cast<std::int32_t>(count)>std::bit_cast<std::int32_t>(ld32(sp+24))) {
                st32(ld32(sp+16)+368*(count-1),0); c.budget-=5; pc=0x15aa74; continue;
            }
            c.budget-=10;
            if(c.r[23].sd[0]<=std::bit_cast<std::int32_t>(ld32(sp+32)) && ld32(detail::field_source(c))) {
                if(detail::pause(c,0x15a058)) return;
                pc=0x15a058; continue;
            }
            pc=0x15aa60; continue;
        }
        case 0x15aa60:
            st32(detail::field_record(c),0); c.budget-=5; [[fallthrough]];
        case 0x15aa74:
            c.f[20]=ld32(sp+160); c.budget-=13;
            detail::restore(c,176,80,detail::saved_model_regs); return;
        default: bad_entry(c,pc); return;
        }
    }
}

// Native field geometry author: both STQ and fixed-UV layouts use the original
// texture-resource callback, with four positions/UVs authored here directly.
inline void field_quad(Cpu &c,unsigned pc,unsigned depth) {
    constexpr std::array<unsigned,6> saved{16,17,18,19,20,31};
    if(pc==0x15b7f8) {
        detail::save(c,80,0,saved);
        const auto sp=c.r[29].w[0];
        for(unsigned i=0;i<5;++i) st32(sp+48+4*i,c.f[20+i]);
        c.r[20].d[0]=c.r[5].d[0]; c.r[19].d[0]=c.r[6].d[0];
        c.f[21]=c.f[17]; c.f[22]=c.f[18]; c.f[23]=c.f[19]; c.f[24]=ld32(sp+80);
        const auto record=c.r[4].w[0];
        const auto kind=static_cast<std::int16_t>(ld16(record+4));
        c.budget-=26;
        if(kind!=1 && kind!=2) { c.budget-=5; pc=0x15bad4; }
        else {
            const auto base=record+16; set32(c.r[16],base);
            const auto right=fp::ee::add(c.fcr31,c.f[12],c.f[15]);
            const auto bottom=fp::ee::add(c.fcr31,c.f[13],c.f[16]);
            c.f[15]=right; c.f[16]=bottom;
            for(unsigned i=0;i<4;++i) st32(base+4*i,128);
            c.f[20]=ld32(0xa77ce4);
            const std::array<unsigned,4> xs{c.f[12],right,kind==1 ? right : c.f[12],kind==1 ? c.f[12] : right};
            const std::array<unsigned,4> ys{c.f[13],c.f[13],bottom,bottom};
            for(unsigned i=0;i<4;++i) {
                const auto vertex=base+(kind==1 ? 176 : 80)+16*i;
                st32(vertex,xs[i]); st32(vertex+4,ys[i]); st32(vertex+8,c.f[14]); st32(vertex+12,c.f[20]);
            }
            set32(c.r[18],320); set32(c.r[17],0xadeae0);
            set32(c.r[4],0xadeae0+320*detail::signed_half(c.r[19].w[0]));
            c.budget-=kind==1 ? 33 : 36;
            const auto continuation=kind==1 ? 0x15b8f8u : 0x15ba48u;
            if(!detail::invoke(c,0x10cb58,continuation,depth)) return;
            pc=continuation;
        }
    }
    if(pc==0x15b8f8 || pc==0x15ba48) {
        const auto base=c.r[16].w[0],image=c.r[19].w[0];
        if(pc==0x15b8f8) {
            const auto texture=0xadeaf0+320*detail::signed_half(image);
            const auto max_u=fp::cvt_s_w((1u<<(ld16(texture+2)&31u))-1);
            const auto max_v=fp::cvt_s_w((1u<<(ld16(texture+4)&31u))-1);
            const auto left=fp::ee::div(c.fcr31,c.f[21],max_u),right=fp::ee::div(c.fcr31,c.f[23],max_u);
            const auto top=fp::ee::div(c.fcr31,c.f[22],max_v),bottom=fp::ee::div(c.fcr31,c.f[24],max_v);
            const std::array<unsigned,4> us{left,right,right,left},vs{top,top,bottom,bottom};
            for(unsigned i=0;i<4;++i) {
                st32(base+16+16*i,us[i]); st32(base+20+16*i,vs[i]);
                st32(base+24+16*i,c.f[20]); st32(base+28+16*i,0);
            }
            st8(base+336,4); st16(base+340,ld16(image)); st8(base+337,ld8(image+14)); st8(base+338,c.r[20].w[0]);
            c.budget-=51;
        } else {
            const auto left=fp::cvt_w_s(c.f[21])<<4,right=(fp::cvt_w_s(c.f[23])<<4)+16;
            const auto top=fp::cvt_w_s(c.f[22])<<4,bottom=(fp::cvt_w_s(c.f[24])<<4)+16;
            const std::array<unsigned,4> us{left,right,left,right},vs{top,top,bottom,bottom};
            for(unsigned i=0;i<4;++i) {
                st32(base+16+16*i,us[i]); st32(base+20+16*i,vs[i]);
                st32(base+24+16*i,0); st32(base+28+16*i,0);
            }
            st16(base+144,ld16(image)); st8(base+146,ld8(image+14)); st8(base+147,c.r[20].w[0]); c.budget-=35;
        }
        pc=0x15bad4;
    }
    if(pc==0x15bad4) {
        for(unsigned i=0;i<5;++i) c.f[20+i]=ld32(c.r[29].w[0]+48+4*i);
        c.budget-=13; detail::restore(c,80,0,saved); return;
    }
    bad_entry(c,pc);
}

struct FieldList { unsigned entry,loop,resume,finish,callback; };
inline constexpr FieldList decor{0x15aaa8,0x15aacc,0x15aad4,0x15aae4,0x15aaf8};
inline constexpr FieldList backdrop{0x15b640,0x15b664,0x15b66c,0x15b67c,0x15b690};
inline constexpr FieldList floor{0x15b730,0x15b754,0x15b75c,0x15b76c,0x15b780};

inline void field_list(Cpu &c,unsigned pc,unsigned depth,FieldList list) {
    constexpr std::array<unsigned,3> saved{16,17,31};
    if(pc==list.entry) {
        detail::save(c,32,0,saved);
        c.r[17].d[0]=c.r[4].d[0]; c.r[16].d[0]=c.r[5].d[0]; c.budget-=8;
        pc=ld32(c.r[16].w[0]) ? list.loop : list.finish;
        if(pc==list.loop) c.budget-=1;
    }
    if(pc==list.resume) {
        set32(c.r[16],c.r[16].w[0]+368); c.budget-=4;
        pc=ld32(c.r[16].w[0]) ? list.loop : list.finish;
        if(pc==list.loop && detail::pause(c,list.loop)) return;
    }
    if(pc==list.loop) {
        for(;;) {
            c.r[4].d[0]=c.r[17].d[0]; c.r[5].d[0]=c.r[16].d[0]; c.budget-=2;
            if(!detail::invoke(c,list.callback,list.resume,depth)) return;
            set32(c.r[16],c.r[16].w[0]+368); c.budget-=4;
            if(!ld32(c.r[16].w[0])) break;
            if(detail::pause(c,list.loop)) return;
        }
        pc=list.finish;
    }
    if(pc==list.finish) { c.budget-=5; detail::restore(c,32,0,saved); return; }
    bad_entry(c,pc);
}
} // namespace ps2::at1_scene_lists
