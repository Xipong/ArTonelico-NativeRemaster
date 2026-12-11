#pragma once

#include "at1_scene_visibility.hpp"
#include "at1_model_collection.hpp"
#include "at1_model_transform.hpp"
#include "at1_hip_scene.hpp"
#include "at1_field_camera.hpp"
#include "at1_geometry.hpp"
#include "at1_texture_manager.hpp"
#include "at1_hip_textures.hpp"
#include "at1_capture_source.hpp"
#include "at1_qmap_material.hpp"
#include "at1_camera_projection.hpp"
#include "at1_widescreen.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace ps2::kernel {
int current_thread();
}

// Native owners of the retail scene collections. The guest frame is the
// continuation record for the field paths. A model collection keeps its
// range, progress and draw order in its own checkpointed state.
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
inline void model_program_credit(Cpu &c,at1_model_collection::Pass &pass,
                                 const at1_model_collection::Model &object) {
    const auto value=object.program;
    c.budget-=3;
    if(value!=pass.material) {
        pass.material=value;
        c.budget-=2;
    }
}
inline void model_camera_args(Cpu &c) {
    c.f[12]=ld32(0xa7ec00);
    c.f[13]=ld32(0xa7ec04);
    c.f[14]=ld32(0xa7ec08);
    c.f[15]=ld32(0xa77af0);
}
inline std::shared_ptr<const scene_source::WorldGeometry> floor_geometry(unsigned record) {
    if(!field_camera::span(record,352))return {};
    return at1_geometry::world_resources.get(record+16,321,
        [=]{return std::span<const std::uint8_t>{ram_access_range(record+16,321),321};},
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
        });
}
using FloorPlanes=std::array<scene_source::Vector,scene_source::floor_clip_capacity>;
inline FloorPlanes floor_planes(unsigned count,unsigned origins,unsigned normals,bool authored) {
    if (count>scene_source::floor_clip_capacity ||
        (count && (!field_camera::span(origins,count*16) || !field_camera::span(normals,count*16))))
        throw std::runtime_error("Invalid authored floor clipping planes");
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> points{},directions{};
    for (unsigned i=0;i<count;++i) {
        std::memcpy(points[i].data(),ram_access_range(origins+i*16,16),16);
        std::memcpy(directions[i].data(),ram_access_range(normals+i*16,16),16);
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
    if (count==4 && scale<1.f && authored && points[0]==points[1] &&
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
    FloorPlanes result{};
    for (unsigned i=0;i<count;++i) {
        // The source 0x1589e0 accepts dot(normal, origin - point) >= 0.
        const auto &n=directions[i];
        result[i]={-n[0],-n[1],-n[2],float(dot(n,points[i]))};
    }
    return result;
}

// Independently authored dynamic meshes can still yield while binding a
// texture. Their continuation holds the full pose and the same floor planes.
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
    const auto count=ld32(sp+836),origins=ld32(sp+832),normals=c.r[30].w[0];
    const auto planes=floor_planes(count,origins,normals,c.r[31].d[0]==0x15b7d4u &&
        origins==context+1024 && normals==context+1088);
    st32(sp+304,count);
    for(unsigned i=0;i<count;++i)
        for(unsigned j=0;j<4;++j) st32(sp+320+i*16+j*4,std::bit_cast<std::uint32_t>(planes[i][j]));
}
inline scene_source::WorldDraw floor_draw(const Cpu &c,unsigned record) {
    scene_source::WorldDraw draw;
    draw.geometry=floor_geometry(record);
    draw.resource=(0x46ull<<56)|(record+16);draw.instance=(0x46ull<<56)|record;
    draw.lifetime=at1_geometry::world_resources.lifetime(record+16);
    draw.source.version=scene_source::qmap_version;draw.source.kind=scene_source::qmap_quad;
    std::memcpy(&draw.source.camera,ram_access_range(c.r[29].w[0]+64,sizeof draw.source.camera),sizeof draw.source.camera);
    std::memcpy(draw.model.data(),ram_access_range(c.r[29].w[0],sizeof draw.model),sizeof draw.model);
    draw.frame=draw.source.camera.sample;draw.anchor={0,0,0,1};
    draw.space=scene_source::WorldSpace::world;draw.tint=0;
    draw.floor_plane_count=ld32(c.r[29].w[0]+304);
    if (draw.floor_plane_count>draw.floor_planes.size()) throw std::runtime_error("Invalid saved floor clipping planes");
    std::memcpy(draw.floor_planes.data(),ram_access_range(c.r[29].w[0]+320,draw.floor_plane_count*16),draw.floor_plane_count*16);
    for(unsigned i=0;i<4;++i)draw.tint|=(ld32(record+4*i)&255u)<<(8*i);
    return draw;
}
// The game still uses virtual credits to schedule callbacks. Consume the
// eliminated array and depth traversals in batches up to the next event.
inline unsigned clock_steps(const Cpu &c,unsigned remaining,unsigned cost) {
    const auto through_budget=c.budget<0 ? 1u : unsigned(c.budget)/cost+1;
    return std::min(remaining,through_budget);
}

inline bool consume_model_clock(Cpu &c,unsigned &remaining,unsigned cost,unsigned continuation) {
    while(remaining) {
        const auto steps=clock_steps(c,remaining,cost);
        remaining-=steps;
        c.budget-=int(cost*steps);
        if(remaining && pause(c,continuation))return false;
    }
    return true;
}

inline bool advance_depth_clock(Cpu &c,at1_model_collection::Pass &pass,unsigned continuation) {
    const auto limit=pass.cursor<pass.entries.size() ? pass.entries[pass.cursor].depth+1 :
        at1_model_collection::depth_count;
    while(pass.next_depth<limit) {
        const auto steps=clock_steps(c,limit-pass.next_depth,5);
        pass.next_depth+=steps;
        c.budget-=int(5*steps);
        if(pass.more() && pause(c,continuation))return false;
    }
    return true;
}

inline bool seek_model_phase(Cpu &c,at1_model_collection::Pass &pass,at1_model_collection::CollectionPhase phase,
                             unsigned cost,unsigned continuation,at1_model_collection::Model **selected=nullptr) {
    const auto target=at1_model_collection::registry.next(pass.models,pass.ordinal,phase,selected);
    while(pass.ordinal<target) {
        const auto steps=clock_steps(c,target-pass.ordinal,cost);
        pass.ordinal+=steps;
        c.budget-=int(cost*steps);
        if(pass.ordinal<pass.models.count && pause(c,continuation))return false;
    }
    return true;
}

inline at1_model_transform::Projection model_projection(Cpu &c,unsigned address,
                                                        const at1_model_collection::Bounds &bounds,
                                                        bool need_depth) {
    const auto scale=::at1::camera::active_x_scale();
    const bool apron=scale!=::at1::camera::classic_x_scale && at1_widescreen::session().native_ui_active();
    int credit=0;
    auto result=at1_model_transform::admit(address,bounds,scale,apron,need_depth,c.fcr31,credit);
    c.budget-=credit;
    return result;
}

inline bool draw_unsorted_model(Cpu &c,at1_model_collection::Pass &pass,unsigned continuation,unsigned depth) {
    const auto address=pass.models.address(pass.ordinal);
    const auto *object=at1_model_collection::registry.find(address);
    if(!object)return true;
    model_program_credit(c,pass,*object);
    c.budget-=11;
    if(!object->ready)return true;
    const auto auxiliary=hip_scene::ordered_models.contains(ram_address::offset(address));
    const auto projection=model_projection(c,address,object->bounds,auxiliary);
    c.budget-=5;
    if(!projection.visible || !object->enabled)return true;
    if(auxiliary) {
        hip_scene::update_model_order(address,object->bounds,projection.depth_row);
        c.budget-=276;
    }
    set32(c.r[4],address);
    c.budget-=8;
    return invoke(c,0x14f7c4,continuation,depth);
}
} // namespace detail

