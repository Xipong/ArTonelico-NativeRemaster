#include "at1/hse_geometry.hpp"

// Canonical numeric operations of the source author; this header is pure
// arithmetic and has no machine state, renderer, or resource dependencies.
#include "../runtime/include/ps2/fpu.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace at1::hse_geometry {
namespace {
namespace fp = ps2::fp;
using Word = std::int32_t;
using Wide = std::int64_t;
using Bits = std::uint32_t;

constexpr unsigned max_parts = 127; // authored group count is signed 8-bit
constexpr unsigned atlas_size = hse_source::IndexedImage::width;
constexpr Bits radians_per_unit = 0x3ac90fd8; // retail ELF 0xa76e10

struct SourceMath {
    Bits status{};
    static Bits from_int(Word value) noexcept { return fp::cvt_s_w(static_cast<Bits>(value)); }
    static bool to_int(Bits value, Word &out) noexcept {
        if (fp::exponent(value) >= 158) return false; // reject saturation
        out = std::bit_cast<Word>(fp::cvt_w_s(value));
        return true;
    }
    Bits add(Bits a, Bits b) noexcept { return fp::ee::add(status, a, b); }
    Bits sub(Bits a, Bits b) noexcept { return fp::ee::sub(status, a, b); }
    Bits mul(Bits a, Bits b) noexcept { return fp::ee::mul(status, a, b); }
    Bits madd(Bits acc, Bits a, Bits b) noexcept { return fp::ee::madd(status, acc, a, b); }
};

struct Axis {
    Wide center, half;
};

// 0x12651c..0x126694: round the authored origin displacement and extent
// separately before adding the cel offset and calculating the scaled half-size.
bool axis(SourceMath &m, int pos, int extent, int cel_offset, float actor_scale,
          int part_scale, Axis &out) noexcept {
    Word delta = pos - 128;
    Word size = extent;
    if (actor_scale != 1.0f) {
        const auto scale = std::bit_cast<Bits>(actor_scale);
        if (!m.to_int(m.mul(m.from_int(delta), scale), delta) ||
            !m.to_int(m.mul(m.from_int(size), scale), size)) return false;
    }
    const Wide product = Wide{size} * 16 * part_scale;
    if (!std::in_range<Word>(product)) return false;
    out = {(Wide{delta} + cel_offset) * 16 + Wide{size} * 8, product / 8192};
    return std::in_range<Word>(out.center);
}

// Endpoint bias is intentional even though this is not a rasterizer. At the
// upper image boundary the forward endpoint must stay within the UV domain.
std::array<std::uint16_t, 2> uv(unsigned first, unsigned size, bool flip) noexcept {
    const auto end = first + size;
    if (flip) return {static_cast<std::uint16_t>(end * 16 - 1),
                      static_cast<std::uint16_t>(first ? first * 16 - 1 : 0)};
    return {static_cast<std::uint16_t>(first * 16 + 1),
            static_cast<std::uint16_t>(end * 16 + (end < atlas_size))};
}

bool angle(SourceMath &m, Trig trig, int units, Bits &sine, Bits &cosine) noexcept {
    if (!trig.sample) return false;
    // The author calls the original functions at 0x3caf60 (sin) and
    // 0x3cae98 (cos) with this rounded angle, including a quarter-turn bias.
    const auto sample = trig.sample(trig.context, std::bit_cast<float>(
        m.mul(m.from_int(units + 1024), radians_per_unit)));
    if (!sample || !(std::abs(sample->sin) <= 1) || !(std::abs(sample->cos) <= 1)) return false;
    sine = std::bit_cast<Bits>(sample->sin);
    cosine = std::bit_cast<Bits>(sample->cos);
    return true;
}

struct Angles {
    struct Sample {
        int units{};
        Bits sine{}, cosine{};
        bool ready{};

