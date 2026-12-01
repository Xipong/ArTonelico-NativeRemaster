#pragma once
#include "at1_dialogue_scene.hpp"
#include <algorithm>

namespace at1::dialogue_scene::actor_anchor {
struct Invocation {
    std::uint64_t timeline{}, source{}, generation{}, serial{};
    std::uint32_t slot{}, draw_stack{}, context{};
    bool operator==(const Invocation &) const = default;
    explicit operator bool() const {
        return timeline && source && generation && serial && slot && draw_stack && context;
    }
};
struct StockAnchor {
    int anchor{}, subanchor{}, actor_x{}, centered_x{}, stock_x{}, content_w{}, pad{};
};
struct Canonical {
    Rect rigid; // Body, name, frame and corners. The independent actor tip follows.
    Rect tip;
    int author_x{}, raster_x{}, tip_offset{}, smoothing_x{}, smoothing_velocity{};
    int descriptor_dx{}; // Original style-selected list origin field, after stock tail authoring.
};
struct Plan {
    Rect rigid, tip;
    int body_dx{}, tip_dx{};
};

inline int position(StockAnchor value,int left,int right) {
    const int radius=value.content_w/2, size=value.content_w+2*value.pad;
    const int preferred=value.centered_x+(value.subanchor==2 ? radius : value.subanchor==3 ? -radius : 0);
    return std::clamp(std::min(std::max(preferred,left),right-size),
                      value.centered_x-radius,value.centered_x+radius);
}
inline int local_tip(StockAnchor value,int root) {
    return std::clamp(value.actor_x-root-12,value.pad-5,value.content_w-5);
}
inline bool stock_matches(StockAnchor value) {
    return (value.anchor==6 || value.anchor==7) && value.subanchor>=1 && value.subanchor<=3 &&
        value.actor_x>=-4096 && value.actor_x<=4096 && value.content_w>0 && value.content_w<=640 &&
        value.pad>=0 && value.pad<=64 && value.pad<=value.content_w &&
        value.centered_x==value.actor_x-value.content_w/2-value.pad &&
        value.stock_x==position(value,16,624);
}
inline bool inside(Rect rect,int left,int right) {
    return left<=rect.left && rect.left<rect.right && rect.right<=right &&
        0<=rect.top && rect.top<rect.bottom && rect.bottom<=ui_coordinates::source::height;
}
inline Rect translated(Rect rect,int dx) {
    rect.left+=dx;
    rect.right+=dx;
    return rect;
}

inline std::optional<Plan> take_plan(StockAnchor anchor,Canonical original,float scale) {
    using ui_coordinates::source::width;
    if (!stock_matches(anchor) || !(scale>0.f && scale<camera::classic_x_scale) ||
        original.descriptor_dx < -width || original.descriptor_dx > width ||
        original.author_x!=anchor.stock_x+original.descriptor_dx ||
        original.smoothing_x!=anchor.stock_x || original.smoothing_velocity ||
        original.raster_x<0 || original.raster_x>=width || !inside(original.rigid,edge_margin,width-edge_margin) ||
        !inside(original.tip,edge_margin,width-edge_margin) ||
        original.rigid.left>original.raster_x || original.rigid.right<original.raster_x+anchor.content_w+2*anchor.pad ||
        original.tip_offset!=local_tip(anchor,original.smoothing_x) ||
        original.tip.left!=original.raster_x+original.tip_offset ||
        original.tip.right-original.tip.left!=39 || original.tip.bottom-original.tip.top!=43) return {};
    const auto min_x=camera::unproject_x(0,width,scale),max_x=camera::unproject_x(width,width,scale);
    if (min_x<-(1<<20) || max_x>(1<<20))return {};
    const int left=int(std::ceil(min_x));
    const int right=int(std::floor(max_x));
    const int target=position(anchor,left+16,right-16);
    if (target==anchor.stock_x)return {};
    const int body_dx=std::clamp(target+original.descriptor_dx-original.raster_x,
        left+edge_margin-original.rigid.left,right-edge_margin-original.rigid.right);
    const int tip_dx=body_dx+local_tip(anchor,original.raster_x+body_dx-original.descriptor_dx)-original.tip_offset;
    const auto rigid=translated(original.rigid,body_dx);
    const auto tip=translated(original.tip,tip_dx);
    if (!body_dx || !inside(tip,left+edge_margin,right-edge_margin))return {};
    return Plan{rigid,tip,body_dx,tip_dx};
}

// The native source writer supplies the current list owner and completed tip
// bounds. Matching artwork or coordinates from another record cannot borrow it.
inline constexpr std::uint32_t actor_tip_record=0x4177b0+7*48;
inline constexpr std::uint32_t actor_tip_resource=0x410d54;
struct RecordOwner {
    std::uint32_t list_stack{},context{},record{},resource{};
    std::uint32_t wrapper_return{},draw_return{};
    std::uint16_t image{},palette{},kind{};
};
struct TipBounds {std::uint32_t x0{},y0{},x1{},y1{};}; // source 12.4 positions
class SourceInvocation {
    Invocation id_{};
    std::optional<StockAnchor> anchor_;
    std::optional<Plan> plan_;
    std::optional<Rect> original_tip_;
    bool owns(Invocation id) const {return id_ && id_==id;}
    bool record_owner(RecordOwner r) const {
        return r.list_stack<=UINT32_MAX-64 && r.list_stack+64==id_.draw_stack && r.context==id_.context &&
            r.wrapper_return==0x11907c && r.draw_return==0x1401ec &&
            r.record==actor_tip_record && r.resource==actor_tip_resource && !r.image && !r.palette && !r.kind;
    }
public:
    void revoke(){*this={};}
    void begin(Invocation id){revoke();if(id)id_=id;}
    bool observe_stock(Invocation id,StockAnchor value){
        if(!owns(id))return false;
        if(anchor_ || plan_ || !stock_matches(value)){revoke();return false;}
        anchor_=value;return true;
    }
    std::optional<Plan> prepare(Invocation id,Canonical original,float scale){
        if(!owns(id))return {};
        const auto anchor=std::exchange(anchor_,{});
        if(!anchor || !(plan_=take_plan(*anchor,original,scale))){revoke();return {};}
        original_tip_=original.tip;return plan_;
    }
    std::optional<Plan> complete(Invocation id,RecordOwner owner,TipBounds bounds){
        if(!owns(id) || !plan_ || owner.record!=actor_tip_record)return {};
        const auto tip=*original_tip_;
        const auto plan=*plan_;
        const bool current_owner=record_owner(owner);
        revoke();
        if(!current_owner || bounds.x0!=unsigned((tip.left+1728)*16) ||
           bounds.y0!=unsigned((tip.top+1824)*16) || bounds.x1!=unsigned((tip.right+1728)*16) ||
           bounds.y1!=unsigned((tip.bottom+1824)*16))return {};
        return plan;
    }
};
} // namespace at1::dialogue_scene::actor_anchor