// The caller passes a range of existing game records. A single native owner
// drives its background, unsorted foreground and ordered phases across game
// callbacks, with no guest pointer array or inter-phase EE calling convention.
inline void model_pass(Cpu &c,unsigned pc,unsigned depth) {
    using namespace at1_model_collection;
    const auto thread=kernel::current_thread();
    Pass *pass;
    if(pc==0x1505e8) {
        const auto count=std::max(0,std::bit_cast<std::int32_t>(c.r[5].w[0]));
        ModelRange models{c.r[4].w[0],unsigned(count)};
        if(!models.valid())throw std::runtime_error("invalid native model range");
        const auto *head=models.count ? registry.find(models.first) : nullptr;
        if(!head || !head->ready)models.count=0;
        // Reserve stack identity for nested guest calls. All continuation
        // values, including the caller's return address, live in the pass.
        const auto frame=c.r[29].w[0]-frame_bytes;
        pass=&begin(thread,frame,c.r[31].w[0],models,unsigned(count));
        set32(c.r[29],frame);
        c.budget-=16;
        pc=0x150628;
    } else {
        pass=find(thread,c.r[29].w[0]);
        if(!pass)return bad_entry(c,pc);
    }

    for(;;) switch(pc) {
    case 0x150628:
        if(!detail::consume_model_clock(c,pass->clock_remaining,pass->models.count ? 12 : 6,pc))return;
        c.budget-=26;
        if(!pass->models.count) { pc=0x14ff28; continue; }
        pass->background_factor=ld32(0xa77aec);
        c.budget-=7;
        pc=0x14fea8; continue;
    case 0x14fea8:
        if(!detail::seek_model_phase(c,*pass,CollectionPhase::background,9,pc))return;
        if(pass->ordinal==pass->models.count) { pc=0x14ff28; continue; }
        c.budget-=7;
        if(pass->drew) { pc=0x14feec; continue; }
        detail::model_camera_args(c);
        c.f[14]=fp::ee::mul(c.fcr31,c.f[14],pass->background_factor);
        c.budget-=9;
        if(!detail::invoke(c,0x12c888,0x14fee8,depth))return;
        pc=0x14fee8; continue;
    case 0x14fee8:
        --c.budget;
        [[fallthrough]];
    case 0x14feec:
        pass->drew=true;
        c.budget-=6;
        if(!detail::draw_unsorted_model(c,*pass,0x14ff18,depth))return;
        pc=0x14ff18; continue;
    case 0x14ff18:
        ++pass->ordinal;
        c.budget-=4;
        if(pass->ordinal<pass->models.count) {
            if(detail::pause(c,0x14fea8))return;
            pc=0x14fea8; continue;
        }
        [[fallthrough]];
    case 0x14ff28:
        c.budget-=2;
        if(!pass->drew) { pc=0x14ffd4; continue; }
        set32(c.r[4],detail::display); set32(c.r[5],0); c.budget-=2;
        if(!detail::invoke(c,0x10ec9c,0x14ff38,depth))return;
        pc=0x14ff38; continue;
    case 0x14ff38:
        c.budget-=10;
        [[fallthrough]];
    case 0x14ff60:
        c.budget-=5;
        if(std::bit_cast<std::int32_t>(ld32(0xadea24))>=-1) {
            c.budget-=2;
            hip_textures::flush(c);
        }
        set32(c.r[4],detail::display); set32(c.r[5],2); c.budget-=3;
        if(!detail::invoke(c,0x10ec9c,0x14ff88,depth))return;
        pc=0x14ff88; continue;
    case 0x14ff88:
        c.budget-=10;
        [[fallthrough]];
    case 0x14ffb0:
        detail::model_camera_args(c); c.budget-=9;
        if(!detail::invoke(c,0x12c888,0x14ffd4,depth))return;
        pc=0x14ffd4; continue;
    case 0x14ffd4:
        pass->ordinal=0;
        c.budget-=2;
        pc=pass->models.count ? 0x14ffe0 : 0x150030;
        continue;
    case 0x14ffe0:
        if(!detail::seek_model_phase(c,*pass,CollectionPhase::foreground,10,pc))return;
        if(pass->ordinal==pass->models.count) { pc=0x150030; continue; }
        c.budget-=10;
        if(!detail::draw_unsorted_model(c,*pass,0x150018,depth))return;
        pc=0x150018; continue;
    case 0x150018:
        ++pass->ordinal;
        c.budget-=5;
        if(pass->ordinal<pass->models.count) {
            if(detail::pause(c,0x14ffe0))return;
            pc=0x14ffe0; continue;
        }
        [[fallthrough]];
    case 0x150030:
        c.budget-=8;
        [[fallthrough]];
    case 0x150050:
        pass->has_sorted=registry.next(pass->models,0,CollectionPhase::ordered)<pass->models.count ||
            registry.next(pass->models,0,CollectionPhase::background)<pass->models.count;
        c.budget-=5;
        if(std::bit_cast<std::int32_t>(ld32(0xadea24))>=-1) {
            c.budget-=2;
            hip_textures::flush(c);
        }
        c.budget-=2;
        pc=0x150084;
        if(pass->has_sorted) {
            pass->clock_remaining=depth_count-1;
            c.budget-=32;
            pc=0x150110;
        }
        continue;
    case 0x150110:
        if(!detail::consume_model_clock(c,pass->clock_remaining,8,pc))return;
        c.budget-=27;
        pass->rewind();
        pass->ordinal=0;
        pc=0x150170; continue;
    case 0x150170: {
        Model *selected=nullptr;
        if(!detail::seek_model_phase(c,*pass,CollectionPhase::ordered,11,pc,&selected))return;
        if(!selected) { pc=0x1502b0; continue; }
        const auto address=pass->models.address(pass->ordinal);
        auto &object=*selected;
        c.budget-=7;
        const auto projection=detail::model_projection(c,address,object.bounds,true);
        object.visible=projection.visible;
        c.budget-=8;
        if(!projection.visible || !object.enabled) { pc=0x1502a0; continue; }
        const auto depth_word=projection.first_depth;
        object.depth=depth_word;
        c.budget-=17;
        if(pass->have_depth) {
            pass->near_depth=fp::vu_min(pass->near_depth,depth_word);
            pass->far_depth=fp::vu_max(pass->far_depth,depth_word);
            c.budget-=19;
        } else {
            pass->near_depth=pass->far_depth=depth_word;
            pass->have_depth=true;
            c.budget-=16;
        }
        c.budget-=7;
        if(object.type==DrawClass::scene_ordered || object.type==DrawClass::scene_ordered_with_depth) {
            hip_scene::update_model_order(address,object.bounds,projection.depth_row);
            c.budget-=276;
        }
        pc=0x1502a0; continue;
    }
    case 0x1502a0:
        ++pass->ordinal;
        c.budget-=4;
        if(pass->ordinal<pass->models.count) {
            if(detail::pause(c,0x150170))return;
            pc=0x150170; continue;
        }
        [[fallthrough]];
    case 0x1502b0: {
        fpu_compare(c,fp::key(pass->far_depth)==fp::key(pass->near_depth)); c.budget-=7;
        if(c.fcr31&kFpuCondition) { pass->depth_scale=0; --c.budget; }
        else {
            // The first depth key belongs to the farthest visible model.
            const auto span=fp::ee::sub(c.fcr31,pass->near_depth,pass->far_depth);
            pass->depth_scale=fp::ee::div(c.fcr31,ld32(0xa77af4),span);
            c.budget-=9;
        }
        pass->ordinal=0;
        c.budget-=4;
        // The first phase seek can yield before any sorted model. Resume
        // the key scan itself, never the preceding cursor reset.
        pc=0x150304;
        continue;
    }
    case 0x150304:
        while(pass->ordinal<pass->models.count) {
            Model *selected=nullptr;
            if(!detail::seek_model_phase(c,*pass,CollectionPhase::ordered,17,pc,&selected))return;
            if(!selected)break;
            const auto &object=*selected;
            c.budget-=13;
            if(object.visible && object.enabled) {
                const auto offset=fp::ee::sub(c.fcr31,object.depth,pass->far_depth);
                const auto scaled=fp::ee::mul(c.fcr31,offset,pass->depth_scale);
                const auto key=std::clamp(std::bit_cast<std::int32_t>(fp::cvt_w_s(scaled)),0,int(depth_count-1));
                pass->entries.push_back({pass->ordinal,unsigned(key),object.lifetime});
                c.budget-=23;
            }
            ++pass->ordinal; c.budget-=4;
            if(pass->ordinal<pass->models.count && detail::pause(c,0x150304))return;
        }
        pass->order_for_callbacks();
        pass->drew=false;
        c.budget-=3;
        pc=0x1503b8; continue;
    case 0x1503b8: case 0x150438: case 0x1504f4: {
        const auto loop=pc;
        const auto done=loop==0x1503b8 ? 0x150410u : loop==0x150438 ? 0x150488u : 0x150544u;
        pc=done;
        while(pass->more()) {
            if(!detail::advance_depth_clock(c,*pass,loop))return;
            if(pass->cursor==pass->entries.size())break;
            const auto &entry=pass->entries[pass->cursor];
            const auto address=pass->models.address(entry.ordinal);
            const auto *object=registry.find(address);
            c.budget-=loop==0x1503b8 ? 10 : 8;
            const bool draw=object && object->lifetime==entry.lifetime && (loop==0x1503b8 ?
                object->type==DrawClass::scene_ordered_with_depth || object->type==DrawClass::depth :
                object->type==(loop==0x150438 ? DrawClass::scene_ordered : DrawClass::overlay));
            if(draw) {
                detail::model_program_credit(c,*pass,*object); c.budget-=2;
                if(!pass->drew) { pass->drew=true; c.budget-=2; }
                const auto completed=loop==0x1503b8 ? 0x15040cu : loop==0x150438 ? 0x150484u : 0x150540u;
                set32(c.r[4],address); c.budget-=2;
                if(!detail::invoke(c,0x14f7c4,completed,depth))return;
                pc=completed; break;
            }
            ++pass->cursor; c.budget-=3;
            if(pass->more() && detail::pause(c,loop))return;
        }
        continue;
    }
    case 0x15040c: case 0x150484: case 0x150540: {
        const auto loop=pc==0x15040c ? 0x1503b8u : pc==0x150484 ? 0x150438u : 0x1504f4u;
        ++pass->cursor; c.budget-=3;
        if(pass->more() && detail::pause(c,loop))return;
        pc=loop; continue;
    }
    case 0x150410:
        c.budget-=2;
        if(pass->drew) { c.budget-=2; hip_textures::flush(c); }
        pass->rewind(); pass->drew=false; c.budget-=4;
        pc=0x150438; continue;
    case 0x150488:
        c.budget-=2;
        if(!pass->drew) { pc=0x1504e4; continue; }
        set32(c.r[4],detail::display); set32(c.r[5],0); set32(c.r[6],1); c.budget-=5;
        if(!detail::invoke(c,0x10e8f8,0x1504ac,depth))return;
        pc=0x1504ac; continue;
    case 0x1504ac:
        c.budget-=14; hip_textures::flush(c);
        [[fallthrough]];
    case 0x1504e4:
        pass->rewind(); pass->drew=false; c.budget-=4;
        pc=0x1504f4; continue;
    case 0x150544:
        c.budget-=2;
        if(!pass->drew) { pc=0x1505a8; continue; }
        set32(c.r[4],detail::display); set32(c.r[5],0); set32(c.r[6],3); set32(c.r[7],128); c.budget-=5;
        if(!detail::invoke(c,0x10e6b8,0x150568,depth))return;
        pc=0x150568; continue;
    case 0x150568:
        set32(c.r[4],detail::display); set32(c.r[5],0); set32(c.r[6],1); c.budget-=4;
        if(!detail::invoke(c,0x10e8f8,0x150578,depth))return;
        pc=0x150578; continue;
    case 0x150578:
        c.budget-=12; hip_textures::flush(c);
        [[fallthrough]];
    case 0x1505a8:
        c.budget-=16;
        [[fallthrough]];
    case 0x150084:
        c.budget-=23;
        set32(c.r[29],pass->frame+frame_bytes);
        set32(c.r[31],pass->return_pc);
        c.pc=pass->return_pc;
        pass->release();
        return;
    default:
        bad_entry(c,pc); return;
    }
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

namespace stage_environment {
enum class Role : unsigned { decor, panorama, backdrop, floor };
inline bool submit(Cpu &c,unsigned address,Role role);
inline unsigned submit_run(Cpu &c,unsigned context,unsigned address,Role role);
inline unsigned roster_end(unsigned address);
inline scene_source::PanoramaEdge edge(unsigned record);
inline unsigned panorama_roster{};
}

namespace detail {
inline bool field_placement_batch=false;

// End the run at every callback unwind and list exit. The bus itself splits
// it when a callback posts another operation before that boundary.
struct FieldPlacementScope {
    bool coalesce, previous;
    explicit FieldPlacementScope(bool enabled) noexcept
        :coalesce(enabled),previous(std::exchange(field_placement_batch,enabled)) {}
    ~FieldPlacementScope() {
        field_placement_batch=previous;
        if(coalesce)if(const auto finish=at1_geometry::finish_world_placements.load(std::memory_order_acquire))
            finish();
    }
};
}

inline void field_list(Cpu &c,unsigned pc,unsigned depth,FieldList list) {
    const auto base=c.r[5].w[0];
    const bool entry=pc==list.entry;
    const auto caller=entry ? c.r[31].w[0] : ld32(c.r[29].w[0]+16);
    const auto role=list.entry==floor.entry ? stage_environment::Role::floor :
        list.entry==backdrop.entry ? stage_environment::Role::backdrop :
        caller==0x1ddaac ? stage_environment::Role::panorama : stage_environment::Role::decor;
    if(entry && stage_environment::submit(c,base,role))return;
    const auto end=stage_environment::roster_end(entry ? base : c.r[16].w[0]);
    const auto has_record=[end](unsigned address){return end ? address<end : ld32(address)!=0;};
    struct PanoramaScope {
        unsigned previous;
        PanoramaScope(unsigned roster):previous(std::exchange(stage_environment::panorama_roster,roster)){}
        ~PanoramaScope(){stage_environment::panorama_roster=previous;}
    } panorama(role==stage_environment::Role::panorama ? (entry ? base : c.r[16].w[0]) : 0u);
    const detail::FieldPlacementScope placements(list.entry!=floor.entry);
    constexpr std::array<unsigned,3> saved{16,17,31};
    if(pc==list.entry) {
        detail::save(c,32,0,saved);
        c.r[17].d[0]=c.r[4].d[0]; c.r[16].d[0]=c.r[5].d[0]; c.budget-=8;
        pc=has_record(c.r[16].w[0]) ? list.loop : list.finish;
        if(pc==list.loop) c.budget-=1;
    }
    if(pc==list.resume) {
        set32(c.r[16],c.r[16].w[0]+368); c.budget-=4;
        pc=has_record(c.r[16].w[0]) ? list.loop : list.finish;
        if(pc==list.loop && detail::pause(c,list.loop)) return;
    }
    if(pc==list.loop) {
        for(;;) {
            const auto first=c.r[16].w[0];
            const auto count=end ? stage_environment::submit_run(c,c.r[17].w[0],first,role) : 0u;
            if(count)set32(c.r[16],first+count*368u);
            else {
                c.r[4].d[0]=c.r[17].d[0]; c.r[5].d[0]=c.r[16].d[0]; c.budget-=2;
                if(!detail::invoke(c,list.callback,list.resume,depth)) return;
                set32(c.r[16],c.r[16].w[0]+368); c.budget-=4;
            }
            if(!has_record(c.r[16].w[0])) break;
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
// These immutable source tables establish the authored strip/fan policy.
// They are checked cold and after a real write, never decoded as commands.
// Each draw owns its topology, sampling policy and context explicitly.
inline constexpr std::array<std::uint64_t,4> field_strip_policy{
    0xa0aa400000008001ull,0x5353535361ull,
    0xa1aa400000008001ull,0x5353535371ull};
inline constexpr std::array<std::uint64_t,4> field_fan_policy{
    0x102ac00000000001ull,0xfffffffffffffff6ull,
    0x112ac00000000001ull,0xfffffffffffffff7ull};
inline constexpr std::array<unsigned,5> field_policy_addresses{
    0x9928b0,0x9928d0,0x9929c0,0x9929e0,0x992a00};
inline unsigned field_primitive(bool fixed,unsigned context) {
    constexpr auto proof=source_memory_revision::Proof::field_material;
    static_assert([] {
        for(auto address:field_policy_addresses) {
            if(!source_memory_revision::covers_data(proof,address,32))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(context>1 || !check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(unsigned i=0;i<field_policy_addresses.size();++i) {
            const auto &policy=i<2?field_strip_policy:field_fan_policy;
            if(std::memcmp(ram_access_range(field_policy_addresses[i],32),policy.data(),32))return false;
        }
        return true;
    }))throw std::runtime_error("Native field material source changed");
    return (fixed?0x154u:0x55u)|(context<<9);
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
        [=]{return std::span<const std::uint8_t>(ram_access_range(record+16,128),128);},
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
        });
}

struct FieldDirect {
    unsigned entry,clut,untextured,palette,flush,finish,restore;
    unsigned frame,data_reg,display_reg;
    bool fixed,background;
};
inline constexpr FieldDirect decor_fan{0x157394,0x157420,0x157460,0x1574ac,0x1574f8,0x1575fc,0x1575fc,224,18,16,false,false};
inline constexpr FieldDirect backdrop_fan{0x157614,0x15776c,0x1577ac,0x1577f8,0x157844,0x157948,0x15794c,224,16,17,false,true};
inline constexpr FieldDirect decor_strip{0x155eb8,0x155f40,0x155f80,0x155fcc,0x155fec,0x156108,0x156108,128,17,16,true,false};
inline constexpr FieldDirect backdrop_strip{0x15611c,0x156264,0x1562a4,0x1562f0,0x156310,0x15642c,0x156430,128,17,16,true,true};

namespace detail {
struct FieldInput {
    std::shared_ptr<const at1_geometry::WorldResources::InputRevision> revision;
    std::uint64_t accepted{};
    bool changed() const noexcept {
        return !revision || !revision->value || revision->value!=accepted;
    }
    FieldInput()=default;
    explicit FieldInput(std::shared_ptr<const at1_geometry::WorldResources::InputRevision> next)
        :revision(std::move(next)) {
        if(!revision)throw std::runtime_error("Invalid environment source range");
        accepted=revision->value;
    }
};
struct FieldRecordInput;
struct FieldPoseInput;
struct FieldTextureInput;
struct FieldPaletteInput;

// This sidecar has the same lifetime as the source mesh. Its version can
// change at an ordinary store without changing the address or resource ID.
struct FieldPlacement {
    mutable std::shared_ptr<const scene_source::WorldDraw> source;
    mutable FieldInput record,pose,texture,palette;
    mutable std::uint64_t material_proof{},glyph_proof{};
    mutable int slot{};
};
struct FieldPoseValue {
    scene_source::Matrix model;
    scene_source::Vector anchor;
    scene_source::Basis billboard;
    scene_source::WorldSpace space;

    explicit FieldPoseValue(unsigned context)
        :model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}},anchor{0,0,0,1},billboard{} {
        if(ld32(context+1156)) {
            space=scene_source::WorldSpace::billboard;
            std::memcpy(anchor.data(),ram_access_range(context+64,sizeof anchor),sizeof anchor);
            std::memcpy(billboard.data(),ram_access_range(context+336,sizeof billboard),sizeof billboard);
        } else {
            space=scene_source::WorldSpace::world;
            std::memcpy(model.data(),ram_access_range(context+16,sizeof model),sizeof model);
        }
    }
    bool matches(const scene_source::WorldDraw &prior) const noexcept {
        return space==prior.space &&
            !std::memcmp(model.data(),prior.model.data(),sizeof model) &&
            !std::memcmp(anchor.data(),prior.anchor.data(),sizeof anchor) &&
            !std::memcmp(billboard.data(),prior.billboard.data(),sizeof billboard);
    }
    void apply(scene_source::WorldDraw &draw) const noexcept {
        draw.space=space;draw.model=model;draw.anchor=anchor;draw.billboard=billboard;
    }
};
inline bool field_surface(int slot) noexcept {return slot>=2 && slot<=4;}
inline auto direct_geometry(unsigned record,bool fixed) {
    return fixed ? fixed_field_geometry(record) : floor_geometry(record);
}

inline void refresh_field_placement(const FieldPlacement &placement,std::uint64_t lifetime,
                                    unsigned record,unsigned context,bool fixed,scene_source::PanoramaEdge panorama_edge,
                                    const scene_source::Camera &camera) {
    auto &resources=at1_geometry::world_resources;
    using Proof=source_memory_revision::Proof;
    const auto revision=[](Proof proof){return source_memory_revision::revision(ram_identity(),proof);};
    const auto material_proof=revision(Proof::field_material);
    const bool record_dirty=placement.record.changed();
    const bool pose_dirty=placement.pose.changed();
    const auto &prior=placement.source;
    const bool was_surface=prior && field_surface(placement.slot);
    const bool csm2=prior && prior->palette_source &&
        prior->palette_source.order==scene_source::PaletteSource::Order::linear;
    const bool glyph=prior && placement.slot==0;
    const auto glyph_proof=glyph ? revision(Proof::glyph_upload) : 0;
    const bool texture_dirty=!was_surface && (placement.texture.changed() ||
        (csm2 && placement.palette.changed()) || (glyph && (!glyph_proof || placement.glyph_proof!=glyph_proof)));

    // Surface bindings are selected by native owners. Capture the current
    // immutable lease directly because no EE write observes a bank turn.
    std::shared_ptr<const scene_source::WorldMaterial> surface;
    if(was_surface && !record_dirty)
        surface=at1_capture_source::world_texture_material(unsigned(placement.slot),(prior->prim>>9)&1u);
    if(prior && !record_dirty && !pose_dirty && !texture_dirty && material_proof &&
       placement.material_proof==material_proof && panorama_edge==prior->panorama_edge && prior->material==surface)
        return;

    static const scene_source::WorldDraw empty;
    const auto &previous=prior ? *prior : empty;
    FieldInput record_input,pose_input,texture_input,palette_input;
    auto geometry=previous.geometry;
    auto tint=previous.tint,prim=previous.prim;
    auto slot=placement.slot;
    auto ctx=(prim>>9)&1u;
    if(record_dirty) {
        geometry=direct_geometry(record,fixed);
        if(!geometry)throw std::runtime_error("Invalid authored environment mesh");
        tint=0;
        for(unsigned i=0;i<4;++i)tint|=(ld32(record+4*i)&255u)<<(8*i);
        const auto handle_at=fixed ? 144u : 340u;
        slot=std::int16_t(ld16(record+handle_at));
        ctx=ld8(record+(fixed ? 147u : 338u));
        if(ctx>1)throw std::runtime_error("Invalid environment material context");
        record_input=FieldInput(resources.watch_input<FieldRecordInput>(record,fixed ? 148u : 342u));
    }
    if(record_dirty || !material_proof || placement.material_proof!=material_proof)
        prim=field_primitive(fixed,ctx);
    std::optional<FieldPoseValue> pose;
    if(pose_dirty) {
        if(!field_camera::span(context,1160))throw std::runtime_error("Invalid environment pose");
        pose.emplace(context);
        const bool billboard=pose->space==scene_source::WorldSpace::billboard;
        pose_input=FieldInput(billboard ?
            resources.watch_input<FieldPoseInput>(context+64,1096,
                {{context+64,16},{context+336,48},{context+1156,4}}) :
            resources.watch_input<FieldPoseInput>(context+16,1144,{{context+16,64},{context+1156,4}}));
        if(prior && pose->matches(previous))pose.reset();
    }

    auto tex0=previous.tex0;
    auto image=previous.image_source;
    auto palette=previous.palette_source;
    const bool uses_surface=field_surface(slot);
    const bool update_texture=!prior || slot!=placement.slot || texture_dirty;
    if(uses_surface) {
        if(!surface)surface=at1_capture_source::world_texture_material(unsigned(slot),ctx);
        tex0.reset();image={};palette={};
    } else if(update_texture) {
        const auto descriptor=at1_texture_manager::descriptors+unsigned(slot)*at1_texture_manager::stride;
        if(slot<0 || !field_camera::span(descriptor,at1_texture_manager::stride))
            throw std::runtime_error("Invalid environment texture descriptor");
        tex0=ld64(descriptor+32);
        image=at1_texture_manager::image_source(descriptor);
        palette=at1_texture_manager::palette_source(descriptor,*tex0);
        texture_input=FieldInput(resources.watch_input<FieldTextureInput>(descriptor+16,292,
            {{descriptor+16,2},{descriptor+32,8},{descriptor+306,2}}));
        if(palette && palette.order==scene_source::PaletteSource::Order::linear)
            palette_input=FieldInput(resources.watch_input<FieldPaletteInput>(0xc26534,4));
    }
    if(!prior || pose || geometry!=previous.geometry || tint!=previous.tint || prim!=previous.prim ||
       panorama_edge!=previous.panorama_edge || surface!=previous.material || tex0!=previous.tex0 ||
       image!=previous.image_source || palette!=previous.palette_source) {
        auto draw=std::make_shared<scene_source::WorldDraw>(previous);
        draw->geometry=std::move(geometry);
        draw->resource=(0x46ull<<56)|(record+16);
        draw->instance=(0x46ull<<56)|(std::uint64_t(context&0x1ffffffu)<<25)|record;
        draw->lifetime=lifetime;
        draw->source.version=scene_source::qmap_version;
        draw->source.kind=scene_source::qmap_quad;
        draw->panorama_edge=panorama_edge;draw->tint=tint;draw->prim=prim;
        draw->material=std::move(surface);draw->tex0=tex0;
        draw->image_source=image;draw->palette_source=palette;
        if(pose)pose->apply(*draw);
        if(!scene_source::valid(*draw,&camera))throw std::runtime_error("Invalid environment placement");
        placement.source=std::move(draw);
    }
    // A failed resolution leaves the old version and its witnesses intact.
    if(record_dirty)placement.record=std::move(record_input);
    if(pose_dirty)placement.pose=std::move(pose_input);
    if(uses_surface || update_texture) {
        placement.texture=std::move(texture_input);placement.palette=std::move(palette_input);
        placement.glyph_proof=slot==0 ? revision(Proof::glyph_upload) : 0;
    }
    placement.material_proof=material_proof;placement.slot=slot;
}

inline scene_source::PanoramaEdge authored_panorama_edge(unsigned stage,unsigned mesh,unsigned count) {
    using Edge=scene_source::PanoramaEdge;
    constexpr unsigned record_bytes=368, descriptor_bytes=48, first_offset=160;
    if (!field_camera::span(stage,first_offset+record_bytes) || ld16(stage+first_offset+4)!=1)
        return Edge::none;
    const auto first=stage+first_offset;
    if (mesh==first+16) return Edge::left;
    if (mesh<first+16 || (mesh-first-16)%record_bytes) return Edge::none;
    const auto last=(mesh-first-16)/record_bytes;
    if (last+1!=count || !field_camera::span(first,count*record_bytes)) return Edge::none;
    // The final record must close the same ordered type-50 panorama. A list
    // containing another material role, discontinuity, or band is ineligible.
    const auto source=ld32(first);
    if (!source || !field_camera::span(source,(last+1)*descriptor_bytes+4) ||
        ld32(source+(last+1)*descriptor_bytes)) return Edge::none;
    const auto coordinate=[](unsigned vertex,unsigned axis) {
        return std::bit_cast<float>(ld32(vertex+4*axis));
    };
    const auto reference=first+192;
    const auto top=coordinate(reference,1),bottom=coordinate(reference+32,1),depth=coordinate(reference,2);
    if (!(top<bottom) || !std::isfinite(top) || !std::isfinite(bottom) || !std::isfinite(depth))
        return Edge::none;
    auto right=coordinate(reference,0);
    for (unsigned index=0;index<=last;++index) {
        const auto record=first+index*record_bytes, descriptor=source+index*descriptor_bytes;
        if (ld32(record)!=descriptor || ld16(record+4)!=1 || ld8(record+352)!=4 ||
            !ld32(descriptor) || ld16(descriptor+12)!=50) return Edge::none;
        const auto a=record+192,b=a+16,c=a+32,d=a+48;
        const auto x=coordinate(a,0),next=coordinate(b,0);
        if (!std::isfinite(x) || !std::isfinite(next) || x!=right || !(x<next) ||
            coordinate(c,0)!=next || coordinate(d,0)!=x ||
            coordinate(a,1)!=top || coordinate(b,1)!=top ||
            coordinate(c,1)!=bottom || coordinate(d,1)!=bottom) return Edge::none;
        for (const auto vertex:{a,b,c,d})
            if (coordinate(vertex,2)!=depth || coordinate(vertex,3)!=1.f) return Edge::none;
        right=next;
    }
    return Edge::right;
}
} // namespace detail

namespace stage_environment {

inline constexpr unsigned layer_bytes=47216,record_bytes=368,roster_offset=160;
inline constexpr unsigned visual_floor_offset=0x67c90,decor_offset=0x73500;
inline constexpr unsigned source_globals=0x88000,layer_count_offset=25760;
inline constexpr unsigned max_layers=(visual_floor_offset-roster_offset)/layer_bytes;
inline constexpr unsigned layer_depth_switch=47336;
inline constexpr unsigned stage_tint=0xa7a778;

struct Placement {
    unsigned record{},descriptor{},material_row{};
    unsigned resident_run{};
    bool fixed{};
    scene_source::PanoramaEdge panorama{};
};
struct FrameState {
    detail::FieldPoseValue pose;
    detail::FloorPlanes planes{};
    unsigned plane_count{},tint{};

    FrameState(unsigned context,bool floor):pose(context),tint(ld32(stage_tint)) {
        if(floor) {
            pose.space=scene_source::WorldSpace::world;
            pose.model=field_camera::floor_pose.model;
            pose.anchor={0,0,0,1};
            pose.billboard={};
            plane_count=ld32(context+1152);
            planes=detail::floor_planes(plane_count,context+1024,context+1088,true);
        }
    }

    bool operator==(const FrameState &other) const {
        return pose.space==other.pose.space && pose.model==other.pose.model &&
            pose.anchor==other.pose.anchor && pose.billboard==other.pose.billboard &&
            planes==other.planes && plane_count==other.plane_count && tint==other.tint;
    }
};
struct DrawState {
    std::shared_ptr<const at1_geometry::WorldPlacementRoster> assets;
    std::shared_ptr<const at1_geometry::WorldPlacementRoster> draws;
    std::shared_ptr<at1_geometry::WorldResources::InputChange> inputs;
    std::optional<FrameState> state;
    std::optional<unsigned> last_palette_row;
    std::uint64_t texture_revision{},material_revision{};
};
struct Roster {
    unsigned owner{},base{},end{};
    std::vector<Placement> placements;
    std::map<std::tuple<unsigned,Role,unsigned>,DrawState> by_context;
};
struct MeshInput;
struct MaterialRowInput;
struct TextureInput;

class StageLists {
public:
    void clear() noexcept {
        rosters_.clear();
        stages_.clear();
    }

    void retire(unsigned stage) noexcept {
        if(auto it=stages_.find(stage);it!=stages_.end()) {
            for(auto base:it->second.bases)rosters_.erase(base);
            stages_.erase(it);
        }
    }

    void publish(unsigned stage) {
        constexpr unsigned layers_at=source_globals+layer_count_offset;
        if(!field_camera::span(stage,layers_at+4))
            throw std::runtime_error("Invalid stage environment storage");
        const auto layers=ld32(stage+layers_at);
        if(layers>max_layers)throw std::runtime_error("Invalid authored stage layer count");
        std::vector<Roster> imported;
        imported.reserve(layers+2u);
        for(unsigned i=0;i<layers;++i)
            imported.push_back(import(stage,stage+i*layer_bytes+roster_offset,RosterKind::layer));
        imported.push_back(import(stage,stage+visual_floor_offset,RosterKind::floor));
        imported.push_back(import(stage,stage+decor_offset,RosterKind::decor));
        retire(stage);
        auto &owner=stages_[stage];
        owner.depth_switches.reserve(layers);
        for(unsigned i=0;i<layers;++i)
            owner.depth_switches.push_back(ld32(stage+i*layer_bytes+layer_depth_switch));
        for(auto &roster:imported) {
            owner.bases.push_back(roster.base);
            rosters_.insert_or_assign(roster.base,std::move(roster));
        }
    }

    Roster *find(unsigned address) {
        auto it=rosters_.upper_bound(address);
        if(it==rosters_.begin())return nullptr;
        auto &roster=(--it)->second;
        return address<=roster.end && (address-roster.base)%record_bytes==0 ? &roster : nullptr;
    }

    [[nodiscard]] std::span<const unsigned> depth_switches(unsigned stage) const {
        const auto owner=stages_.find(stage);
        if(owner==stages_.end())
            throw std::runtime_error("Stage layer ownership is unavailable");
        return owner->second.depth_switches;
    }

    void state(state::Stream &stream) {
        stream.tag("stageenv");
        const auto count=stream.count(stages_.size());
        if(count>kRamSize/(source_globals+layer_count_offset+4))
            throw std::runtime_error("Invalid stage environment count");
        if(stream.saving()) {
            for(const auto &[base,owner]:stages_) {
                auto address=base;
                stream.pod(address);
            }
        } else {
            StageLists restored;
            for(unsigned i=0;i<count;++i) {
                unsigned address{};
                stream.pod(address);
                if(restored.stages_.contains(address))
                    throw std::runtime_error("Duplicate stage environment");
                restored.publish(address);
            }
            *this=std::move(restored);
        }
    }

private:
    enum class RosterKind { layer, floor, decor };

    static Roster import(unsigned stage,unsigned base,RosterKind kind) {
        // 1DC34C and 1DC650 give the field author 128 layer or floor records.
        // 1DC6A4 gives the shared battle decor 300. Once a roster is full,
        // the next word belongs to stage metadata written after expansion.
        constexpr unsigned layer_capacity=128,decor_capacity=300;
        static_assert(roster_offset+layer_capacity*record_bytes==47264);
        static_assert(visual_floor_offset+layer_capacity*record_bytes==0x73490);
        static_assert(decor_offset+decor_capacity*record_bytes==source_globals+25664);
        const auto capacity=kind==RosterKind::decor ? decor_capacity : layer_capacity;
        Roster roster;
        roster.owner=stage;roster.base=roster.end=base;
        while(roster.placements.size()<capacity) {
            if(!field_camera::span(roster.end,4))
                throw std::runtime_error("Invalid authored stage roster end");
            const auto descriptor=ld32(roster.end);
            if(!descriptor)break;
            if(!field_camera::span(roster.end,record_bytes))
                throw std::runtime_error("Invalid authored stage record");
            auto &item=roster.placements.emplace_back();
            item.record=roster.end;
            item.descriptor=descriptor;
            if(!field_camera::span(item.descriptor,32))
                throw std::runtime_error("Invalid authored stage descriptor");
            const auto shape=ld16(item.record+4);
            const auto type=ld16(item.descriptor+12);
            const auto index=std::int16_t(ld16(item.descriptor+8));
            item.fixed=kind!=RosterKind::floor && shape==2;
            if(index>=0)item.material_row=ld32(item.descriptor)+20u*index;
            roster.end+=record_bytes;
            if((type==50||type==51) && (shape==1||item.fixed) && field_camera::span(item.material_row,20)) {
                const auto mesh=item.record+16;
                const auto slot=std::int16_t(ld16(mesh+(item.fixed ? 144u : 340u)));
                if(slot>4 && !(ld16(item.material_row+14)&0x100u))item.resident_run=1;
            }
        }
        if(kind==RosterKind::layer && base==stage+roster_offset && !roster.placements.empty()) {
            const auto count=unsigned(roster.placements.size());
            auto &first=roster.placements.front(), &last=roster.placements.back();
            first.panorama=detail::authored_panorama_edge(stage,first.record+16,count);
            if(last.record!=first.record)
                last.panorama=detail::authored_panorama_edge(stage,last.record+16,count);
        }
        unsigned next=0;
        for(auto it=roster.placements.rbegin();it!=roster.placements.rend();++it) {
            next=it->resident_run ? next+1u : 0u;
            it->resident_run=next;
        }
        return roster;
    }

    struct Owner {
        std::vector<unsigned> bases,depth_switches;
    };
    std::map<unsigned,Owner> stages_;
    std::map<unsigned,Roster> rosters_;
};

inline StageLists stage_lists;
inline void retire_allocation(unsigned allocation) noexcept {
    // Every stage author receives the same embedded member of its battle owner.
    constexpr unsigned stage_offset=2480;
    const auto address=ram_address::offset(allocation);
    if(address<ram_address::kSize-stage_offset)stage_lists.retire(address+stage_offset);
}
inline void retire_source(unsigned stage) { stage_lists.retire(stage); }
inline void publish_source(unsigned stage) { stage_lists.publish(stage); }
inline void reset_source() noexcept { stage_lists.clear(); }
inline void source_state(state::Stream &stream) { stage_lists.state(stream); }
inline unsigned layer_count(unsigned stage) { return unsigned(stage_lists.depth_switches(stage).size()); }
inline unsigned depth_switch(unsigned stage,unsigned layer) {
    const auto thresholds=stage_lists.depth_switches(stage);
    if(layer>=thresholds.size())throw std::runtime_error("Invalid stage layer index");
    return thresholds[layer];
}
inline unsigned roster_end(unsigned address) {
    const auto *roster=stage_lists.find(address);
    return roster ? roster->end : 0u;
}
inline scene_source::PanoramaEdge edge(unsigned mesh) {
    if(!panorama_roster)return scene_source::PanoramaEdge::none;
    const auto *roster=stage_lists.find(panorama_roster);
    if(!roster || roster->base!=roster->owner+roster_offset ||
       mesh<roster->base+16 || mesh>=roster->end || (mesh-roster->base-16)%record_bytes)
        return scene_source::PanoramaEdge::none;
    return roster->placements[(mesh-roster->base-16)/record_bytes].panorama;
}

inline std::shared_ptr<const at1_geometry::WorldPlacementRoster>
bind_static_placements(std::span<const Placement> placements,Role role,unsigned context,
        const std::shared_ptr<at1_geometry::WorldResources::InputChange> &inputs,
        std::optional<unsigned> &last_palette_row) {
    auto draws=std::make_shared<at1_geometry::WorldPlacementRoster>();
    auto &resources=at1_geometry::world_resources;
    draws->reserve(placements.size());
    for(const auto &item:placements) {
        // A surface capture or additive bracket still executes at its
        // authored point in the ordered scene.
        if(ld16(item.material_row+14)&0x100u)return {};
        const auto record=item.record+16;
        const auto slot=std::int16_t(ld16(record+(item.fixed ? 144u : 340u)));
        if(slot<0 || slot==0 || detail::field_surface(slot))return {};
        const auto texture=at1_texture_manager::descriptors+unsigned(slot)*at1_texture_manager::stride;
        if(!field_camera::span(texture,at1_texture_manager::stride))return {};
        const auto palettes=ld16(texture+16);
        if(!at1_texture_manager::image_ready(texture) ||
           (palettes && (!at1_texture_manager::palette_ready(texture) ||
                        ld16(texture+304)!=ld16(texture+306))))return {};
        const auto ctx=ld8(record+(item.fixed ? 147u : 338u));
        if(ctx>1)throw std::runtime_error("Invalid stage material context");
        auto draw=std::make_shared<scene_source::WorldDraw>();
        draw->geometry=detail::direct_geometry(record,item.fixed);
        if(!draw->geometry)throw std::runtime_error("Invalid stage geometry");
        draw->resource=(0x46ull<<56)|(record+16);
        draw->instance=role==Role::floor ? (0x46ull<<56)|record :
            (0x46ull<<56)|(std::uint64_t(context&0x1ffffffu)<<25)|record;
        draw->lifetime=resources.lifetime(record+16);
        draw->source.version=scene_source::qmap_version;
        draw->source.kind=scene_source::qmap_quad;
        draw->prim=detail::field_primitive(item.fixed,ctx);
        draw->tint=ld32(item.descriptor+28);
        draw->tex0=ld64(texture+32);
        draw->image_source=at1_texture_manager::image_source(texture);
        draw->palette_source=at1_texture_manager::palette_source(texture,*draw->tex0);
        if(palettes>=2) {
            const auto row=unsigned(std::int8_t(ld8(record+(item.fixed ? 146u : 337u))));
            last_palette_row=row;
        }
        if(draw->palette_source && draw->palette_source.order==scene_source::PaletteSource::Order::linear) {
            if(!last_palette_row)return {};
            draw->palette_source.row=*last_palette_row&1023u;
        }
        if(role==Role::panorama)draw->panorama_edge=item.panorama;
        const auto bytes=item.fixed ? 148u : 352u;
        if(!resources.watch_input<MeshInput>(record,bytes,{{record+16,bytes-16}},inputs) ||
           !resources.watch_input<MaterialRowInput>(item.descriptor,32,{{item.descriptor+28,4}},inputs) ||
           !resources.watch_input<MaterialRowInput>(item.material_row,20,{{item.material_row+14,2}},inputs) ||
           !resources.watch_input<TextureInput>(texture+16,292,
               {{texture+16,2},{texture+32,8},{texture+304,4}},inputs))
            throw std::runtime_error("Invalid retained stage source");
        draws->push_back(std::move(draw));
    }
    return draws;
}

inline auto place_stage_assets(const at1_geometry::WorldPlacementRoster &assets,
        const FrameState &state,const scene_source::Camera &camera) {
    // A moving camera re-places the whole run. One immutable block owns every
    // draw of this frame state; each roster entry keeps its own address and
    // value while sharing that block's lifetime.
    auto storage=std::make_shared<std::vector<scene_source::WorldDraw>>();
    storage->reserve(assets.size());
    for(const auto &asset:assets) {
        auto &draw=storage->emplace_back(*asset);
        if(!draw.tint)draw.tint=state.tint;
        state.pose.apply(draw);
        draw.floor_planes=state.planes;
        draw.floor_plane_count=state.plane_count;
        if(!scene_source::valid(draw,&camera))throw std::runtime_error("Invalid stage placement");
    }
    auto placements=std::make_shared<at1_geometry::WorldPlacementRoster>();
    placements->reserve(storage->size());
    for(const auto &draw:*storage)placements->emplace_back(storage,&draw);
    return placements;
}

inline bool submit_placements(Cpu &c,unsigned context,Roster &roster,unsigned start,Role role) {
    const bool floor=role==Role::floor;
    if(!field_camera::span(context,1160) || (floor && !field_camera::floor_pose.context))
        throw std::runtime_error("Invalid stage source context");
    const auto *camera=field_camera::resolve_lease(context);
    if(!camera && floor)camera=field_camera::resolve_lease(field_camera::floor_pose.context);
    if(!camera)return false;
    auto &version=roster.by_context[{context,role,start}];
    const auto material=source_memory_revision::revision(ram_identity(),source_memory_revision::Proof::field_material);
    const auto texture=at1_tim2_transfer::descriptor_revision;
    if(!version.assets || !version.inputs || version.inputs->pending ||
       version.material_revision!=material || version.texture_revision!=texture) {
        static source_memory_revision::CachedCheck material_author;
        if(!material_author.matches(material,[]{return ld32(0x992a9c)==0x159f38 && ld32(0x992aa0)==0x159f38;}))
            throw std::runtime_error("Stage material author changed");
        auto inputs=std::make_shared<at1_geometry::WorldResources::InputChange>();
        std::optional<unsigned> palette;
        const auto placements=std::span(roster.placements).subspan(start,roster.placements[start].resident_run);
        auto assets=bind_static_placements(placements,role,context,inputs,palette);
        if(!assets)return false;
        version={std::move(assets),{},std::move(inputs),{},palette,texture,material};
    }
    const FrameState state(context,floor);
    if(!version.state || *version.state!=state) {
        version.draws=place_stage_assets(*version.assets,state,**camera);
        version.state=state;
    }
    constexpr auto clamp=at1_qmap_material::AddressMode::clamp_to_edge;
    if(!at1_qmap_material::sampler_matches(context,clamp))
        at1_qmap_material::set_sampler(c,context,clamp);
    const auto consumer=at1_geometry::world_placement_batch_submit.load(std::memory_order_acquire);
    if(!consumer || !consumer(c,ld32(context),version.draws,*camera,(*camera)->sample))
        throw std::runtime_error("Native stage placement batch failed");
    if(version.last_palette_row && ld32(0xc26534)!=*version.last_palette_row)
        st32(0xc26534,*version.last_palette_row);
    c.budget-=2;
    return true;
}

inline unsigned submit_run(Cpu &c,unsigned context,unsigned address,Role role) {
    auto *roster=stage_lists.find(address);
    if(!roster || address==roster->end)return 0;
    const auto start=(address-roster->base)/record_bytes;
    const auto count=roster->placements[start].resident_run;
    return count && submit_placements(c,context,*roster,start,role) ? count : 0;
}

inline bool submit(Cpu &c,unsigned address,Role role) {
    auto *roster=stage_lists.find(address);
    if(!roster || roster->base!=address)return false;
    const auto count=roster->placements.size();
    if(count && (roster->placements.front().resident_run!=count ||
                 !submit_placements(c,c.r[4].w[0],*roster,0,role)))return false;
    c.budget-=13;
    c.pc=c.r[31].w[0];
    return true;
}

} // namespace stage_environment

inline void render_field_direct(Cpu &c,unsigned pc,unsigned depth,FieldDirect flow) {
    auto &r=c.r;
    const auto saved=flow.frame==224 ? 192u : 96u;
    const auto handle_at=flow.fixed ? 144u : 340u;
    const auto palette_at=flow.fixed ? 146u : 337u;
    const auto slot=[&] {return std::int16_t(ld16(r[flow.data_reg].w[0]+handle_at));};
    const auto select_texture=[&](int index) {
        r[5].sd[0]=index;
        return detail::field_texture(c,r[5].w[0]);
    };
    const auto table=[&] {return select_texture(slot());};
    const auto surface=[&] {return detail::field_surface(slot());};
    if(pc==flow.entry) {
        set32(r[29],r[29].w[0]-flow.frame);
        const auto sp=r[29].w[0];
        st64(sp+saved,r[16].d[0]);st64(sp+saved+8,r[17].d[0]);
        if(flow.frame==224)st64(sp+saved+16,r[18].d[0]);
        st64(sp+saved+(flow.frame==224 ? 24 : 16),r[31].d[0]);
        st32(sp,r[4].w[0]);
        r[flow.data_reg].d[0]=r[5].d[0];
        set32(r[flow.display_reg],ld32(r[4].w[0]));
        // The mesh is resolved once, at submit, where its placement witness
        // also admits a resumed continuation after RAM replacement.
        const auto record=r[flow.data_reg].w[0];
        const auto edge=flow.entry==decor_fan.entry ? stage_environment::edge(record) :
            scene_source::PanoramaEdge::none;
        st32(sp+4,unsigned(edge));
        c.budget-=10;goto material;
    }
    if(pc==flow.clut)goto texture;
    if(pc==flow.untextured)goto palette;
    if(pc==flow.palette)goto submit;
    if(pc==flow.flush)goto submit;
    if(pc==flow.finish)goto finish;
    if(pc==flow.restore)goto restore;
    bad_entry(c,pc);return;
material:
    if(surface())goto submit;
    if(ld16(table()+16)>=2) {
        r[4].d[0]=r[flow.display_reg].d[0];
        r[5].sd[0]=std::int8_t(ld8(r[flow.data_reg].w[0]+palette_at));
        if(!detail::invoke(c,0x10e194,flow.clut,depth))return;
    }
texture: {
        if(surface())goto submit;
        const auto resource=table();
        if(!at1_texture_manager::image_ready(resource)) {
            r[4].d[0]=r[flow.display_reg].d[0];
            if(!detail::invoke(c,0x10cbd4,flow.untextured,depth))return;
        }
    }
palette: {
        if(surface())goto submit;
        const auto resource=table();
        if(ld16(resource+16) && (!at1_texture_manager::palette_ready(resource) || ld16(resource+304)!=ld16(resource+306))) {
            r[4].d[0]=r[flow.display_reg].d[0];
            if(!detail::invoke(c,0x10cd80,flow.palette,depth))return;
        }
    }
submit: {
        const auto sp=r[29].w[0],record=r[flow.data_reg].w[0],context=ld32(sp);
        const auto *camera=field_camera::resolve_lease(context);
        if(!camera)throw std::runtime_error("Environment source camera is not published");
        if(!field_camera::span(record,flow.fixed ? 148u : 352u))
            throw std::runtime_error("Invalid authored environment mesh");
        auto &resources=at1_geometry::world_resources;
        const auto key=(std::uint64_t(flow.fixed)<<32)|context;
        auto [placement,lifetime]=resources.get_attachment<detail::FieldPlacement>(record+16,key);
        if(!placement) {
            // A continuation can resume after RAM replacement, when no
            // host resource exists for the original entry's mesh yet.
            if(!detail::direct_geometry(record,flow.fixed))
                throw std::runtime_error("Invalid authored environment mesh");
            const auto created=resources.get_attachment<detail::FieldPlacement>(record+16,key);
            placement=created.first;lifetime=created.second;
        }
        if(!placement)throw std::runtime_error("Invalid environment placement resource");
        detail::refresh_field_placement(*placement,lifetime,record,context,flow.fixed,
            static_cast<scene_source::PanoramaEdge>(ld32(sp+4)),**camera);
        if(!detail::field_surface(placement->slot))
            (void)select_texture(placement->slot); // Preserve the guest result of the descriptor multiply.
        const auto consumer=at1_geometry::world_placement_submit.load(std::memory_order_acquire);
        if(!consumer || !consumer(c,r[flow.display_reg].w[0],placement->source,*camera,detail::field_placement_batch))
            throw std::runtime_error("Environment native scene submission failed");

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
        if(slot>=2 && slot<=4) {pc=0x157c00;continue;}
        const auto texture=detail::field_texture(c,slot);c.r[5].sd[0]=slot;c.budget-=10;
        if(ld16(texture+16)<2) {pc=0x157b34;continue;}
        c.r[5].sd[0]=static_cast<std::int8_t>(ld8(c.r[22].w[0]+337));c.r[4].d[0]=c.r[21].d[0];c.budget-=3;
        if(!detail::invoke(c,0x10e194,0x157b30,depth)) return;
        pc=0x157b30;continue;
    }
    case 0x157b30:
        c.r[5].sd[0]=static_cast<std::int16_t>(ld16(c.r[22].w[0]+340));c.budget-=1;pc=0x157b34;continue;
    case 0x157b34: {
        const auto slot=std::int16_t(ld16(c.r[22].w[0]+340));
        if(slot>=2 && slot<=4) {pc=0x157c00;continue;}
        const auto texture=detail::field_texture(c,c.r[5].w[0]);c.r[4].d[0]=c.r[21].d[0];c.budget-=8;
        if(!at1_texture_manager::image_ready(texture)) {pc=0x157b68;continue;}
        pc=0x157b74;continue;
    }
    case 0x157b68:
        c.budget-=2;if(!detail::invoke(c,0x10cbd4,0x157b70,depth)) return;pc=0x157b70;continue;
    case 0x157b70: c.r[4].d[0]=c.r[21].d[0];c.budget-=1;pc=0x157b74;continue;
    case 0x157b74: {
        c.r[5].sd[0]=static_cast<std::int16_t>(ld16(c.r[22].w[0]+340));
        if(c.r[5].sd[0]>=2 && c.r[5].sd[0]<=4) {pc=0x157c00;continue;}
        const auto texture=detail::field_texture(c,c.r[5].w[0]);set32(c.r[13],texture);
        c.r[15].d[0]=c.r[20].d[0]|32768u;c.budget-=9;
        if(!ld16(texture+16)) {pc=0x157bc0;continue;}
        c.budget-=3;if(!at1_texture_manager::palette_ready(texture)) {pc=0x157bb4;continue;}
        c.budget-=4;if(ld16(texture+304)==ld16(texture+306)) {pc=0x157bc0;continue;}
        pc=0x157bb4;continue;
    }
    case 0x157bb4:
        c.budget-=2;if(!detail::invoke(c,0x10cd80,0x157bbc,depth)) return;pc=0x157bbc;continue;
    case 0x157bbc: c.r[15].d[0]=c.r[20].d[0]|32768u;c.budget-=1;pc=0x157bc0;continue;
    case 0x157bc0:
        pc=0x157c00;continue;
    case 0x157c00: {
        const auto record=c.r[22].w[0];
        auto draw=detail::floor_draw(c,record);
        const auto slot=static_cast<std::int16_t>(ld16(record+340));
        const auto context=ld8(record+338);
        if(context>1)throw std::runtime_error("Native floor has invalid material context");
        if(slot>=2 && slot<=4)at1_capture_source::texture(draw,unsigned(slot),context);
        else {
            const auto texture=detail::field_texture(c,slot);
            if(slot<0 || !field_camera::span(texture,320))
                throw std::runtime_error("Invalid floor texture descriptor");
            draw.tex0=ld64(texture+32);
            draw.image_source=at1_texture_manager::image_source(static_cast<unsigned>(texture));
            draw.palette_source=at1_texture_manager::palette_source(texture,*draw.tex0);
        }
        draw.prim=detail::field_primitive(false,context);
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
