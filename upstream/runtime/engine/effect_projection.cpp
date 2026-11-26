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

std::optional<Point> project_words(ps2::Vu0Regs &v, const Words &local, LaneState *state) noexcept {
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

std::optional<Point> project_point(ps2::Vu0Regs &v, const Corner &p, LaneState *state) noexcept {
    // 0x158000 ITOF0, then the uninterruptible VU block in 0x158758.
    return project_words(v,{fp::from_fixed(p.x,0),fp::from_fixed(p.y,0),
                           fp::from_fixed(p.z,0),fp::kOne},state);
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

std::optional<Point> Projector::project_unclipped(const Corner &point) noexcept {
    return project_point(registers_,point,nullptr);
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

std::optional<Quad> Projector::project_hse(const std::array<FloatCorner,4> &corners,unsigned count) noexcept {
    if (count!=2 && count!=4) return {};
    Quad result;
    for (unsigned i=0;i<count;++i) {
        const auto &p=corners[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return {};
        const auto point=project_words(registers_,{std::bit_cast<std::uint32_t>(p.x),
            std::bit_cast<std::uint32_t>(p.y),std::bit_cast<std::uint32_t>(p.z),fp::kOne},nullptr);
        if (!point) return {};
        result.corners[i]=*point;
    }
    auto bounds=result.corners[0];
    auto far=bounds;
    for (unsigned i=1;i<count;++i) {
        bounds.x16=std::min(bounds.x16,result.corners[i].x16);
        bounds.y16=std::min(bounds.y16,result.corners[i].y16);
        far.x16=std::max(far.x16,result.corners[i].x16);
        far.y16=std::max(far.y16,result.corners[i].y16);
    }
    result.culled=outside(bounds,far);
    if (count==2) {
        const auto a=result.corners[0],b=result.corners[1];
        // GS sprites take constant Z from the second vertex. The source's
        // two-point projection can have different depths at its diagonals.
        result.corners={{{a.x16,a.y16,b.z},{b.x16,a.y16,b.z},
                         {a.x16,b.y16,b.z},{b.x16,b.y16,b.z}}};
    }
    return result;
}

std::optional<Matrix> scale_hse_matrix(const Matrix &matrix,float x,float y) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    ps2::Vu0Regs v{};
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
        if (!std::isfinite(matrix[col][row])) return {};
        v.vf[4+col].w[row]=std::bit_cast<std::uint32_t>(matrix[col][row]);
    }
    const std::array<Words,4> scale{{{std::bit_cast<std::uint32_t>(x),0,0,0},
        {0,std::bit_cast<std::uint32_t>(y),0,0},{0,0,fp::kOne,0},{0,0,0,fp::kOne}}};
    Matrix result;
    for (unsigned col=0;col<4;++col) {
        const auto &s=scale[col];
        vu::mulabc4<0>(v,15,4,s[0]);
        vu::maddabc4<0>(v,15,5,s[1]);
        vu::maddabc4<0>(v,15,6,s[2]);
        vu::maddbc4<1>(v,15,9,7,s[3]);
        for (unsigned row=0;row<4;++row) {
            const auto value=std::bit_cast<float>(v.vf[9].w[row]);
            if (!std::isfinite(value)) return {};
            result[col][row]=value;
        }
    }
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
