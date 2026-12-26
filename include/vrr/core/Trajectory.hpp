#pragma once

#include <array>
#include <optional>
#include <span>
#include <vector>

#include "vrr/core/TargetTracking.hpp"

namespace vrr::core {

using TimeNs = int64_t;
inline constexpr double Seconds(TimeNs t) noexcept { return static_cast<double>(t) * 1e-9; }
TimeNs ToTimeNs(double seconds) noexcept;

enum class PathKind : uint8_t { Static, LegacySine, CoverPeek, ReactiveADAD };
struct Segment { TimeNs begin, end; double x0, v0, a; uint32_t eventId; };
struct TrajectorySpec {
    uint32_t version = 1;
    PathKind kind = PathKind::Static;
    MovingTargetId id = MovingTargetId::Near5m;
    uint64_t seed = 0;
    TimeNs anim0 = 0;
    double speed = 1, baseX = 0, y = 1.55, z = 4.95, amp = 0, omega = 0, phase = 0;
};
struct TargetState {
    TargetPoint3D head, velocity;
    double radius = kAgentHeadRadiusM, scale = 1, hitMix = 0;
    uint32_t eventId = 0;
    bool enabled = true, exposed = true;
};
struct TurnEvent { TimeNs time; uint32_t id; double incomingSign; };
struct CompiledTrack {
    TrajectorySpec spec;
    std::vector<Segment> keys;
    std::vector<TurnEvent> turns;
    TimeNs duration = 0;
};
TrajectorySpec LegacySine(MovingTargetId id, double speed = 1, TimeNs anim0 = 0);
CompiledTrack Compile(const TrajectorySpec&, std::span<const Segment> keys, TimeNs duration);
TargetState Evaluate(const CompiledTrack&, TimeNs elapsed) noexcept;

// Zero-thickness wall boxes, shared with the corridor draw list.
struct WallFace { float x0, x1, y0, y1, z, material; };
inline constexpr std::array<WallFace, 5> kCorridorOccluders{{
    {-6, -2.5f, 0, 7, 15, 1}, {2.5f, 6, 0, 7, 15, 1}, {-2.5f, 2.5f, 3, 7, 15, 1},
    {-2.5f, -.05f, 0, 3, 14.98f, 2}, {.05f, 2.5f, 0, 3, 14.98f, 2},
}};
struct HitEvent { TimeNs time; MovingTargetId id; bool moving; bool visible; };
enum class SceneLayout : uint8_t { Experiment, LegacyLayout };
struct VisibilityMask {
    std::array<bool, 3> fixed{}, moving{};
};
struct ScenePlan {
    std::array<CompiledTrack, 3> fixed, moving;
    SceneLayout layout = SceneLayout::Experiment;
    bool practiceFeedback = false;
    double eyeX = 0, eyeZ = 0;
    double meshHeadCenterY = kCameraEyeY;
    std::array<WallFace, 5> walls = kCorridorOccluders;
    double eyeY = kCameraEyeY;
};
struct LockedTarget { MovingTargetId id; TargetState state; };
struct WallBox { std::array<double, 6> bounds; uint32_t material = 11; };
struct SceneSample {
    std::array<TargetState, 3> fixed, moving;
    std::optional<WallBox> wall;
    bool practice = false;
    TargetState practiceTarget;
};
VisibilityMask VisibleTargets(const ScenePlan&);
ScenePlan MakeRangeScene(SceneLayout = SceneLayout::Experiment);
inline ScenePlan MakeLegacyScene() { return MakeRangeScene(SceneLayout::LegacyLayout); }

// 0 = automatic selection, no silent fallback for a nonzero request.
constexpr uint32_t SelectSampleCount(uint32_t requested, uint32_t rgba8, uint32_t d32) {
    for (const uint32_t n : {4u, 2u, 1u})
        if ((!requested || requested == n) && (rgba8 & n) && (d32 & n)) return n;
    return 0;
}
SceneSample SampleScene(const ScenePlan&, TimeNs elapsed, std::span<const HitEvent> hits = {},
                        const LockedTarget* locked = nullptr);

} // namespace vrr::core
