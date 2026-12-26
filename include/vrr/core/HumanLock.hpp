#pragma once

#include <optional>
#include <string_view>

#include "vrr/core/Trajectory.hpp"

namespace vrr::core {

inline constexpr double kDefaultDemoBakeSec = 60.0;
inline TimeNs DemoBakeDuration(double runSeconds = 0) noexcept {
    return ToTimeNs(runSeconds > kDefaultDemoBakeSec ? runSeconds : kDefaultDemoBakeSec);
}
inline constexpr uint64_t kDemoMotionSeed = 0x5652523200000001ULL;
inline constexpr uint32_t kHumanLockVersion = 1;
uint64_t SplitMix64(uint64_t x) noexcept;
uint64_t MotionPairSeed(uint64_t root, uint64_t trialPair = 0) noexcept;

enum class LockStyle : uint8_t { Perfect, HumanLockV1 };
enum class LockPhase : uint8_t { Cruise, Approach, Coast, Brake, Hold, CatchAccel, CatchDecel, Blend, Fallback };
std::string_view LockStyleName(LockStyle style) noexcept;
std::string_view LockPhaseName(LockPhase phase) noexcept;
struct HumanProfile {
    // PLAN schema 1 order; time parameters in this profile are milliseconds.
    std::array<double, 23> values{41,.16,12,.35,180,80,120,160,1.5,1.8,2.2,450,620,40,60,100,340,510,235,437,300,.235,45};
};
struct HumanParams {
    double eyeX = 0, eyeZ = 0;
    // Optional frozen fixture/profile parameters (real seconds and degrees).
    std::optional<double> latency, hold, brake;
    double eyeY = kCameraEyeY;
    HumanProfile profile;
};
struct AngularNode { double x = 0, v = 0; };
struct LockNode { AngularNode yaw, pitch; };
struct LockPiece {
    TimeNs begin, end;
    AngularNode from, to;
    LockPhase phase;
    double acceleration = 0;
};
enum class FallbackReason : uint8_t { None, TruncatedWindow, ShortApproach, NoFeasibleJoin };
struct LockTurn {
    TimeNs time = 0, begin = 0, end = 0;
    double incomingSign = 0, theta = 0, desiredPeak = 0, actualPeak = 0;
    double catchTargetDelta = 0, catchCruiseDelta = 0;
    FallbackReason fallback = FallbackReason::None;
    TimeNs lag = 0;
    std::vector<LockPiece> pieces;
};
struct HumanCurve {
    CompiledTrack track;
    HumanParams params;
    uint64_t pairSeed = 0;
    TimeNs duration = 0;
    std::vector<LockNode> grid;
    std::vector<LockTurn> turns;
};
struct LockSample {
    double yawDeg = 0, pitchDeg = 0, yawRate = 0, pitchRate = 0;
    double yawError = 0, pitchError = 0;
    TargetState target;
    LockPhase phase = LockPhase::Cruise;
};
HumanCurve BakeHumanLock(const CompiledTrack&, const HumanParams&, uint64_t pairSeed, TimeNs duration);
LockSample Sample(const HumanCurve&, TimeNs elapsed) noexcept;
// Inspect analytic left/right limits of a phase, including its endpoint.
AngularNode SamplePiece(const LockPiece&, TimeNs elapsed) noexcept;
LockNode SampleCruise(const HumanCurve&, TimeNs elapsed) noexcept;

struct LockPlan {
    LockStyle style = LockStyle::Perfect;
    uint64_t pairSeed = 0;
    CompiledTrack track;
    HumanParams params;
    std::optional<HumanCurve> curve;
};
LockPlan MakeLockPlan(const TrajectorySpec&, LockStyle, uint64_t pairSeed, TimeNs duration,
                      const HumanParams& = {}, bool passive = true);
LockSample QueryLock(const LockPlan&, TimeNs elapsed);

} // namespace vrr::core
