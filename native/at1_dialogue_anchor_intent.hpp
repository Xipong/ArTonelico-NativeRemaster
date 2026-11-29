#pragma once
#include "at1_dialogue_scene.hpp"
#include <algorithm>
#include "ps2/scratch_revision.hpp"
#include <array>
#include <cstring>
#include <span>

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

// Normal list traversal owns this source span. Same material, UV and even
// identical packet bytes from another record do not authenticate provenance.
inline constexpr std::uint32_t actor_tip_record=0x4177b0+7*48;
inline constexpr std::uint32_t actor_tip_resource=0x410d54;
inline constexpr std::size_t packed_bytes=5*16;
struct RecordCursor {
    std::uint32_t list_stack{}, context{}, record{}, resource{}, base{}, cursor{}, pending{};
    std::uint32_t wrapper_return{}, draw_return{};
    std::uint16_t image{}, palette{}, kind{};
};
struct Proof {
    Invocation invocation;
    Plan placement;
    std::uint32_t base{}, byte_offset{};
    std::array<std::uint8_t,packed_bytes> packet{};
};

class SourceInvocation {
    Invocation id_{};
    std::optional<StockAnchor> anchor_;
    std::optional<Plan> plan_;
    std::optional<Rect> original_tip_;
    std::optional<RecordCursor> pending_;
    std::optional<Proof> proof_;
    bool seen_tip_{};

    bool owns(Invocation id) const { return id_ && id_==id; }
    bool record_owner(RecordCursor r) const {
        return r.list_stack<=UINT32_MAX-64 && r.list_stack+64==id_.draw_stack && r.context==id_.context &&
            r.wrapper_return==0x11907c && r.draw_return==0x1401ec &&
            r.record==actor_tip_record && r.resource==actor_tip_resource && !r.image && !r.palette && !r.kind;
    }
public:
    void revoke() { *this={}; }
    void begin(Invocation id) { revoke(); if(id)id_=id; }

    bool observe_stock(Invocation id,StockAnchor value) {
        if (!owns(id))return false;
        if (anchor_ || plan_ || !stock_matches(value)) {revoke();return false;}
        anchor_=value;
        return true;
    }
    std::optional<Plan> prepare(Invocation id,Canonical original,float scale) {
        if (!owns(id))return {};
        const auto anchor=std::exchange(anchor_,{});
        if (!anchor || !(plan_=take_plan(*anchor,original,scale))) {revoke();return {};}
        original_tip_=original.tip;
        return plan_;
    }
    void before_record(Invocation id,RecordCursor r) {
        if (!owns(id) || !plan_ || r.record!=actor_tip_record)return;
        if (seen_tip_ || !record_owner(r) || !r.base || (r.base&15u) || r.pending>=507 ||
            std::uint64_t(r.cursor)!=std::uint64_t(r.base)+16u*r.pending) {revoke();return;}
        seen_tip_=true;
        pending_=r;
    }
    bool after_record(Invocation id,RecordCursor r,std::span<const std::uint8_t> ram,
                      std::uint32_t mapped_base=0) {
        if (!owns(id) || !plan_ || r.record!=actor_tip_record)return false;
        const auto first=std::exchange(pending_,{});
        if (!first || !record_owner(r) || r.base!=first->base ||
            std::uint64_t(r.cursor)!=std::uint64_t(first->cursor)+packed_bytes ||
            r.pending!=first->pending+5 || first->cursor<mapped_base || r.cursor-mapped_base>ram.size()) {revoke();return false;}

        ps2::scratch_revision::before_access(ram.data(),first->cursor-mapped_base,packed_bytes);
        const auto packet=ram.subspan(first->cursor-mapped_base,packed_bytes);
        const auto read=[&](unsigned at,unsigned size) {
            std::uint64_t value=0;
            for (unsigned i=0;i<size;++i)value|=std::uint64_t(packet[at+i])<<(8*i);
            return value;
        };
        const auto tip=*original_tip_;
        if (read(0,8)!=0x8400000000008001ull || read(8,8)!=0x00000000f5353160ull || read(16,8)!=342 ||
            read(48,2)!=unsigned((tip.left+1728)*16) || read(50,2)!=unsigned((tip.top+1824)*16) ||
            read(64,2)!=unsigned((tip.right+1728)*16) || read(66,2)!=unsigned((tip.bottom+1824)*16)) {
            revoke();
            return false;
        }
        proof_={id,*plan_,first->base,first->cursor-first->base,{}};
        std::copy(packet.begin(),packet.end(),proof_->packet.begin());
        return true;
    }
    std::optional<Proof> take(Invocation id) {
        if (!owns(id))return {};
        auto value=proof_;
        revoke();
        return value;
    }
};
} // namespace at1::dialogue_scene::actor_anchor
