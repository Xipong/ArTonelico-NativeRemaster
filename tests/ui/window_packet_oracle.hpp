#pragma once
// Decode the shipping 48-byte image ABI independently of its encoder. CPU
// material probes keep asserting source pixels and geometry after transport.
#include "at1_window_ui.hpp"
#include <stdexcept>

namespace window_packet_oracle {
inline at1::window_ui::ImageQuad image(const at1::window_ui::Packet &packet,std::size_t index) {
    namespace ui=at1::window_ui;
    const auto &draw=packet.draws.at(index);
    if(!(draw.side&0x80000000u))throw std::runtime_error("expected an encoded window image");
    ui::ImageQuad result;
    result.bounds={draw.left,draw.top,draw.right,draw.bottom};
    result.width=draw.side&0x0fffffffu;result.height=draw.reserved;
    result.rgba=draw.rgba;
    result.sampling=draw.side&0x40000000u?ui::ImageSampling::nearest:ui::ImageSampling::area;
    const auto anchor=(draw.side>>28)&3u;
    if(anchor>2)throw std::runtime_error("invalid encoded image anchor");
    result.hud_anchor=anchor==0?at1::ui_layout::Anchor::right:
        anchor==1?at1::ui_layout::Anchor::center:at1::ui_layout::Anchor::left;
    result.source_uv=at1::ui_coordinates::RectD{draw.u0,draw.v0,draw.u1,draw.v1};
    const auto words=std::size_t(result.width)*result.height;
    if(draw.offset>packet.atlas.size() || words>packet.atlas.size()-draw.offset)
        throw std::runtime_error("encoded image exceeds retained atlas");
    result.pixels.reserve(words);
    for(std::size_t i=0;i<words;++i)result.pixels.push_back(packet.atlas[draw.offset+i]);
    return result;
}
inline at1::window_ui::Canvas canvas(const at1::window_ui::Packet &packet) {
    at1::window_ui::Canvas result;
    result.space=packet.space;result.frame=packet.frame;result.owner_epoch=packet.owner_epoch;
    result.layer=packet.layer;result.authored_hud_base=packet.authored_hud_base;
    result.encounter_base_draws=packet.encounter_base_draws;
    for(std::size_t i=0;i<packet.draws.size();++i)result.images.push_back(image(packet,i));
    return result;
}
} // namespace window_packet_oracle