        bool get(SourceMath &m, Trig trig, int requested, Bits &sn, Bits &cs) noexcept {
            if (!ready || units != requested) {
                if (!angle(m, trig, requested, sine, cosine)) return false;
                units = requested;
                ready = true;
            }
            sn = sine;
            cs = cosine;
            return true;
        }
    } actor, part;
};

bool part_instance(SourceMath &m, const hse_source::Pose &pose, const hse_source::Part &part,
               const Transform &tr, Trig trig, Angles &angles, Instance &out) noexcept {
    if (!part.width || !part.height || part.u + part.width > atlas_size ||
        part.v + part.height > atlas_size || part.image > 32767) return false;
    Axis x{}, y{};
    if (!axis(m, part.x, part.width, pose.x, tr.x_scale, part.x_scale, x) ||
        !axis(m, part.y, part.height, pose.y, tr.y_scale, part.y_scale, y)) return false;
    if (tr.flip_x) x.center = -x.center;
    if (tr.flip_y) y.center = -y.center;

    const int combined = part.rotation + tr.rotation;
    // 0x126694: the positive last step of a turn also takes the axis path.
    const bool rotated = combined % 4096 != 0 && combined % 4096 != 4095;
    const auto u = uv(part.u, part.width, bool(part.flags & 1) != (!rotated && tr.flip_x));
    const auto v = uv(part.v, part.height, bool(part.flags & 2) != (!rotated && tr.flip_y));
    out.uv16={u[0],v[0],u[1],v[1]};

    if (!rotated) {
        const Wide cx = tr.origin.x16 + x.center;
        const Wide cy = tr.origin.y16 + y.center + 8; // half-pixel bias in the axis branch only
        if (!std::in_range<Word>(cx-x.half) || !std::in_range<Word>(cx+x.half) ||
            !std::in_range<Word>(cy-y.half) || !std::in_range<Word>(cy+y.half)) return false;
        out.x={float(cx),float(x.half),0,0};out.y={float(cy),0,float(y.half),0};
        out.axis={static_cast<Word>(cx),static_cast<Word>(cy),static_cast<Word>(x.half),static_cast<Word>(y.half)};
        out.quantize=false;
        return true;
    }

    // 0x126c54..0x126d60 rotates the center by actor angle only. It then
    // rotates the local corners by actor angle plus the mirrored part angle.
    if (!std::in_range<Word>(x.center) || !std::in_range<Word>(-x.center) ||
        !std::in_range<Word>(y.center)) return false;
    Bits sine{}, cosine{};
    if (!angles.actor.get(m, trig, tr.rotation, sine, cosine)) return false;
    const auto yc = m.from_int(static_cast<Word>(y.center));
    Word rx{}, ry{};
    if (!m.to_int(m.madd(m.mul(m.from_int(static_cast<Word>(x.center)), sine), yc, cosine), rx) ||
        !m.to_int(m.madd(m.mul(m.from_int(static_cast<Word>(-x.center)), cosine), yc, sine), ry)) return false;
    const Wide cx = Wide{tr.origin.x16} + rx, cy = Wide{tr.origin.y16} + ry;
    if (!std::in_range<Word>(cx) || !std::in_range<Word>(cy)) return false;
    const int rotation = tr.rotation + (tr.flip_x != tr.flip_y ? -int(part.rotation) : int(part.rotation));
    auto &local = rotation == tr.rotation ? angles.actor : angles.part;
    if (!local.get(m, trig, rotation, sine, cosine)) return false;
    if (tr.flip_x) x.half = -x.half;
    if (tr.flip_y) y.half = -y.half;

    // Products are author parameters, independent of the resident unit
    // corners. Keep exact EE coefficients; the shader retains the two source
    // additions and final truncation rather than using a fused affine dot.
    const auto xh=m.from_int(static_cast<Word>(x.half)),yh=m.from_int(static_cast<Word>(y.half));
    const auto real=[](Bits value){return std::bit_cast<float>(value);};
    out.x={float(cx),real(m.mul(xh,sine)),real(m.mul(yh,cosine)),0};
    out.y={float(cy),real(m.mul(xh,cosine)) * -1.f,real(m.mul(yh,sine)),0};
    out.quantize=true;
    return true;
}
} // namespace

std::optional<Instance> instance(const hse_source::Pose &pose,const hse_source::Part &part,
                                 const Transform &transform,Trig trig) noexcept {
    if (!std::isnormal(transform.x_scale) || !std::isnormal(transform.y_scale)) return {};
    SourceMath math;Angles angles;Instance out;
    if (!part_instance(math,pose,part,transform,trig,angles,out)) return {};
    return out;
}

bool build(const hse_source::Pose &pose, const Transform &transform,
           std::span<Quad> output, Trig trig) noexcept {
    if (output.size() != pose.parts.size() || output.size() > max_parts ||
        !std::isnormal(transform.x_scale) || !std::isnormal(transform.y_scale)) return false;
    SourceMath math;
    // All parts share one actor angle, and adjacent parts often share their
    // local angle. Keep only this build's exact source samples; reducing the
    // key modulo a turn would change the rounded radians passed to the kernel.
    // Axis-only cels never sample trig, and a refused build publishes nothing.
    Angles angles;
    std::array<Quad, max_parts> staging;
    for (unsigned i=0;i<output.size();++i) {
        Instance state;
        if (!part_instance(math,pose,pose.parts[i],transform,trig,angles,state)) return false;
        auto &quad=staging[i];quad.part_offset=pose.parts[i].offset;quad.image=pose.parts[i].image;
        for(unsigned corner=0;corner<4;++corner) {
            const auto sign=[](float value,bool positive){return std::bit_cast<Bits>(value)^(positive ? 0u : fp::kSign);};
            const auto evaluate=[&](const std::array<float,4> &row,Word &out,unsigned axis) {
                if (!state.quantize) {
                    const auto value=Wide(state.axis[axis])+((corner&(1u<<axis)) ?
                        Wide(state.axis[axis+2]) : -Wide(state.axis[axis+2]));
                    if(!std::in_range<Word>(value))return false;
                    out=static_cast<Word>(value);return true;
                }
                return math.to_int(math.add(math.add(std::bit_cast<Bits>(row[0]),sign(row[1],corner&1)),
                    sign(row[2],corner&2)),out);
            };
            auto &v=quad.vertices[corner];
            if(!evaluate(state.x,v.x16,0) || !evaluate(state.y,v.y16,1))return false;
            v.u16=static_cast<std::uint16_t>(state.uv16[corner&1 ? 2 : 0]);
            v.v16=static_cast<std::uint16_t>(state.uv16[corner&2 ? 3 : 1]);
        }
    }
    std::copy_n(staging.begin(), output.size(), output.begin());
    return true;
}

} // namespace at1::hse_geometry
