#pragma once
// Native HUD composition owner. Source adapters authenticate their inputs;
// this owner encodes each image when it arrives and retains complete packets
// for the compositor. It has no guest addresses or source-packet state.
#include "at1_window_ui.hpp"
#include <new>
#include <utility>

namespace at1::ui_canvas {
struct Frame {
    ui_coordinates::CanvasSpace space;
    std::uint64_t number{}, epoch{};
};

class Hud {
    window_ui::Packet pending_;
public:
    const window_ui::Packet &pending() const noexcept {return pending_;}
    void reset() noexcept {pending_={};} // Render reset owns the displayed slot.

    bool prepend_authored(const window_ui::Canvas &base,window_ui::Submit submit) {
        if(!submit || !base.authored_hud_base ||
           base.space.display!=window_ui::display())return false;
        const bool same=pending_.frame==base.frame && pending_.owner_epoch==base.owner_epoch;
        if((same && (pending_.space!=base.space || pending_.authored_hud_base)) ||
           (pending_.owner_epoch==base.owner_epoch && pending_.frame>base.frame))return false;
        try {
            // A field base precedes overlays even when it arrives after them.
            window_ui::Packet next;
            if(!window_ui::encode(base,next))return false;
            if(same) {
                if(next.draws.size()+pending_.draws.size()>256 ||
                   next.atlas.size()+pending_.atlas.size()>4*1024*1024)return false;
                const auto offset=unsigned(next.atlas.size());
                next.draws.reserve(next.draws.size()+pending_.draws.size());
                next.atlas.append(pending_.atlas);
                for(auto draw:pending_.draws) {draw.offset+=offset;next.draws.push_back(draw);}
            }
            if(!submit(next))return false;
            pending_=std::move(next);return true;
        } catch(const std::bad_alloc &) {return false;}
    }

    // Encoding retains the immutable pixel owner. A producer which reuses its
    // image detaches on write; no previous image is revisited on an append.
    bool append(const Frame &frame,const window_ui::ImageQuad &image,window_ui::Submit submit) {
        if(!submit || !frame.number || !frame.epoch || !ui_coordinates::valid(frame.space) ||
           frame.space.display!=window_ui::display())return false;
        if(pending_.frame && frame.epoch==pending_.owner_epoch && frame.number<pending_.frame)return false;
        if(pending_.authored_hud_base && pending_.frame==frame.number &&
           pending_.owner_epoch==frame.epoch && pending_.space!=frame.space)return false;
        const bool continuation=pending_.frame==frame.number && pending_.owner_epoch==frame.epoch &&
                                pending_.space==frame.space;
        if(!window_ui::valid_image(image,frame.space,window_ui::Layer::hud) ||
           image.pixels.size()+(continuation?pending_.atlas.size():0)>4*1024*1024 ||
           (continuation && pending_.draws.size()>=256))return false;
        try {
            if(!continuation) {
                window_ui::Packet next;
                next.space=frame.space;next.frame=frame.number;next.owner_epoch=frame.epoch;
                next.layer=window_ui::Layer::hud;window_ui::append_image(next,image);
                if(!submit(next))return false;
                pending_=std::move(next);return true;
            }
            window_ui::append_image(pending_,image);
            const auto rollback=[&]() noexcept {
                pending_.draws.pop_back();pending_.atlas.pop_back();
            };
            try {
                if(submit(pending_))return true;
            } catch (...) {rollback();throw;}
            rollback();return false;
        } catch(const std::bad_alloc &) {return false;}
    }
};
} // namespace at1::ui_canvas
