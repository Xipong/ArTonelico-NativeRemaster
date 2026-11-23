#pragma once

#include "../../../engine/include/at1/scene_transport.hpp"
#include "gif.hpp"
#include <array>
#include <cstring>

namespace ps2::gs::battle_particle_ordered {
namespace transport = ::at1::scene_transport;
constexpr unsigned bank_qwc=512, primitive_qwc=11;
constexpr std::uint64_t header=0xa0ba400000008001ULL, registers=0xffffff4343434316ULL;
constexpr auto without_kick=registers|0x0000008080808000ULL;

// Permit a full dense source interval in flight without raising the renderer's
// existing authored-op budget. Original GIF is the fallback on either limit.
constexpr unsigned max_pending=192;
inline transport::WorkPool<max_pending> pending;

// Original GIF bytes are in the queue, not in the pool. A refused or unknown
// lease can never lose the ordinary command stream. A zero-QWC carrier only
// retires a lease refused by the VU; the original went through the hold FIFO.
struct Trailer {
    transport::Ticket ticket;
    std::uint64_t marker=0x3130304c43545042ULL;
};
static_assert(std::is_trivially_copyable_v<Trailer> && sizeof(Trailer)==24);
inline bool extent(int path,unsigned qwc,unsigned bytes) noexcept {
    return path==3 && qwc<=bank_qwc && bytes==qwc*16+sizeof(Trailer);
}
inline std::optional<Trailer> trailer(int path,const std::uint8_t *data,unsigned qwc,unsigned bytes) noexcept {
    if (!extent(path,qwc,bytes)) return {};
    Trailer m;
    std::memcpy(&m,data+16*qwc,sizeof m);
    return m.marker==Trailer{}.marker ? std::optional(m) : std::nullopt;
}
inline void retire(Trailer m) noexcept {
    (void)pending.consume(m.ticket,{},[](const auto &) noexcept {});
}

// Defined on the GIF producer so the EE and VU share the real PATH3 frontier.
bool offer(transport::Stamp stamp,::at1::effect_author::Group &&group,
           std::span<const std::uint8_t> original);

// Render owner only. Both ends of this range are EOP boundaries. An accepted
// replacement is already recorded before we can suppress any raster kick.
template<class Draw>
void render(Trailer m,const std::uint8_t *data,unsigned qwc,transport::Stamp stamp,Draw &&draw) {
    if (!qwc || qwc%primitive_qwc || !stamp || !gif::native_ui_render_ready()) {
        retire(m);
        if (qwc) gif::render(3,data,qwc);
        return;
    }
    bool accepted=false;
    (void)pending.consume(m.ticket,stamp,[&](const auto &item) {
        if (item.group.passes.size()==qwc/primitive_qwc) accepted=draw(item.group,qwc/primitive_qwc);
    });
    if (!accepted) return gif::render(3,data,qwc);
    std::array<std::uint8_t,bank_qwc*16> state_only;
    std::memcpy(state_only.data(),data,16*qwc);
    // Set ADC on the four original packed XYZF2 writes. Preserve the GIF
    // descriptors and every other lane, including PRIM, UV and TEX0/CLD.
    for (unsigned i=0;i<qwc;i+=primitive_qwc)
        for (unsigned j=4;j<=10;j+=2) state_only[16*(i+j)+13]|=0x80u;
    gif::render(3,state_only.data(),qwc);
}
}
