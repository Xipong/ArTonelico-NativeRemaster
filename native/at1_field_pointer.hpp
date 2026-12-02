#pragma once
#include "at1_camera_projection.hpp"
#include "at1_presented_history.hpp"
#include "at1_field_floor_picker.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <algorithm>
#include <optional>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace ps2::at1_field_pointer {
inline constexpr std::uint32_t actor=0xd0ad50, grid=0xd088a0, camera_slot=0xd10dd0;
inline constexpr std::uint32_t begin_pc=0x1c0eb4, drive_pc=0x1c1548, sweep_pc=0x1c15a4,
    camera_pc=0x199758, draw_done_pc=0x198fe0;
struct Site { std::uint32_t pc, word; };
inline constexpr Site sites[]={{begin_pc,0x27bdff90u},{drive_pc,0x0282a025u},{sweep_pc,0x262f0560u},
                             {camera_pc,0xd9f60020u},{draw_done_pc,0x0c041ad4u}};
using Ram=std::span<const std::uint8_t>;
using View=::at1::source_ui::SourceRamView;
using Position=std::array<float,3>;
using Matrix=std::array<float,16>;
struct Area {
    std::uint32_t cells{}, header{};
    bool operator==(const Area&)const=default;
    explicit operator bool()const{return cells!=0;}
};
inline Area area(Ram ram){
    const View r(ram);
    if(!r.range(grid,16)||!r.range(actor,1600))return {};
    const auto header=r.u32(grid), cells=r.u32(grid+12);
    const unsigned width=(header>>16)&255u,height=header>>24;
    if((header&0xffffu)==0xffffu||!width||!height||!cells||!r.range(cells,8u*width*height))return {};
    return {cells,header};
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
    // The retail held latch includes 0xffff0000 when all buttons are released.
    const auto held=r.u32(0xadea28u);
    return (held&&held!=0xffff0000u)||r.u32(0xadea30u);
}
struct Image {
    std::uint64_t frame{}, viewport{};
    Area area{};
    std::uint32_t camera{};
    bool wide{};
    Matrix matrix{};
    float x_scale = ::at1::camera::classic_x_scale;
    unsigned playout_ticks{};
};
inline bool camera_capture(const Cpu&c,Ram ram,Image& out,const Matrix *qualified=nullptr){
    const View r(ram);
    const auto sp=c.r[29].w[0],context=r.u32(camera_slot);
    if(!context||(context&15)||!r.range(context,1024)||!r.range(sp,48)||
       r.u32(sp+32)!=draw_done_pc||c.r[14].w[0]!=context||
       std::uint64_t(context)+208!=c.r[15].w[0])return false;
    for(unsigned i=0;i<16;++i){
        out.matrix[i]=qualified ? (*qualified)[i] : std::bit_cast<float>(r.u32(context+960+4*i));
        if(!std::isfinite(out.matrix[i]))return false;
    }
    // Clip W must depend on world position in the qualified perspective path.
    if(out.matrix[3]==0&&out.matrix[7]==0&&out.matrix[11]==0)return false;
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
public:
    void reset(){*this={};}
    // Every failed/missed/foreign update clears a pending goal. Consecutive
    // successful ordinary update calls retain the same area's current goal.
    bool tick(Area next,std::uint64_t frame,std::uint32_t stack){
        if(!next||!frame||!stack)return false;
        if(last_==frame){reset();return false;}
        if(attempt_)stop(); // no unpaired movement across an interrupted original sweep
        if(area_!=next||!last_||last_+1!=frame){reset();area_=next;}
        last_=frame;stack_=stack;capture_={};collected_={};accepted_=false;
        return true;
    }
    bool eligible(Ram ram,std::uint64_t frame) const{
        return last_&&frame>=last_&&frame-last_<=1&&area_==area(ram);
    }
    bool on_source_frame(Ram ram,std::uint64_t frame) const{
        return frame&&last_==frame&&area_==area(ram);
    }
    std::uint32_t stack()const{return stack_;}
    void capture(const Cpu&c,Ram ram,std::uint64_t frame,std::uint64_t viewport,bool wide,const Matrix *qualified=nullptr){
        capture_={};collected_={};
        if(!on_source_frame(ram,frame)||!viewport)return;
        Image image{frame,viewport,area_,0,wide,{},
                    wide ? ::at1::camera::active_x_scale() : ::at1::camera::classic_x_scale};
        if(camera_capture(c,ram,image,qualified)){capture_=image;capture_sp_=c.r[29].w[0];}
    }
    void draw_done(const Cpu&c,Ram ram,std::uint64_t frame){
        if(c.r[31].w[0]==draw_done_pc&&std::uint64_t(capture_sp_)+48==c.r[29].w[0]&&
           capture_.frame==frame&&matches(capture_,ram))collected_=capture_;
        capture_={};
    }
    Image collected(Ram ram,std::uint64_t frame)const{
        return collected_.frame==frame&&matches(collected_,ram)?collected_:Image{};
    }
    bool matches(const Image&i,Ram ram)const{
        return i.frame&&i.area==area_&&i.area==area(ram)&&i.camera==View(ram).u32(camera_slot);
    }
    void remember(const Image& image){history_.remember(image);}
    // A displayed picture with no valid camera retires input to the old
    // image, not the current field update or the next camera collection.
    void revoke_picture(){history_.clear();stop();}
    void stop(){goal_={};attempt_=false;attempt_distance_=0;expires_=0;}
    bool click(Ram ram,std::uint64_t event_image,std::uint64_t viewport,bool wide,int x,int y,
               std::uint64_t world_left_frame=0){
        stop(); // a new click, including an unwalkable click, supersedes a goal
        if(x<0||x>=65536||y<0||y>=65536)return false;
        const auto image_at=[&](std::uint64_t frame) {
            return history_.find([&](const Image&v){
                return v.frame==frame&&v.viewport==viewport&&v.wide==wide&&matches(v,ram);
            });
        };
        const auto* image=image_at(event_image);
        if(!image||last_<image->frame||last_-image->frame>3+image->playout_ticks)return false;
        const auto p=position(ram,actor+96);
        if(!finite(p))return false;
        const double sx=double(x)*640/65536,sy=double(y)*448/65536;
        const int gy=static_cast<int>(std::lround(16*(1824+sy)));
        const auto pick=[&](const Image& picture) {
            // Invert the chart captured with the picture's own projection.
            const int gx=static_cast<int>(std::lround(16*(1728+::at1::camera::unproject_x(sx,640,picture.x_scale))));
            return ::at1::field_grid::pick(ram,grid,picture.matrix,gx,gy,p);
        };
        auto destination=pick(*image);
        if(world_left_frame) {
            // A mixed picture has no single camera. Both authenticated
            // endpoint rays must agree on a nearby destination and floor.
            const auto* left=image_at(world_left_frame);
            if(!left || !destination || world_left_frame>=event_image ||
               last_-left->frame>3+left->playout_ticks)return false;
            const auto prior=pick(*left);
            if(!prior || distance(*prior,*destination)>::at1::field_grid::kCellSize/4 ||
               std::abs((*prior)[1]-(*destination)[1])>::at1::field_grid::kHeightUnit/2)return false;
        }
        goal_=destination;
        if(goal_)expires_=last_+180;
        return goal_.has_value();
    }
    bool drive(Cpu&c,std::span<std::uint8_t> ram,std::uint64_t frame){
        if(accepted_||!on_source_frame(ram,frame)||!motion_owner(c,ram,stack_,drive_pc))return false;
        accepted_=true;
        if(manual(c,ram)||!goal_||frame>expires_){stop();return false;}
        const auto sp=c.r[29].w[0];
        const auto p=position(ram,actor+96),candidate=position(ram,sp);
        if(!finite(p)||!finite(*goal_)||!finite(candidate)||candidate[0]!=p[0]||candidate[2]!=p[2]){
            stop();return false;
        }
        const double d=distance(*goal_,p);
        if(d<.15){stop();return false;}
        // Match the stock full D-pad's cardinal speed (6) and diagonal
        // speed (5 * 0.707 * sqrt(2)), capped by remaining distance.
        // Original collision owns the position commit and Y coordinate.
        const double dx=double((*goal_)[0])-p[0],dz=double((*goal_)[2])-p[2];
        const auto direction=facing(dx,dz);
        const double speed=(direction&0x10u)?(5.0*.707*1.414213562373095):6.0;
        const double scale=std::min(1.0,speed/d);
        const auto raw_flags=View(ram).u32(actor+416);
        const auto flags=(raw_flags&~0xfeu)|4u|direction;
        const auto x=std::bit_cast<std::uint32_t>(static_cast<float>(p[0]+dx*scale));
        const auto z=std::bit_cast<std::uint32_t>(static_cast<float>(p[2]+dz*scale));
        // Byte writes are explicit little-endian and touch only candidate X/Z
        // and low motion/facing byte; never pos+96 or controller globals.
        for(unsigned k=0;k<4;++k){ram[sp+k]=x>>(8*k);ram[sp+8+k]=z>>(8*k);}
        ram[actor+416]=flags&255u;
        c.r[2].d[0]=1;
        attempt_=true;attempt_distance_=d;
        return true;
    }
    void after_sweep(const Cpu&c,Ram ram,std::uint64_t frame){
        if(!attempt_)return;
        attempt_=false;
        if(!goal_||!on_source_frame(ram,frame)||!motion_owner(c,ram,stack_,sweep_pc)){stop();return;}
        const auto p=position(ram,actor+96);
        if(!finite(p)||distance(*goal_,p)+.02>=attempt_distance_)stop();
    }
private:
    Area area_{};
    std::uint64_t last_{},expires_{};
    std::uint32_t stack_{},capture_sp_{};
    bool accepted_{},attempt_{};
    double attempt_distance_{};
    std::optional<Position> goal_;
    Image capture_{},collected_{};
    ::at1::input::PresentedHistory<Image,4> history_{};
};
} // namespace ps2::at1_field_pointer
