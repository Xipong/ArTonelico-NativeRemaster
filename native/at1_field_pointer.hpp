#pragma once
#include "at1_camera_projection.hpp"
#include "at1_presented_history.hpp"
#include "at1_field_floor_picker.hpp"
#include "at1_source_ram_view.hpp"
#include "at1_pointer.hpp"
#include "ps2/cpu.hpp"
#include "native_input_geometry.hpp"
#include <array>
#include <algorithm>
#include <optional>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace ps2::at1_field_pointer {
inline constexpr std::uint32_t actor=0xd0ad50, grid=::at1::field_grid::kActiveField, camera_slot=0xd10dd0;
inline constexpr std::uint32_t begin_pc=0x1c0eb4, drive_pc=0x1c1548, sweep_pc=0x1c15a4,
    camera_pc=0x199758, draw_done_pc=0x198fe0;
struct Site { std::uint32_t pc, word; };
inline constexpr Site sites[]={{begin_pc,0x27bdff90u},{drive_pc,0x0282a025u},{sweep_pc,0x262f0560u},
                             {camera_pc,0xd9f60020u},{draw_done_pc,0x0c041ad4u}};
using View=::at1::source_ui::SourceRamView;
using Ram=View;
using Position=std::array<float,3>;
using Matrix=std::array<float,16>;
struct Area {
    std::uint64_t generation{};
    bool operator==(const Area&)const=default;
    explicit operator bool()const{return generation!=0;}
};
inline Area area(Ram ram){
    if(!View(ram).range(actor,1600))return {};
    auto& owner=::at1::field_grid::collision_owner();
    return owner.field(ram,grid) ? Area{owner.generation()} : Area{};
}
inline Position position(Ram ram,std::uint32_t p){
    const View r(ram);
    return {std::bit_cast<float>(r.u32(p)),std::bit_cast<float>(r.u32(p+4)),std::bit_cast<float>(r.u32(p+8))};
}
inline bool finite(const Position& p){
    return std::isfinite(p[0])&&std::isfinite(p[1])&&std::isfinite(p[2]);
}
inline bool begin_owner(const Cpu&c,Ram ram){
    const View r(ram);
    const auto sp=c.r[29].w[0];
    // Only ordinary exploration loop, NOT the other update/draw callers used
    // while original scripts, special areas or transitions own the same actor.
    return c.r[4].w[0]==actor&&c.r[5].w[0]==grid&&c.r[31].w[0]==0x199130u&&
        !(sp&15)&&r.range(sp,16)&&r.u32(sp+8)==0x198f60u&&area(ram);
}
inline bool motion_owner(const Cpu&c,Ram ram,std::uint32_t entry_stack,std::uint32_t expected_ra){
    const View r(ram);
    const auto sp=c.r[29].w[0];
    return c.r[17].w[0]==actor&&c.r[19].w[0]==grid&&c.r[31].w[0]==expected_ra&&
        std::uint64_t(sp)+112==entry_stack&&r.range(sp,128)&&
        r.u32(sp+104)==0x199130u&&r.u32(sp+120)==0x198f60u;
}
inline bool manual(const Cpu&c,Ram ram){
    const View r(ram);
    // At 1C1548, $v0 already reports the original 1C1988 stick/D-pad
    // decision. Raw axes need not be exactly centered for that decision to
    // be neutral; don't discard a click on drift inside its dead zone.
    if(c.r[2].d[0]||c.r[20].d[0]||!r.range(0xadea28u,12))return true;
    return at1_pointer::pad_activity(r.u32(0xadea30u),r.u32(0xadea28u));
}
struct Image {
    std::uint64_t frame{}, viewport{};
    Area area{};
    std::uint32_t camera{};
    bool wide{};
    std::uint64_t camera_identity{},camera_generation{};
};
struct CameraSample {
    std::uint32_t camera{};
    Matrix matrix;
};
inline bool camera_capture(const Cpu&c,Ram ram,CameraSample& out,const Matrix *qualified=nullptr){
    const View r(ram);
    const auto sp=c.r[29].w[0],context=r.u32(camera_slot);
    if(!context||(context&15)||!r.range(context,1024)||!r.range(sp,48)||
       r.u32(sp+32)!=draw_done_pc||c.r[14].w[0]!=context||
       std::uint64_t(context)+208!=c.r[15].w[0])return false;
    for(unsigned i=0;i<16;++i){
        out.matrix[i]=qualified ? (*qualified)[i] : std::bit_cast<float>(r.u32(context+960+4*i));
        if(!std::isfinite(out.matrix[i]))return false;
    }
    // Retail orthographic rooms use a positive constant clip W.
    if(out.matrix[3]==0&&out.matrix[7]==0&&out.matrix[11]==0&&out.matrix[15]<=0)return false;
    out.camera=context;
    return true;
}
inline unsigned facing(double dx,double dz){
    // Same eight world-facing codes as original D-pad branch and analogue
    // angle buckets in 1c1988. No D-pad bits are generated or written.
    constexpr double axis=0.414213562373095;
    const auto x=std::abs(dx),z=std::abs(dz);
    if(x<=axis*z)return dz>0?0x20u:0x60u;
    if(z<=axis*x)return dx>0?0x40u:0x80u;
    if(dx>0)return dz>0?0x30u:0x50u;
    return dz>0?0x10u:0x70u;
}
inline double distance(const Position&a,const Position&b){
    return std::hypot(double(a[0])-b[0],double(a[2])-b[2]);
}
class Walk {
    static constexpr double arrival_radius=.15;
public:
    void reset(){*this={};}
    // Every failed/missed/foreign update clears a pending goal. Consecutive
    // successful ordinary update calls retain the same area's current goal.
    bool tick(Area next,std::uint64_t frame,std::uint32_t stack){
        if(!next||!frame||!stack)return false;
        if(last_==frame){reset();return false;}
        // Never resume an interrupted sweep or an update which skipped control.
        if(attempt_ || !accepted_)stop();
        if(area_!=next||!last_||last_+1!=frame){reset();area_=next;}
        last_=frame;stack_=stack;picture_={};drawn_=false;accepted_=false;
        return true;
    }
    bool eligible(Ram ram,std::uint64_t frame) const{
        return last_&&frame>=last_&&frame-last_<=1&&area_==area(ram);
    }
    bool on_source_frame(Ram ram,std::uint64_t frame) const{
        return frame&&last_==frame&&area_==area(ram);
    }
    std::uint32_t stack()const{return stack_;}
    void capture(const Cpu&c,Ram ram,std::uint64_t frame,std::uint64_t viewport,bool wide,
                 const Matrix *qualified=nullptr,const desktop_input::VisualCamera &source={}){
        picture_={};drawn_=false;
        if(!on_source_frame(ram,frame)||!viewport)return;
        CameraSample sample;
        if(!camera_capture(c,ram,sample,qualified))return;
        // Only the displayed camera supplies the matrix used for picking.
        picture_={frame,viewport,area_,sample.camera,wide,source.identity,source.generation};
        capture_sp_=c.r[29].w[0];
    }
    void draw_done(const Cpu&c,Ram ram,std::uint64_t frame){
        if(!picture_.frame||drawn_)return;
        drawn_=c.r[31].w[0]==draw_done_pc&&std::uint64_t(capture_sp_)+48==c.r[29].w[0]&&
               picture_.frame==frame&&matches(picture_,ram);
        if(!drawn_)picture_={};
    }
    Image collected(Ram ram,std::uint64_t frame)const{
        return drawn_&&picture_.frame==frame&&matches(picture_,ram)?picture_:Image{};
    }
    bool matches(const Image&i,Ram ram)const{
        return i.frame&&i.area==area_&&i.area==area(ram)&&i.camera==View(ram).u32(camera_slot);
    }
    void remember(const Image& image){history_.remember(image);}
    // A displayed picture with no valid camera retires input to the old
    // image, not the current field update or the next camera collection.
    void revoke_picture(){history_.clear();stop();}
    void stop(){goal_.reset();attempt_=false;}
    // The marker follows only a step accepted by the original collision owner.
    // Never draw a queued click, an unresolved sweep or the prior tick's route.
    const Position *destination() const {
        return goal_ && accepted_ && !attempt_ ? &*goal_ : nullptr;
    }
    bool click(Ram ram,std::uint64_t event_image,std::uint64_t viewport,bool wide,int x,int y,
               const desktop_input::VisualCamera &camera){
        stop(); // a new click, including an unwalkable click, supersedes a goal
        const auto* image=history_.find([&](const Image&v){
            return v.frame==event_image&&v.viewport==viewport&&v.wide==wide&&matches(v,ram);
        });
        // The host timestamps the click and captures the camera that was on
        // screen. Its render sample can follow the EE camera capture within
        // the same picture. The retained source authenticates room and camera.
        if(!image||last_<image->frame)return false;
        if(!camera || camera.identity!=image->camera_identity || camera.generation!=image->camera_generation ||
           std::uint32_t(camera.identity>>32)!=image->camera)return false;
        const auto* field=::at1::field_grid::collision_owner().field(ram,grid);
        if(!field)return false;
        const auto p=position(ram,actor+96);
        // A displayed visual state has one real camera. Invert that matrix;
        // the EE sample only authenticates map, owner and camera generation.
        goal_=::at1::field_grid::pick(*field,camera.matrix,x,y,camera.x_scale,p);
        return goal_.has_value();
    }
    template<class WriteByte>
    bool drive(Cpu&c,Ram ram,std::uint64_t frame,WriteByte write){
        if(accepted_||!on_source_frame(ram,frame)||!motion_owner(c,ram,stack_,drive_pc))return false;
        accepted_=true;
        if(manual(c,ram)||!goal_){stop();return false;}
        const auto sp=c.r[29].w[0];
        const auto p=position(ram,actor+96),candidate=position(ram,sp);
        if(!finite(p)||!finite(*goal_)||!finite(candidate)||candidate[0]!=p[0]||candidate[2]!=p[2]){
            stop();return false;
        }
        const double dx=double((*goal_)[0])-p[0],dz=double((*goal_)[2])-p[2];
        const double d=std::sqrt(dx*dx+dz*dz);
        if(d<arrival_radius){stop();return false;}
        // Developer design decision: the player chooses a straight heading.
        // No pathfinding or automatic detours. The original collision sweep
        // can slide the actor or stop progress, and the player can retarget.
        constexpr double run_step=12.;
        const double scale=std::min(1.0,run_step/d);
        const auto direction=facing(dx,dz);
        const auto raw_flags=View(ram).u32(actor+416);
        const auto flags=(raw_flags&~0xfeu)|4u|direction;
        const auto x=std::bit_cast<std::uint32_t>(static_cast<float>(p[0]+dx*scale));
        const auto z=std::bit_cast<std::uint32_t>(static_cast<float>(p[2]+dz*scale));
        // Byte writes are explicit little-endian and touch only candidate X/Z
        // and low motion/facing byte; never pos+96 or controller globals.
        for(unsigned k=0;k<4;++k){write(sp+k,std::uint8_t(x>>(8*k)));write(sp+8+k,std::uint8_t(z>>(8*k)));}
        write(actor+416,std::uint8_t(flags));
        c.r[2].d[0]=1;
        attempt_=true;attempt_distance_=d;
        return true;
    }
    bool drive(Cpu&c,std::span<std::uint8_t> ram,std::uint64_t frame){
        return drive(c,View(ram),frame,[ram](unsigned at,std::uint8_t byte){ram[at]=byte;});
    }
    void after_sweep(const Cpu&c,Ram ram,std::uint64_t frame){
        if(!attempt_)return;
        attempt_=false;
        if(!goal_||!on_source_frame(ram,frame)||!motion_owner(c,ram,stack_,sweep_pc)){stop();return;}
        const auto p=position(ram,actor+96);
        const auto remaining=distance(*goal_,p);
        if(!finite(p)||remaining<arrival_radius||remaining+.02>=attempt_distance_)stop();
    }
private:
    Area area_{};
    std::uint64_t last_{};
    std::uint32_t stack_{},capture_sp_{};
    bool accepted_{},attempt_{};
    double attempt_distance_{};
    std::optional<Position> goal_;
    Image picture_{};
    bool drawn_{};
    ::at1::input::PresentedHistory<Image,4> history_{};
};
} // namespace ps2::at1_field_pointer
