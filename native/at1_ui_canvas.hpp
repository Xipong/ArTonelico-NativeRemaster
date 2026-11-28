#pragma once
// Native HUD composition owner. Source adapters authenticate their inputs;
// this owner retains ordered, value-owned images until the renderer accepts
// a complete candidate. It has no guest addresses or source-packet state.
#include "at1_window_ui.hpp"
#include <new>
#include <type_traits>
#include <utility>

namespace at1::ui_canvas {
struct Frame {
    ui_coordinates::CanvasSpace space;
    std::uint64_t number{}, epoch{};
};

class Hud {
    window_ui::Canvas pending_;
public:
    const window_ui::Canvas &pending() const noexcept {return pending_;}
    void reset() noexcept {pending_={};} // Render reset owns the displayed slot.

    bool prepend_authored(const window_ui::Canvas &base,window_ui::Submit submit) {
        if(!submit || !base.authored_hud_base || !window_ui::valid(base) ||
           base.space.display!=window_ui::display())return false;
        const bool same=pending_.frame==base.frame && pending_.owner_epoch==base.owner_epoch;
        if((same && (pending_.space!=base.space || pending_.authored_hud_base)) ||
           (pending_.owner_epoch==base.owner_epoch && pending_.frame>base.frame))return false;
        try {
            // A field base precedes overlays even when it arrives after them.
            auto next=base;
            if(!same) {
                if(!submit(next))return false; // base already validated above
                pending_=std::move(next);return true;
            }
            // Only this render-owned candidate borrows the former accumulator.
            // The submitter builds its own packet; it never retains ImageQuad
            // references. Reserve first so moving the owned pixels cannot throw.
            static_assert(std::is_nothrow_move_constructible_v<window_ui::ImageQuad> &&
                          std::is_nothrow_move_assignable_v<window_ui::ImageQuad>);
            const auto base_count=next.images.size();
            next.images.reserve(base_count+pending_.images.size());
            for(auto &image:pending_.images)next.images.push_back(std::move(image));
            const auto restore=[&]() noexcept {
                for(std::size_t i=0;i<pending_.images.size();++i)
                    pending_.images[i]=std::move(next.images[base_count+i]);
            };
            try {
                if(window_ui::valid(next) && submit(next)) {
                    pending_=std::move(next);return true;
                }
            } catch (...) {restore();throw;}
            restore();return false;
        } catch(const std::bad_alloc &) {return false;}
    }

    // The caller may transfer fresh pixels, or retain an lvalue while the
    // accumulator owns its copy. Neither case changes the submit transaction.
    template<class Image> requires std::is_same_v<std::remove_cvref_t<Image>,window_ui::ImageQuad>
    bool append(const Frame &frame,Image &&image,window_ui::Submit submit) {
        if(!submit || !frame.number || !frame.epoch || !ui_coordinates::valid(frame.space) ||
           frame.space.display!=window_ui::display())return false;
        if(pending_.frame && frame.epoch==pending_.owner_epoch && frame.number<pending_.frame)return false;
        if(pending_.authored_hud_base && pending_.frame==frame.number &&
           pending_.owner_epoch==frame.epoch && pending_.space!=frame.space)return false;
        const bool continuation=pending_.frame==frame.number && pending_.owner_epoch==frame.epoch &&
                                pending_.space==frame.space;
        if(continuation && pending_.images.size()>=256)return false;
        try {
            if(!continuation) {
                window_ui::Canvas next;
                next.space=frame.space;next.frame=frame.number;next.owner_epoch=frame.epoch;
                next.layer=window_ui::Layer::hud;next.images.push_back(std::forward<Image>(image));
                if(!window_ui::valid(next) || !submit(next))return false;
                pending_=std::move(next);return true;
            }
            // No deep copy of all previously accepted images is needed. Both
            // refusal and a throwing renderer leave the last receipt intact.
            pending_.images.push_back(std::forward<Image>(image));
            try {
                if(window_ui::valid(pending_) && submit(pending_))return true;
            } catch (...) {
                pending_.images.pop_back();throw;
            }
            pending_.images.pop_back();return false;
        } catch(const std::bad_alloc &) {return false;}
    }
};
} // namespace at1::ui_canvas
