#pragma once

#include "vrr/core/Trajectory.hpp"

namespace vrr::core {

inline constexpr TimeNs kTrackerStep = 1'000'000;
inline constexpr std::array<double,7> kCausalTrackerV1{120,22,.9,700,65,41,35};
struct TrackerState { double yaw = 0, pitch = 0, yawRate = 0, pitchRate = 0; };
struct DelayedSample { double yaw, pitch, yawRate, pitchRate; };
struct NoiseSample { double yaw, pitch; };
TrackerState StepDelayed(TrackerState, DelayedSample, NoiseSample);
struct CausalCurve {
    std::vector<TrackerState> nodes;
    TimeNs duration = 0;
};
CausalCurve BakeCausalTracker(const CompiledTrack&, Eye, uint64_t motionSeed, TimeNs duration);
TrackerState QueryCausalTracker(const CausalCurve&, TimeNs) noexcept;

} // namespace vrr::core
