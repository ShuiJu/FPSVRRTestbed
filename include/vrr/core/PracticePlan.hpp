#pragma once

#include "vrr/core/Trajectory.hpp"
#include <optional>

namespace vrr::core {

inline constexpr double kCs2UnitMeters = 0.0254;
inline constexpr double kCs2Accelerate = 5.5;
inline constexpr double kCs2Friction = 5.2;
inline constexpr double kCs2StopSpeed = 80.0 * kCs2UnitMeters; // 2.032 m/s (sv_stopspeed)
inline constexpr double kCs2TickSec = 1.0 / 64.0;
inline constexpr TimeNs kCs2TickNs = 15'625'000;
inline constexpr double kPracticeV = 5.46; // AK-47 215 u/s
inline constexpr double kPeekA = kCs2Accelerate * kPracticeV;
inline constexpr double kPeekB = 0.0; // instant counter-strafe stop
inline constexpr std::array<double, 3> kPracticeDepths{5, 10, 14};
inline constexpr TimeNs kPeekFollowup = 1'500'000'000;

struct CoverClearance { double left = 0.0, right = 0.0; };
struct TaskSpec {
    PathKind kind = PathKind::ReactiveADAD;
    double depth = 0; // 0 draws one of the three strata
    int side = 0; // 0 draws a side; +/-1 explicitly fixes it
    bool simpleRt = false; // separate fixed-side block, not acquisition RT
    bool allowCatch = true;
    double adadSeconds = 8;
    std::array<CoverClearance, 3> bodyClearance{};
};
enum class PracticeEventKind : uint32_t { Turn, Start, Stop, Retract };
struct PracticeEvent {
    TimeNs time; // velocity zero for a reversal
    uint32_t id;
    PracticeEventKind kind;
    TimeNs command = 0;
    std::optional<TimeNs> twentyPct;
    double incomingSign = 0;
    bool forced = false, paused = false;
};
struct PracticePlan {
    TaskSpec task;
    CompiledTrack track;
    std::optional<WallBox> wall;
    Eye eye{0, kCameraEyeY, 0};
    std::vector<PracticeEvent> events;
    std::optional<TimeNs> firstBodySilhouette, firstSilhouette, firstHead10, firstCenter, lowSpeed, stop;
    bool catchTrial = false;
    int side = 0;
    size_t commands = 0, forcedCommands = 0;
};
struct PeekProfile { double peak, accel, cruise, brake; };
PeekProfile CompilePeekProfile(double length);
WallBox CoverWall(double depth);
PracticePlan BuildPractice(TaskSpec, uint64_t seed);
SceneSample SamplePractice(const PracticePlan&, TimeNs elapsed);
SceneSample PracticeScene(PathKind, std::optional<WallBox>, TargetState);

struct AimRay { Eye eye; TargetPoint3D direction; };
AimRay AimFromAngles(Eye, double yaw, double pitch);
struct Exposure { double fraction = 0; bool center = false; };
enum class ShotResult : uint32_t { Miss, Hit, Occluded };
Exposure SampleExposure(const WallBox&, const TargetState&, Eye);
ShotResult EvaluateShot(const SceneSample&, const AimRay&);

} // namespace vrr::core
