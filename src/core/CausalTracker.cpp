#include "vrr/core/CausalTracker.hpp"
#include "vrr/core/HumanLock.hpp"

#include <stdexcept>

namespace vrr::core {
namespace {
constexpr double h = .001;
constexpr auto p = kCausalTrackerV1;
NoiseSample Ou(NoiseSample previous, uint64_t seed, uint64_t j) {
    const double rho = std::exp(-1/p[5]);
    const double sigma = p[6]*std::sqrt(1-rho*rho);
    const auto normal = [=](uint64_t stream) {
        const auto key = SplitMix64(seed ^ stream);
        const auto u = [=](uint64_t i) {
            return std::min((static_cast<double>(SplitMix64(key+i)>>11)+.5)*0x1p-53,std::nextafter(1.,0.));
        };
        return std::sqrt(-2*std::log(u(j*2)))*std::cos(2*kPi*u(j*2+1));
    };
    return {rho*previous.yaw+sigma*normal(7),rho*previous.pitch+sigma*normal(8)};
}
} // namespace
TrackerState StepDelayed(TrackerState s, DelayedSample sample, NoiseSample noise) {
    const auto step = [](double& x, double& v, double r, double u, double eta) {
        const double a = std::clamp(p[1]*p[1]*(r-x)+2*p[2]*p[1]*(u-v)+eta,-p[3],p[3]);
        const double next = std::clamp(v+h*a,-p[4],p[4]);
        x += h*(v+next)/2; v = next;
    };
    step(s.yaw,s.yawRate,sample.yaw,sample.yawRate,noise.yaw);
    step(s.pitch,s.pitchRate,sample.pitch,sample.pitchRate,noise.pitch);
    return s;
}
CausalCurve BakeCausalTracker(const CompiledTrack& track, Eye eye, uint64_t seed, TimeNs duration) {
    if (track.spec.kind != PathKind::ReactiveADAD || duration < 0 || duration > ToTimeNs(600))
        throw std::invalid_argument("CausalTrackerV1 requires passive ADAD (at most 600 s)");
    const auto target = [&](TimeNs t) {
        return ComputeCameraLookAtPoint(eye.x,eye.z,Evaluate(track,t).head,eye.y);
    };
    CausalCurve curve;
    curve.duration = duration;
    const auto steps = (duration+kTrackerStep-1)/kTrackerStep;
    curve.nodes.reserve(static_cast<size_t>(steps+1));
    const auto initial = target(0);
    curve.nodes.push_back({initial.yawDeg,initial.pitchDeg,0,0});
    double yaw = initial.yawDeg, pitch = initial.pitchDeg;
    NoiseSample noise{};
    uint64_t noiseId = 0;
    for (; noiseId < 2000; ++noiseId) noise = Ou(noise,seed,noiseId);
    for (TimeNs i = 0; i < steps; ++i,++noiseId) {
        const auto delayed = target(std::max(TimeNs{0},i*kTrackerStep-ToTimeNs(p[0]/1000)));
        const double dy = std::remainder(delayed.yawDeg-yaw,360.), dp = std::remainder(delayed.pitchDeg-pitch,360.);
        yaw += dy; pitch += dp;
        noise = Ou(noise,seed,noiseId);
        curve.nodes.push_back(StepDelayed(curve.nodes.back(),{yaw,pitch,dy/h,dp/h},noise));
    }
    return curve;
}
TrackerState QueryCausalTracker(const CausalCurve& c, TimeNs t) noexcept {
    if (c.nodes.empty()) return {};
    t = std::clamp(t,TimeNs{0},c.duration);
    const auto i = static_cast<size_t>(t/kTrackerStep);
    const auto& a = c.nodes[i];
    if (i+1 == c.nodes.size() || t%kTrackerStep == 0) return a;
    const auto& b = c.nodes[i+1];
    const double dt = Seconds(t%kTrackerStep), fraction = dt/h;
    const auto yv = std::lerp(a.yawRate,b.yawRate,fraction), pv = std::lerp(a.pitchRate,b.pitchRate,fraction);
    return {a.yaw+dt*(a.yawRate+yv)/2,a.pitch+dt*(a.pitchRate+pv)/2,yv,pv};
}
} // namespace vrr::core
