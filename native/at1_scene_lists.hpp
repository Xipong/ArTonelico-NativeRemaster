#pragma once

#include "at1_scene_visibility.hpp"
#include "at1_field_camera.hpp"
#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include "at1_camera_projection.hpp"
#include "at1_widescreen.hpp"
#include "at1_battle_pointer.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/generated.hpp"
#include "ps2/scratch_revision.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <map>
#include <stdexcept>

// Native owners of the retail scene collections. The guest frame is the
// continuation record: a yielding game callback can unwind the host stack and
// re-enter the same native owner without losing its ordinal or material cache.
// Object callbacks still have their original arguments, return PCs and order.
// The generated EE list/projection bodies are not an execution fallback.
namespace ps2::at1_scene_lists {

// Actor sprite/strip projector (retail 0x128f2c). The inputs are local
// homogeneous vertices and the source camera in VF20..VF23. The output is
// the original projected scratch contract consumed by the raster author.
// A completed source projection also supplies battle hit geometry.
enum class ActorProjectionEntry { begin, vertex, finish_y };

inline void project_actor(Cpu &c,ActorProjectionEntry entry) {
    auto &r=c.r;
    auto &vf=c.vu0;
    const auto returned=[&](int clocks) {
        c.budget-=clocks;
        c.pc=r[31].w[0];
    };
    const auto reject=[&] {
        set32(r[2],UINT32_MAX);
        returned(2);
    };
    bool project=true;
    if(entry==ActorProjectionEntry::begin) {
        r[7].d[0]=r[8].d[0]=r[9].d[0]=r[10].d[0]=r[12].d[0]=0;
        c.budget-=6;
        project=r[6].sd[0]>0;
        if(project) {set32(r[11],1);--c.budget;}
    }
    bool finish_y=entry==ActorProjectionEntry::finish_y;
    while(project) {
        if(!finish_y) {
            const auto offset=r[12].w[0]<<4;
            const auto dst=r[4].w[0]+offset, src=r[5].w[0]+offset;
            set32(r[14],dst);set32(r[15],src);
            ld128(src&~15u,vf.vf[4]);
            vu::mulabc4<0>(vf,15,20,vf.vf[4].w[0]);
            vu::maddabc4<0>(vf,15,21,vf.vf[4].w[1]);
            vu::maddabc4<0>(vf,15,22,vf.vf[4].w[2]);
            vu::maddbc4<0>(vf,15,5,23,vf.vf[4].w[3]);
            vu::div(vf,vf.vf[0].w[3],vf.vf[5].w[3]);
            vu::mulbc4<1>(vf,14,5,5,vf.q);
            vu::ftoi4(vf,15,6,5,4);
            vu::ftoi4(vf,3,6,5,0);
            st128(dst&~15u,vf.vf[6]);

            // Keep the real EE reads: the source ABI checks the scratch
            // address as supplied, including unaligned and watched callers.
            set32(r[15],ld32(dst+12));
            c.budget-=19;
            if(r[15].sd[0]<0) return reject();
            set32(r[15],ld32(dst));
            r[13].d[0]=65535;
            c.budget-=3;
            if(r[15].sd[0]<0) return reject();
            r[15].d[0]=r[15].sd[0]>65535;
            c.budget-=3;
            if(r[15].d[0]) return reject();
            set32(r[15],ld32(dst+4));
            const bool negative_y=r[15].sd[0]<0;
            r[15].d[0]=r[15].sd[0]>65535;
            c.budget-=3;
            if(negative_y) return reject();
            set32(r[14],offset);
            c.budget-=2;
            if(r[15].d[0]) return reject();

            set32(r[14],dst);
            set32(r[15],std::uint32_t((std::int32_t(ld32(dst))>>4)-1728));
            set32(r[14],std::uint32_t((std::int32_t(ld32(dst+4))>>4)-1824));
            r[13].d[0]=r[15].sd[0]<0;
            if(!r[13].d[0]) r[10].d[0]=r[11].d[0];
            r[15].d[0]=r[15].sd[0]<640;
            if(r[15].d[0]) r[8].d[0]=r[11].d[0];
            r[15].d[0]=r[14].sd[0]<0;
            c.budget-=12;
        }
        finish_y=false;
        if(!r[15].d[0]) r[7].d[0]=r[11].d[0];
        r[14].d[0]=r[14].sd[0]<448;
        set32(r[12],r[12].w[0]+1u);
        r[15].d[0]=r[12].sd[0]<r[6].sd[0];
        c.budget-=6;
        if(r[14].d[0]) r[9].d[0]=r[11].d[0];
        if(!r[15].d[0]) break;
        if(c.budget<0 && preempt(c)) {
            c.pc=0x00128F48u|kUnwind;
            return;
        }
    }
    set32(r[2],UINT32_MAX);
    // These classic flags are caller-visible ABI. The authenticated
    // widescreen caller uses the shared camera for horizontal admission.
    for(const unsigned flag:{10u,8u,7u}) {
        c.budget-=2;
        if(!r[flag].d[0]) return returned(2);
    }
    c.budget-=2;
    if(r[9].d[0]) {
        r[2].d[0]=0;
        at1_battle_pointer::observe_body_projection(c);
    } else --c.budget;
    returned(2);
}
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
inline void transform_preloaded(Cpu &c) {
    field_camera::project_column<16,5,true>(c.vu0,c.vu0.vf[4]);
}
inline void transform(Cpu &c,unsigned source) {
    ld128(source&~15u,c.vu0.vf[4]);
    transform_preloaded(c);
}

inline std::shared_ptr<const scene_source::WorldGeometry> floor_geometry(unsigned record) {
    if(!field_camera::span(record,352))return {};
    return at1_geometry::world_resources.get(record+16,321,
        [=]{return std::span<const std::uint8_t>{PS2_RAM+record+16,321};},
        [](scene_source::WorldGeometry &geometry,std::span<const std::uint8_t> bytes) {
            const auto read=[&]<class T>(unsigned offset) {
                T value;std::memcpy(&value,bytes.data()+offset,sizeof value);return value;
            };
            geometry.count=bytes[320];geometry.topology=scene_source::WorldTopology::fan;
            if(geometry.count<3 || geometry.count>10)return false;
            for(unsigned i=0;i<geometry.count;++i) {
                auto &vertex=geometry.vertices[i];
                vertex.local=read.template operator()<scene_source::Vector>(160+16*i);
                const auto stq=read.template operator()<scene_source::Vector>(16*i);
                vertex.uv={stq[0],stq[1]};
                vertex.q=stq[2];vertex.uv_w=stq[3];
                vertex.rgba=0x80808080u;
            }
            return true;
        },(0x46ull<<56)|(record+16));
}
// The guest continuation frame stores source pose values rather than a host
// pointer, so a state save during a material callback resumes the same draw.
inline void begin_floor_draw(const Cpu &c,unsigned record,unsigned context) {
    const auto &pose=field_camera::floor_pose;
    const auto *camera=field_camera::resolve(context);
    if(!camera && pose.context)camera=field_camera::resolve(pose.context);
    if(!camera || !pose.context)throw std::runtime_error("Floor source camera is not published");
    if(!floor_geometry(record))throw std::runtime_error("Invalid native floor resource");
    const auto sp=c.r[29].w[0];
    for(unsigned i=0;i<16;++i) {
        std::uint32_t value;std::memcpy(&value,reinterpret_cast<const std::uint8_t *>(pose.model.data())+4*i,4);
        st32(sp+4*i,value);
    }
    for(unsigned i=0;i<sizeof(*camera)/4;++i) {
        std::uint32_t value;std::memcpy(&value,reinterpret_cast<const std::uint8_t *>(camera)+4*i,4);
        st32(sp+64+4*i,value);
    }
    // Snapshot the original clip arguments before material callbacks can
    // yield. The guest continuation owns the values, never RAM pointers.
    const auto count=ld32(sp+836),origins=ld32(sp+832),normals=c.r[30].w[0];
    if (count>scene_source::floor_clip_capacity ||
        (count && (!field_camera::span(origins,count*16) || !field_camera::span(normals,count*16))))
        throw std::runtime_error("Invalid authored floor clipping planes");
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> points{},directions{};
    for (unsigned i=0;i<count;++i) {
        std::memcpy(points[i].data(),PS2_RAM+origins+i*16,16);
        std::memcpy(directions[i].data(),PS2_RAM+normals+i*16,16);
        if (!scene_source::finite(points[i]) || !scene_source::finite(directions[i]))
            throw std::runtime_error("Invalid authored floor clipping plane");
    }
    // Widen only the structurally authenticated camera side-plane pair.
    // Preserve all other authored planes, including the depth plane.
    const auto scale=::at1::camera::active_x_scale();
    const auto xyz=[](const auto &v) {return std::array<double,3>{v[0],v[1],v[2]};};
    const auto dot=[](const auto &a,const auto &b) {
        return double(a[0])*b[0]+double(a[1])*b[1]+double(a[2])*b[2];
    };
    const auto unit=[&](const auto &v) {const auto n=dot(v,v);return n>.99 && n<1.01;};
    if (count==4 && scale<1.f && c.r[31].d[0]==0x15b7d4u &&
        origins==context+1024 && normals==context+1088 && points[0]==points[1] &&
        unit(directions[0]) && unit(directions[1]) &&
        dot(directions[0],directions[1])>-.84 && dot(directions[0],directions[1])<-.80) {
        const auto left=xyz(directions[0]),right=xyz(directions[1]);
        const auto a=at1_widescreen::scene_cull::widened_normal(left,right,scale);
        const auto b=at1_widescreen::scene_cull::widened_normal(right,left,scale);
        for (unsigned j=0;j<3;++j) {directions[0][j]=float(a[j]);directions[1][j]=float(b[j]);}
        if (points[0]==points[3] && unit(directions[2]) && unit(directions[3]) &&
            std::abs(dot(directions[3],directions[2])-224./std::hypot(1024.,224.))<.005) {
            const auto bottom=at1_widescreen::scene_cull::widened_bottom_normal(xyz(directions[3]),xyz(directions[2]));
            for (unsigned j=0;j<3;++j) directions[3][j]=float(bottom[j]);
        }
    }
    st32(sp+304,count);
    for (unsigned i=0;i<count;++i) {
        auto plane=directions[i];plane[3]=float(-dot(plane,points[i]));
        for (unsigned j=0;j<4;++j) st32(sp+320+i*16+j*4,std::bit_cast<std::uint32_t>(plane[j]));
    }
}
inline scene_source::WorldDraw floor_draw(const Cpu &c,unsigned record) {
    scene_source::WorldDraw draw;
    draw.geometry=floor_geometry(record);
    draw.resource=(0x46ull<<56)|(record+16);draw.instance=(0x46ull<<56)|record;
    draw.lifetime=at1_geometry::world_resources.lifetime(record+16);
    draw.source.version=scene_source::qmap_version;draw.source.kind=scene_source::qmap_quad;
    std::memcpy(&draw.source.camera,PS2_RAM+c.r[29].w[0]+64,sizeof draw.source.camera);
    std::memcpy(draw.model.data(),PS2_RAM+c.r[29].w[0],sizeof draw.model);
    draw.frame=draw.source.camera.sample;draw.source.anchor={0,0,0,1};
    draw.space=scene_source::WorldSpace::world;draw.tint=0;
    draw.floor_plane_count=ld32(c.r[29].w[0]+304);
    if (draw.floor_plane_count>draw.floor_planes.size()) throw std::runtime_error("Invalid saved floor clipping planes");
    std::memcpy(draw.floor_planes.data(),PS2_RAM+c.r[29].w[0]+320,draw.floor_plane_count*16);
    for(unsigned i=0;i<4;++i)draw.tint|=(ld32(record+4*i)&255u)<<(8*i);
    return draw;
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

    const auto x_scale=::at1::camera::active_x_scale();
    // The open, authenticated source frame enables the override. Its shape
    // comes from the configured chart; identity keeps the original tests.
    const bool use_apron=x_scale!=::at1::camera::classic_x_scale &&
                         at1_widescreen::session().native_ui_active();
    const auto sp=c.r[29].w[0],object=c.r[17].w[0];
    while(c.r[13].w[0]<8) {
        const auto vertex=sp+16*c.r[13].w[0];
        detail::transform(c,object+144+16*c.r[13].w[0]);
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
        const bool classic_inside=(c.vu0.status&192u)==0;
        const bool wide_inside=use_apron && at1_scene_visibility::overlaps_apron(x,x,y,y,x_scale);
        const bool front=!use_apron || fp::key(c.vu0.vf[5].w[3])>0;
        c.budget-=32;
        if(front && (use_apron ? wide_inside : classic_inside)) {
            c.budget-=3;
            if(!custom) {
                // The retail centre can keep its early acceptance. A corner
                // admitted only by widening must still pass the old far test.
                if(classic_inside || fp::key(fp::cvt_s_w(c.vu0.vf[6].w[3]))<=
                                     fp::key(ld32(0xc26870+456))) {
                    c.budget-=2; finish(false); return;
                }
            } else {
                c.f[1]=fp::cvt_s_w(c.vu0.vf[6].w[3]);
                c.f[0]=ld32(custom+36);
                fpu_compare(c,fp::key(c.f[1])<=fp::key(c.f[0]));
                c.budget-=8;
                if(c.fcr31&kFpuCondition) { finish(false); return; }
                c.budget-=1;
            }
        }
        c.f[1]=fp::cvt_s_w(c.vu0.vf[6].w[3]);
        c.f[0]=ld32(custom ? custom+36 : 0xc26870+456);
        fpu_compare(c,fp::key(c.f[0])<fp::key(c.f[1]));
        c.budget-=custom ? 10 : 9;
        if(c.fcr31&kFpuCondition) set32(c.r[18],c.r[18].w[0]+1);
        c.budget-=5;
        if(!front || c.vu0.vf[6].sw[3]<0) {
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
    if(use_apron) visible=at1_scene_visibility::overlaps_apron(lo.sw[0],hi.sw[0],lo.sw[1],hi.sw[1],x_scale);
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

namespace detail {
// Sort-list workspace is guest-visible across callbacks. Batch only the
// prefix that cannot reach a preemption callback. The watched/slow path and
// the first over-budget iteration retain the individual writes.
inline bool init_depth_buckets(Cpu &c) {
    constexpr unsigned linked=4095;
    const auto base=c.r[29].w[0];
    while(c.r[13].w[0]<linked) {
        const auto index=c.r[13].w[0];
        if(!g_watch_on && !(base&3u) && base<=kRamSize-32768 && c.budget>=16) {
            const auto end=index+std::min(linked-index,unsigned(c.budget)/8);
            const auto first=base+8*index;
            scene_registry_revision::written_ram(first,8*(end-index));
            auto *dst=g_ram+first;
            for(auto i=index;i<end;++i,dst+=8)
                store(dst,std::uint64_t(base+8*(i+1)));
            set32(c.r[13],end);
            c.budget-=8*int(end-index);
            continue;
        }
        const auto bucket=base+8*index;
        st32(bucket,bucket+8); st32(bucket+4,0);
        set32(c.r[13],index+1); c.budget-=8;
        if(c.r[13].w[0]<linked && pause(c,0x150110)) return false;
    }
    st32(base+32760,0); st32(base+32764,0); c.budget-=5;
    return true;
}
} // namespace detail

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
        if(!detail::init_depth_buckets(c)) return;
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
        detail::transform(c,object+144);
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

inline std::shared_ptr<const scene_source::WorldGeometry> fixed_field_geometry(unsigned);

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
            (void)detail::floor_geometry(base);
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
            (void)fixed_field_geometry(base);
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
namespace detail {
inline unsigned field_texture(Cpu &c,unsigned slot) {
    mmi::mult(c,0,slot,320);return 0xadeae0u+c.lo.w[0];
}
} // namespace detail

// The sole retail caller is now the resident floor owner. Retain its
// dispatch address as an invalid continuation, not a second clip pipeline.
inline void clip_field_plane(Cpu &c,unsigned pc,unsigned) { bad_entry(c,pc); }

// Both original field mesh formats are resources. STQ polygons share the
// floor resource; fixed-UV strips use their authored signed 10.4 UV words.
inline std::shared_ptr<const scene_source::WorldGeometry> fixed_field_geometry(unsigned record) {
    if(!field_camera::span(record,148))return {};
    return at1_geometry::world_resources.get(record+16,128,
        [=]{return std::span<const std::uint8_t>(PS2_RAM+record+16,128);},
        [](scene_source::WorldGeometry &mesh,std::span<const std::uint8_t> bytes) {
            mesh.count=4;mesh.topology=scene_source::WorldTopology::strip;
            for(unsigned i=0;i<4;++i) {
                auto &vertex=mesh.vertices[i];
                std::memcpy(vertex.local.data(),bytes.data()+64+16*i,16);
                for(unsigned axis=0;axis<2;++axis) {
                    std::int32_t uv;std::memcpy(&uv,bytes.data()+16*i+4*axis,4);
                    vertex.uv[axis]=float(uv)/16.f;
                }
                vertex.rgba=0x80808080u;
            }
            return true;
        },(0x46ull<<56)|(record+16));
}

struct FieldDirect {
    unsigned entry,clut,texture,untextured,palette,flush,finish,restore;
    unsigned frame,data_reg,display_reg,tag;
    bool fixed,background;
};
inline constexpr FieldDirect decor_fan{0x157394,0x157420,0x157450,0x157460,0x1574ac,0x1574f8,0x1575fc,0x1575fc,224,18,16,0x9929c0,false,false};
inline constexpr FieldDirect backdrop_fan{0x157614,0x15776c,0x15779c,0x1577ac,0x1577f8,0x157844,0x157948,0x15794c,224,16,17,0x9929e0,false,true};
inline constexpr FieldDirect decor_strip{0x155eb8,0x155f40,0x155f70,0x155f80,0x155fcc,0x155fec,0x156108,0x156108,128,17,16,0x9928b0,true,false};
inline constexpr FieldDirect backdrop_strip{0x15611c,0x156264,0x156294,0x1562a4,0x1562f0,0x156310,0x15642c,0x156430,128,17,16,0x9928d0,true,true};

inline void render_field_direct(Cpu &c,unsigned pc,unsigned depth,FieldDirect flow) {
    auto &r=c.r;
    const auto saved=flow.frame==224 ? 192u : 96u;
    const auto handle_at=flow.fixed ? 144u : 340u;
    const auto context_at=flow.fixed ? 147u : 338u;
    const auto palette_at=flow.fixed ? 146u : 337u;
    const auto table=[&] {
        r[5].sd[0]=std::int16_t(ld16(r[flow.data_reg].w[0]+handle_at));
        return detail::field_texture(c,r[5].w[0]);
    };
    if(pc==flow.entry) {
        set32(r[29],r[29].w[0]-flow.frame);
        const auto sp=r[29].w[0];
        st64(sp+saved,r[16].d[0]);st64(sp+saved+8,r[17].d[0]);
        if(flow.frame==224)st64(sp+saved+16,r[18].d[0]);
        st64(sp+saved+(flow.frame==224 ? 24 : 16),r[31].d[0]);
        st32(sp,r[4].w[0]);
        const auto panorama=flow.entry==0x157394 && field_camera::span(sp,656) &&
            ld64(sp+216)==0x15ab60u && ld64(sp+608)==0x15aad4u &&
            ld64(sp+624)==0 && ld64(sp+640)==0x1ddaacu;
        const auto stage=panorama ? ld32(sp+632) : 0u;
        st32(sp+4,panorama && field_camera::span(stage,528) && r[5].w[0]==stage+176 && ld16(stage+164)==1);
        r[flow.data_reg].d[0]=r[5].d[0];
        set32(r[flow.display_reg],ld32(r[4].w[0]));
        const auto record=r[flow.data_reg].w[0];
        if(!(flow.fixed ? fixed_field_geometry(record) : detail::floor_geometry(record)))
            throw std::runtime_error("Invalid authored environment mesh");
        c.budget-=10;goto material;
    }
    if(pc==flow.clut)goto texture;
    if(pc==flow.texture || pc==flow.untextured)goto palette;
    if(pc==flow.palette)goto flush;
    if(pc==flow.flush)goto submit;
    if(pc==flow.finish)goto finish;
    if(pc==flow.restore)goto restore;
    bad_entry(c,pc);return;
material:
    if(ld16(table()+16)>=2) {
        r[4].d[0]=r[flow.display_reg].d[0];
        r[5].sd[0]=std::int8_t(ld8(r[flow.data_reg].w[0]+palette_at));
        if(!detail::invoke(c,0x10e194,flow.clut,depth))return;
    }
texture: {
        const auto resource=table();
        if(std::int32_t(ld32(resource))>=0) {
            r[4].d[0]=ld16(resource);r[5].d[0]=ld16(resource+26);
            if(!detail::invoke(c,0x10d954,flow.texture,depth))return;
        } else {
            r[4].d[0]=r[flow.display_reg].d[0];
            if(!detail::invoke(c,0x10cbd4,flow.untextured,depth))return;
        }
    }
palette: {
        const auto resource=table();
        if(ld16(resource+16) && (std::int32_t(ld32(resource+4))<0 || ld16(resource+304)!=ld16(resource+306))) {
            r[4].d[0]=r[flow.display_reg].d[0];
            if(!detail::invoke(c,0x10cd80,flow.palette,depth))return;
        }
    }
flush: {
        const auto display=r[flow.display_reg].w[0];
        if(ld32(display)!=ld32(display+4)) {
            r[4].d[0]=r[flow.display_reg].d[0];
            if(!detail::invoke(c,0x10694c,flow.flush,depth))return;
        }
    }
submit: {
        const auto sp=r[29].w[0],record=r[flow.data_reg].w[0],context=ld32(sp);
        const auto *camera=field_camera::resolve(context);
        if(!camera)throw std::runtime_error("Environment source camera is not published");
        scene_source::WorldDraw draw;
        draw.geometry=flow.fixed ? fixed_field_geometry(record) : detail::floor_geometry(record);
        draw.resource=(0x46ull<<56)|(record+16);
        draw.instance=(0x46ull<<56)|(std::uint64_t(context&0x1ffffffu)<<25)|record;
        draw.lifetime=at1_geometry::world_resources.lifetime(record+16);
        draw.frame=camera->sample;draw.source.version=scene_source::qmap_version;
        draw.extend_left=ld32(sp+4)!=0;
        draw.source.kind=scene_source::qmap_quad;draw.source.camera=*camera;
        if(ld32(context+1156)) {
            draw.space=scene_source::WorldSpace::billboard;
            std::memcpy(draw.source.anchor.data(),PS2_RAM+context+64,16);
            std::memcpy(draw.source.billboard.data(),PS2_RAM+context+336,48);
        } else {
            draw.space=scene_source::WorldSpace::world;draw.source.anchor={0,0,0,1};
            std::memcpy(draw.model.data(),PS2_RAM+context+16,64);
        }
        draw.tint=0;
        for(unsigned i=0;i<4;++i)draw.tint|=(ld32(record+4*i)&255u)<<(8*i);
        const auto ctx=ld8(record+context_at);
        if(ctx>1)throw std::runtime_error("Invalid environment material context");
        const auto texture=table();
        if(std::int16_t(ld16(record+handle_at))<0 || !field_camera::span(texture,320))
            throw std::runtime_error("Invalid environment texture descriptor");
        draw.tex0=ld64(texture+32);
        draw.image_source=at1_texture_manager::image_source(static_cast<unsigned>(texture));
        draw.palette_source=at1_texture_manager::palette_source(texture,*draw.tex0);
        draw.prim=unsigned((ld64(flow.tag+16*ctx)>>47)&0x7ff);
        const auto consumer=at1_geometry::world_submit.load(std::memory_order_acquire);
        if(!consumer || !consumer(c,r[flow.display_reg].w[0],draw))
            throw std::runtime_error("Environment native scene submission failed");
        if(flow.fixed) {
            scene_source::MaterialTail tail;
            tail.mask=scene_source::material_prim|scene_source::material_rgbaq|scene_source::material_uv;
            tail.prim=draw.prim;
            tail.rgbaq=std::uint64_t(draw.tint)|(std::uint64_t(0x3f800000u)<<32);
            tail.uv=std::uint64_t(ld32(record+64)&0x3fffu)|
                    (std::uint64_t(ld32(record+68)&0x3fffu)<<16);
            const auto retire=at1_geometry::world_material.load(std::memory_order_acquire);
            if(!retire || !retire(c,r[flow.display_reg].w[0],tail))
                throw std::runtime_error("Environment material retirement failed");
        }
    }
finish:
    r[16].d[0]=ld64(r[29].w[0]+saved);
restore:
    const auto sp=r[29].w[0];r[17].d[0]=ld64(sp+saved+8);
    if(flow.frame==224)r[18].d[0]=ld64(sp+saved+16);
    r[31].d[0]=ld64(sp+saved+(flow.frame==224 ? 24 : 16));
    c.budget-=6;set32(r[29],sp+flow.frame);c.pc=r[31].w[0];
}

// Persistent floor source owner. The native renderer projects and clips the
// shared local polygon; this path keeps only source material/CLUT callbacks
// and their exact continuation ABI. It never writes projected vertices or
// constructs a draw packet.
inline void render_field_polygon(Cpu &c,unsigned pc,unsigned depth) {
    for(;;) switch(pc) {
    case 0x157960:
        set32(c.r[29],c.r[29].w[0]-928);
        for(unsigned i=0;i<7;++i)st64(c.r[29].w[0]+848+8*i,c.r[16+i].d[0]);
        c.budget-=8;pc=0x157980;continue;
    case 0x157980:
        st64(c.r[29].w[0]+904,c.r[23].d[0]);st64(c.r[29].w[0]+912,c.r[30].d[0]);st64(c.r[29].w[0]+920,c.r[31].d[0]);
        c.r[22].d[0]=c.r[5].d[0];st32(c.r[29].w[0]+832,c.r[6].w[0]);
        c.r[30].d[0]=c.r[7].d[0];st32(c.r[29].w[0]+836,c.r[8].w[0]);
        c.budget-=7;pc=0x15799c;continue;
    case 0x15799c: {
        set32(c.r[21],ld32(c.r[4].w[0]));
        c.r[20].sd[0]=static_cast<std::int8_t>(ld8(c.r[22].w[0]+336));
        c.budget-=3;
        if(c.r[20].sd[0]<3) {pc=0x157cf8;continue;}
        detail::begin_floor_draw(c,c.r[22].w[0],c.r[4].w[0]);
        pc=0x157afc;continue;
    }
    case 0x157afc: {
        const auto slot=static_cast<std::int16_t>(ld16(c.r[22].w[0]+340));
        const auto texture=detail::field_texture(c,slot);c.r[5].sd[0]=slot;c.budget-=10;
        if(ld16(texture+16)<2) {pc=0x157b34;continue;}
        c.r[5].sd[0]=static_cast<std::int8_t>(ld8(c.r[22].w[0]+337));c.r[4].d[0]=c.r[21].d[0];c.budget-=3;
        if(!detail::invoke(c,0x10e194,0x157b30,depth)) return;
        pc=0x157b30;continue;
    }
    case 0x157b30:
        c.r[5].sd[0]=static_cast<std::int16_t>(ld16(c.r[22].w[0]+340));c.budget-=1;pc=0x157b34;continue;
    case 0x157b34: {
        const auto texture=detail::field_texture(c,c.r[5].w[0]);c.r[4].d[0]=c.r[21].d[0];c.budget-=8;
        if(std::int32_t(ld32(texture))<0) {pc=0x157b68;continue;}
        set32(c.r[4],ld16(texture));set32(c.r[5],ld16(texture+26));c.budget-=3;
        if(!detail::invoke(c,0x10d954,0x157b60,depth)) return;
        pc=0x157b60;continue;
    }
    case 0x157b60: c.r[4].d[0]=c.r[21].d[0];c.budget-=2;pc=0x157b74;continue;
    case 0x157b68:
        c.budget-=2;if(!detail::invoke(c,0x10cbd4,0x157b70,depth)) return;pc=0x157b70;continue;
    case 0x157b70: c.r[4].d[0]=c.r[21].d[0];c.budget-=1;pc=0x157b74;continue;
    case 0x157b74: {
        c.r[5].sd[0]=static_cast<std::int16_t>(ld16(c.r[22].w[0]+340));
        const auto texture=detail::field_texture(c,c.r[5].w[0]);set32(c.r[13],texture);
        c.r[15].d[0]=c.r[20].d[0]|32768u;c.budget-=9;
        if(!ld16(texture+16)) {pc=0x157bc0;continue;}
        c.budget-=3;if(std::int32_t(ld32(texture+4))<0) {pc=0x157bb4;continue;}
        c.budget-=4;if(ld16(texture+304)==ld16(texture+306)) {pc=0x157bc0;continue;}
        pc=0x157bb4;continue;
    }
    case 0x157bb4:
        c.budget-=2;if(!detail::invoke(c,0x10cd80,0x157bbc,depth)) return;pc=0x157bbc;continue;
    case 0x157bbc: c.r[15].d[0]=c.r[20].d[0]|32768u;c.budget-=1;pc=0x157bc0;continue;
    case 0x157bc0:
        // Only flush actual pending resource/setup writes. Once these are
        // unchanged the following source frames enqueue a resource reference
        // and pose directly, without a bank reservation or geometry upload.
        c.r[4].d[0]=c.r[21].d[0];
        if(ld32(c.r[21].w[0])!=ld32(c.r[21].w[0]+4)) {
            if(!detail::invoke(c,0x10694c,0x157c00,depth))return;
        }
        pc=0x157c00;continue;
    case 0x157c00: {
        const auto record=c.r[22].w[0];
        auto draw=detail::floor_draw(c,record);
        const auto slot=static_cast<std::int16_t>(ld16(record+340));
        const auto texture=detail::field_texture(c,slot);
        const auto context=ld8(record+338);
        if(context>1)throw std::runtime_error("Native floor has invalid material context");
        if(slot<0 || !field_camera::span(texture,320))
            throw std::runtime_error("Invalid floor texture descriptor");
        draw.tex0=ld64(texture+32);
        draw.image_source=at1_texture_manager::image_source(static_cast<unsigned>(texture));
        draw.palette_source=at1_texture_manager::palette_source(texture,*draw.tex0);
        draw.prim=unsigned((ld64(0x992a00+16*context)>>47)&0x7ffu);
        const auto submit=at1_geometry::world_submit.load(std::memory_order_acquire);
        if(!submit || !submit(c,c.r[21].w[0],draw))
            throw std::runtime_error("Native floor world resource publication failed");
        pc=0x157cf8;continue;
    }
    case 0x157cf8:
        c.r[16].d[0]=ld64(c.r[29].w[0]+848);c.r[17].d[0]=ld64(c.r[29].w[0]+856);
        c.budget-=2;pc=0x157d00;continue;
    case 0x157d00:
        for(unsigned i=2;i<detail::saved_model_regs.size();++i)c.r[detail::saved_model_regs[i]].d[0]=ld64(c.r[29].w[0]+848+8*i);
        c.budget-=10;set32(c.r[29],c.r[29].w[0]+928);c.pc=c.r[31].w[0];return;
    default: bad_entry(c,pc);return;
    }
}

// HiP Shape owners used by stock (non-shadow) model assembly before VIF.
// These selectors traverse live variable-length section/mesh descriptors,
// not captured projected vertices. They preserve the SDK's wrapping pointer
// and continuation ABI; validation of material/packet contents is elsewhere.
namespace hip_shape {
struct Record {
    std::uint32_t address;
    auto count_word() const { return ld32(address+4); }
    static auto sized_record_bytes(std::uint32_t count) { return (count<<2)+16u; }
    std::uint32_t next(std::uint32_t count) const { return address+sized_record_bytes(count); }
};

enum class Entry { block, next_block, section, next_section, section_mesh, mesh, next_mesh };

inline void locate(Cpu &c,Entry entry) {
    auto &r=c.r;
    const auto returned=[&](unsigned cursor) {
        c.budget-=2;
        r[2].d[0]=r[cursor].d[0];
        c.pc=r[31].w[0];
    };
    const auto yielded=[&](std::uint32_t resume) {
        if(c.budget>=0 || !preempt(c)) return false;
        c.pc=resume|kUnwind;
        return true;
    };
    if(entry==Entry::block || entry==Entry::next_block) {
        if(entry==Entry::block) {
            set32(r[4],r[4].w[0]+16);
            c.budget-=2;
            if(r[5].sd[0]<=0) return returned(4);
        }
        do {
            const Record record{r[4].w[0]};
            const auto count=record.count_word();
            set32(r[5],r[5].w[0]-1);
            set32(r[2],Record::sized_record_bytes(count));
            set32(r[4],record.next(count));
            c.budget-=7;
            if(!r[5].d[0]) break;
            if(yielded(0x33b7d8)) return;
        } while(true);
        return returned(4);
    }
    const auto mesh_begin=[&] {
        // A section header carries two quadword spans. The second contains
        // VIF flag bits, not length; those bits must not move the cursor.
        set32(r[2],ld32(r[6].w[0]+16));
        set32(r[4],ld32(r[6].w[0]+12));
        r[2].d[0]&=32767u;
        set32(r[2],r[4].w[0]+r[2].w[0]);
        set32(r[3],(r[2].w[0]+2u)<<4);
        set32(r[6],r[6].w[0]+r[3].w[0]);
    };
    if(entry==Entry::mesh || entry==Entry::next_mesh) {
        if(entry==Entry::mesh) {
            set32(r[6],r[4].w[0]+16);
            mesh_begin();
            c.budget-=9;
            if(r[5].sd[0]<=0) return returned(6);
            --c.budget;
        }
        do {
            const Record record{r[6].w[0]};
            const auto count=record.count_word();
            set32(r[5],r[5].w[0]-1);
            set32(r[2],Record::sized_record_bytes(count));
            set32(r[6],record.next(count));
            c.budget-=7;
            if(!r[5].d[0]) break;
            if(yielded(0x33b8b0)) return;
        } while(true);
        return returned(6);
    }
    if(entry==Entry::section) {
        set32(r[6],r[4].w[0]+16);
        r[8].d[0]=0;
        c.budget-=3;
        if(r[5].sd[0]<=0) return returned(6);
        set32(r[9],Record{r[6].w[0]}.count_word());
        --c.budget;
    }
    bool resume_mesh=entry==Entry::section_mesh;
    for(;;) {
        bool walk_meshes=true;
        if(!resume_mesh) {
            r[7].d[0]=0;
            set32(r[6],r[6].w[0]+16);
            mesh_begin();
            c.budget-=10;
            walk_meshes=r[9].sd[0]>0;
            set32(r[4],r[8].w[0]+1);
            if(walk_meshes) c.budget-=2;
        }
        resume_mesh=false;
        if(walk_meshes) {
            do {
                const Record record{r[6].w[0]};
                const auto count=record.count_word();
                set32(r[7],r[7].w[0]+1);
                r[3].d[0]=r[7].sd[0]<r[9].sd[0];
                set32(r[2],Record::sized_record_bytes(count));
                set32(r[6],record.next(count));
                c.budget-=8;
                if(!r[3].d[0]) break;
                if(yielded(0x33b840)) return;
            } while(true);
            c.budget-=2;
        } else c.budget-=2;
        r[8].d[0]=r[4].d[0];
        r[2].d[0]=r[8].sd[0]<r[5].sd[0];
        c.budget-=3;
        if(!r[2].d[0]) return returned(6);
        set32(r[9],Record{r[6].w[0]}.count_word());
        if(yielded(0x33b810)) return;
    }
}

// Shape instance preparation owns the cache-table allocation and per-part
// construction order before VIF, not the later mesh raster. The SDK callbacks
// are the very same direct AOT functions and keep their original return PCs.
enum class Prepare { begin, allocated, allocation_error, part, part_done };

template<UnitFn sdk,UnitFn shape>
inline void prepare(Cpu &c,Prepare state,std::uint32_t depth) {
    auto &r=c.r;
    const auto callback=[&](UnitFn fn,unsigned slot,unsigned target,unsigned next) {
        if(depth>=kMaxDepth) { c.pc=target;return false; }
        fn(c,slot,depth+1);
        return c.pc==next;
    };
    const auto finish=[&] {
        r[17].d[0]=ld64(r[29].w[0]+16);
        r[16].d[0]=ld64(r[29].w[0]);
        c.budget-=4;
        set32(r[29],r[29].w[0]+48);
        c.pc=r[31].w[0];
    };
    if(state==Prepare::begin) {
        set32(r[29],r[29].w[0]-48);
        st64(r[29].w[0]+16,r[17].d[0]);
        st64(r[29].w[0]+32,r[31].d[0]);
        r[17].d[0]=r[4].d[0];
        st64(r[29].w[0],r[16].d[0]);
        set32(r[4],16);
        set32(r[2],ld32(r[17].w[0]));
        set32(r[5],ld32(r[2].w[0]+12));
        c.budget-=10;
        set32(r[31],0x337d30);
        set32(r[5],r[5].w[0]<<2);
        if(!callback(sdk,77,0x32ce60,0x337d30)) return;
        state=Prepare::allocated;
    }
    if(state==Prepare::allocated) {
        c.budget-=2;
        const bool allocated=r[2].d[0]!=0;
        st32(r[17].w[0]+56,r[2].w[0]);
        if(!allocated) {
            c.budget-=2;
            set32(r[31],0x337d40);
            r[4].d[0]=0;
            if(!callback(shape,167,0x337098,0x337d40)) return;
            state=Prepare::allocation_error;
        }
    }
    if(state==Prepare::allocation_error) {
        c.budget-=2;
        r[31].d[0]=ld64(r[29].w[0]+32);
        return finish();
    }
    const auto part_count=[&] {
        set32(r[3],ld32(r[17].w[0]));
        set32(r[2],ld32(r[3].w[0]+12));
    };
    bool has_part=true;
    if(state==Prepare::allocated) {
        part_count();
        c.budget-=4;
        has_part=r[2].sd[0]>0;
        r[16].d[0]=0;
        if(has_part) { r[4].d[0]=r[17].d[0];c.budget-=2; }
    }
    while(has_part) {
        if(state!=Prepare::part_done) {
            c.budget-=2;
            set32(r[31],0x337d68);
            r[5].d[0]=r[16].d[0];
            if(!callback(shape,258,0x337bf8,0x337d68)) return;
        }
        state=Prepare::part;
        c.budget-=2;
        const bool failed=r[2].d[0]!=0;
        set32(r[16],r[16].w[0]+1);
        if(failed) {
            r[31].d[0]=ld64(r[29].w[0]+32);
            --c.budget;
            return finish();
        }
        part_count();
        r[2].d[0]=r[16].sd[0]<r[2].sd[0];
        c.budget-=5;
        r[4].d[0]=r[17].d[0];
        has_part=r[2].d[0]!=0;
        if(has_part && c.budget<0 && preempt(c)) {
            c.pc=0x337d60|kUnwind;
            return;
        }
    }
    r[2].d[0]=0;
    r[31].d[0]=ld64(r[29].w[0]+32);
    c.budget-=2;
    finish();
}

} // namespace hip_shape
} // namespace ps2::at1_scene_lists
