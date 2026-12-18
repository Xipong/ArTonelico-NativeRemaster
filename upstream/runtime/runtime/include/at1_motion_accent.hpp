#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ps2::motion_accent {

// The samples are measured one millisecond apart, in the channel's own
// coordinates. Ratios rather than world-unit thresholds make the decision
// independent of model scale. Do not infer motion from a pose jump alone.
inline constexpr std::int64_t probe_ns=1'000'000;
inline constexpr std::int64_t maximum_ns=50'000'000;
inline constexpr std::int64_t reversal_ns=16'000'000;

template<class V> double magnitude(const V &v) noexcept {
    return std::hypot(double(v[0]),double(v[1]),double(v[2]));
}
template<class V>
std::int64_t duration(const V &gap,const V &outgoing,const V &incoming,const V &derivative_gap) noexcept {
    const auto distance=magnitude(gap);
    const auto speed=std::max(magnitude(outgoing),magnitude(incoming));
    const auto mismatch=magnitude(derivative_gap);
    if(!std::isfinite(distance) || !std::isfinite(speed) || !std::isfinite(mismatch))return 0;
    if(distance==0.)return mismatch==0. ? 0 : reversal_ns;
    // A held pose or a jump much larger than the witnessed motion is an
    // accent/cut, not evidence that the author intended a slow transition.
    if(speed==0. || distance>200.*speed)return 0;
    const auto crossing=distance/speed; // in milliseconds
    double ms=std::clamp(.65*crossing,8.,50.);
    const double dot=double(outgoing[0])*incoming[0]+double(outgoing[1])*incoming[1]+
        double(outgoing[2])*incoming[2];
    if(dot<0.)ms=std::min(ms,16.);
    // Bound the extra displacement induced by the tangent term without
    // changing the derivative at the seam. Very large velocity mismatches
    // can require a shorter bridge than the usual 8 ms lower bound.
    if(mismatch>0.)ms=std::min(ms,std::max(1.,3.*distance/mismatch));
    return std::int64_t(ms*probe_ns);
}

struct Weights {float pose{},velocity{};};
inline Weights weights(std::int64_t elapsed,std::int64_t duration_ns) noexcept {
    if(elapsed<0 || duration_ns<=0 || elapsed>=duration_ns)return {};
    const auto t=double(elapsed)/duration_ns;
    const auto rest=1.-t;
    // Cubic Hermite residual: preserve outgoing value and measured
    // derivative at activation, then meet the authored incoming trajectory
    // with zero residual and zero residual derivative.
    return {float(rest*rest*(1.+2.*t)),
            float(t*rest*rest*double(duration_ns)/probe_ns)};
}

// HSE keys are poses, not samples of a continuous spline. Keep the
// authored exposure, then spend only the end of the last known source
// interval on motion. A quintic spacing curve gives both ends zero slope.
// Never advance the resource event itself or extend its original duration.
inline float cel_phase(std::int64_t begin,std::int64_t end,std::int64_t time) noexcept {
    if(end<=begin || time<=begin)return 0.f;
    if(time>=end)return 1.f;
    const auto u=std::clamp((double(std::uint64_t(time)-std::uint64_t(begin))/double(std::uint64_t(end)-std::uint64_t(begin))-.25)/.75,0.,1.);
    return float(u*u*u*(10.+u*(-15.+6.*u)));
}

} // namespace ps2::motion_accent
