#include "at1/effect_projection.hpp"

#include "../runtime/include/ps2/vu.hpp" // source-precision arithmetic on local values

#include <algorithm>
#include <bit>
#include <cmath>

namespace at1::effect_projection {
namespace {

namespace fp = ps2::fp;
namespace vu = ps2::vu;

bool outside(const Point &a, const Point &b) noexcept {
    constexpr auto left=1728*16, right=(1728+640)*16;
    constexpr auto top=1824*16, bottom=(1824+448)*16;
    return std::max(a.x16,b.x16)<left || std::min(a.x16,b.x16)>=right ||
           std::max(a.y16,b.y16)<top || std::min(a.y16,b.y16)>=bottom;
}

std::optional<Point> project_point(ps2::Vu0Regs &v, const Corner &p, LaneState *state) noexcept {
    // 0x158000 ITOF0, then the uninterruptible VU block in 0x158758.
    const Words local{fp::from_fixed(p.x,0),fp::from_fixed(p.y,0),fp::from_fixed(p.z,0),fp::kOne};
    v.vf[4]=std::bit_cast<ps2::Reg128>(local);
    v.status=0;
    vu::mulabc4<0>(v,15,20,local[0]);
    vu::maddabc4<0>(v,15,21,local[1]);
    vu::maddabc4<0>(v,15,22,local[2]);
    vu::maddbc4<0>(v,15,5,23,local[3]);
    const auto w=v.vf[5].w[3];
    vu::div(v,fp::kOne,w);
    if ((v.status&0x20) || (w&fp::kSign)) return std::nullopt;
    vu::mulbc4<1>(v,14,5,5,v.q);
    vu::ftoi4(v,15,6,5,4);
    vu::ftoi4(v,3,6,5,0);
    // VFT0I4 on XY, VFT0I0 on Z. The original can emit a 32-bit Z; a
    // replacement using the witnessed Z16S target must not silently wrap it.
    const auto sx=v.vf[6].sw[0], sy=v.vf[6].sw[1], sz=v.vf[6].sw[2];
    const auto fits = [](std::int32_t v) { return v >= 0 && v <= 65535; };
    if (!fits(sx) || !fits(sy) || !fits(sz)) return std::nullopt;
    if (state) *state={local,std::bit_cast<Words>(v.acc),std::bit_cast<Words>(v.vf[5]),
                      std::bit_cast<Words>(v.vf[6]),v.q,v.mac,v.status};
    return Point{static_cast<std::uint16_t>(sx), static_cast<std::uint16_t>(sy), static_cast<std::uint16_t>(sz)};
}

} // namespace

std::optional<Projector> Projector::prepare(const Source &source) noexcept {
    // 0x17be64 / 0x17c27c take the independent direct 2D branch. Neither
    // M21B live window used this branch; it is deliberately not substituted.
    if (!(source.actor_flags & 0x20) || !source.matrix) return std::nullopt;
    Projector projector;
    for (unsigned i = 0; i != 4; ++i) {
        for (unsigned j = 0; j != 4; ++j) {
            const float coefficient = (*source.matrix)[i][j];
            if (!std::isfinite(coefficient)) return std::nullopt;
            projector.registers_.vf[20+i].w[j] = std::bit_cast<std::uint32_t>(coefficient);
        }
    }
    return projector;
}

std::optional<Strip> Projector::project(const std::array<Corner,2> &diagonal, StripState *state) noexcept {
    const auto a=project_point(registers_,diagonal[0],state ? &(*state)[0] : nullptr);
    const auto b=project_point(registers_,diagonal[1],state ? &(*state)[1] : nullptr);
    if (!a || !b || a->z != b->z) return std::nullopt;
    // 0x1587d8..0x158844: each of the four screen half-planes needs
    // at least one corner inside. Intersecting strips are emitted intact.
    return Strip{{*a,*b},outside(*a,*b)};
}

std::optional<Quad> Projector::project_quad(const std::array<Corner,4> &corners, QuadState *state) noexcept {
    Quad result;
    QuadState completed;
    for (unsigned i=0;i<corners.size();++i) {
        const auto point=project_point(registers_,corners[i],state ? &completed.corners[i] : nullptr);
        if (!point) return {};
        result.corners[i]=*point;
        ++completed.completed;
        if (outside(*point,*point)) {
            result.culled=true;
            break;
        }
    }
    if (state) *state=completed;
    return result;
}

std::optional<Strip> project(const Source &source, const std::array<Corner,2> &diagonal, StripState *state) noexcept {
    auto prepared=Projector::prepare(source);
    return prepared ? prepared->project(diagonal,state) : std::nullopt;
}

std::array<float, 4> Paint::factors() const noexcept {
    return {rgba[0]/128.f, rgba[1]/128.f, rgba[2]/128.f, rgba[3]/128.f};
}

std::optional<Paint> paint(std::uint32_t rgba, std::uint8_t blend) noexcept {
    // Blend selector table at retail 0x94b1e0: 1 -> 0x44, 3 -> 0x48.
    if (blend != 1 && blend != 3) return std::nullopt;
    return Paint{{static_cast<std::uint8_t>(rgba), static_cast<std::uint8_t>(rgba >> 8),
                  static_cast<std::uint8_t>(rgba >> 16), static_cast<std::uint8_t>(rgba >> 24)},
                 blend == 1 ? Blend::source_over : Blend::additive};
}

} // namespace at1::effect_projection
