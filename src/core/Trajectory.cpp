#include "vrr/core/Trajectory.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vrr::core {
namespace {
constexpr double kMaxSeconds = 86400;

TargetState EvaluateSpec(const TrajectorySpec& s, std::span<const Segment> keys, double t) noexcept {
    TargetState state;
    state.head = {s.baseX, s.y, s.z};
    if (s.kind == PathKind::LegacySine) {
        const double phase = s.omega * t + s.phase;
        state.head.x += s.amp * std::sin(phase);
        state.velocity.x = s.amp * s.omega * std::cos(phase) * s.speed;
    } else if (!keys.empty()) {
        const auto it = std::upper_bound(keys.begin(), keys.end(), t,
            [](double at, const Segment& k) { return at < Seconds(k.end); });
        const auto& k = it == keys.end() ? keys.back() : *it;
        const double dt = std::clamp(t - Seconds(k.begin), 0.0, Seconds(k.end - k.begin));
        state.head.x = k.x0 + (k.v0 + 0.5 * k.a * dt) * dt;
        state.velocity.x = t >= Seconds(k.begin) && it != keys.end() ? (k.v0 + k.a * dt) * s.speed : 0;
        state.eventId = k.eventId;
    }
    return state;
}
} // namespace

TimeNs ToTimeNs(double seconds) noexcept {
    if (!std::isfinite(seconds)) return 0;
    return std::llround(std::clamp(seconds, -kMaxSeconds, kMaxSeconds) * 1e9);
}

TrajectorySpec LegacySine(MovingTargetId id, double speed, TimeNs anim0) {
    const auto& d = GetMovingTargetDesc(id);
    const double phase = d.phase == -static_cast<float>(kPi * .5) ? -kPi * .5 : d.phase;
    return {1, PathKind::LegacySine, id, 0, anim0, speed, d.baseX, d.centerY, d.centerZ,
            d.amplitudeX, d.angularSpeed, phase};
}

CompiledTrack Compile(const TrajectorySpec& s, std::span<const Segment> keys, TimeNs duration) {
    const bool segmented = s.kind == PathKind::CoverPeek || s.kind == PathKind::ReactiveADAD;
    if (s.version != 1 || duration < 0 || Seconds(duration) > kMaxSeconds ||
        std::abs(Seconds(s.anim0)) > kMaxSeconds || segmented != !keys.empty() ||
        (s.kind != PathKind::Static && s.kind != PathKind::LegacySine && !segmented) ||
        static_cast<unsigned>(s.id) >= 3 || !(s.speed > 0 && s.speed <= 16) ||
        !(s.y > 0 && s.y <= 100) || !(std::abs(s.z) <= 10000) || !(std::abs(s.baseX) <= 10000) ||
        !(std::abs(s.amp) <= 10000) || !(std::abs(s.phase) <= 1000) || !(std::abs(s.omega) <= 100)) {
        throw std::invalid_argument("invalid trajectory spec");
    }
    for (size_t i = 0; i < keys.size(); ++i) {
        const auto& k = keys[i];
        if (k.begin >= k.end || std::abs(Seconds(k.begin)) > kMaxSeconds ||
            std::abs(Seconds(k.end)) > kMaxSeconds || !(std::abs(k.x0) <= 10000) ||
            !(std::abs(k.v0) <= 10000) || !(std::abs(k.a) <= 10000)) {
            throw std::invalid_argument("invalid trajectory segment");
        }
        const double dt = Seconds(k.end - k.begin);
        const auto position = [&k](double t) { return k.x0 + (k.v0 + 0.5 * k.a * t) * t; };
        const double end = position(dt);
        if (std::abs(end) > 10000 || (k.a != 0 && std::abs(position(std::clamp(-k.v0 / k.a, 0.0, dt))) > 10000) ||
            (i + 1 < keys.size() && (k.end != keys[i + 1].begin || std::abs(end - keys[i + 1].x0) > 1e-6))) {
            throw std::invalid_argument("discontinuous or unbounded trajectory segment");
        }
    }
    CompiledTrack result{s, {keys.begin(), keys.end()}, {}, duration};
    if (s.kind == PathKind::LegacySine && s.omega != 0 && s.amp != 0 && duration > 0) {
        const double angle = s.omega * Seconds(s.anim0) + s.phase;
        const double angularRate = s.omega * s.speed;
        const int direction = angularRate > 0 ? 1 : -1;
        const double index = (angle - kPi / 2) / kPi;
        int n = static_cast<int>(direction > 0 ? std::floor(index) : std::ceil(index));
        for (;; n += direction) {
            const double t = (kPi / 2 + n * kPi - angle) / angularRate;
            if (t >= Seconds(duration)) break;
            if (t <= 0) continue;
            const TimeNs at = ToTimeNs(t);
            if (at <= 0 || at >= duration) continue;
            if (result.turns.size() >= 100000) throw std::invalid_argument("too many trajectory events");
            const double sign = (n % 2 == 0 ? 1.0 : -1.0) * (s.amp > 0 ? 1.0 : -1.0);
            result.turns.push_back({at, static_cast<uint32_t>(result.turns.size()), sign});
        }
    }
    return result;
}

TargetState Evaluate(const CompiledTrack& track, TimeNs elapsed) noexcept {
    const auto& s = track.spec;
    // The animation axis belongs to the compiled plan, including KEYS loaded from scores.
    const double t = Seconds(s.anim0) + s.speed * Seconds(elapsed);
    auto state = EvaluateSpec(s, track.keys, t);
    const auto turn = std::upper_bound(track.turns.begin(), track.turns.end(), elapsed,
        [](TimeNs at, const TurnEvent& e) { return at < e.time; });
    if (turn != track.turns.begin()) state.eventId = (turn - 1)->id;
    return state;
}

TargetPoint3D EvaluateMovingTargetCenter(MovingTargetId id, double animTimeSec) {
    return EvaluateSpec(LegacySine(id), {}, Seconds(ToTimeNs(animTimeSec))).head;
}

VisibilityMask VisibleTargets(const ScenePlan& plan) {
    const auto visible = [&](const CompiledTrack& track) {
        return plan.layout == SceneLayout::LegacyLayout || track.spec.id != MovingTargetId::Far40m;
    };
    VisibilityMask mask;
    for (size_t i = 0; i < mask.fixed.size(); ++i) {
        mask.fixed[i] = visible(plan.fixed[i]);
        mask.moving[i] = visible(plan.moving[i]);
    }
    return mask;
}

ScenePlan MakeRangeScene(SceneLayout layout) {
    ScenePlan plan;
    plan.layout = layout;
    for (size_t i = 0; i < plan.fixed.size(); ++i) {
        const auto& d = kStaticTargets[i];
        plan.fixed[i] = Compile({1, PathKind::Static, d.id, 0, 0, 1, d.x, d.y, d.z}, {}, 0);
        plan.moving[i] = Compile(LegacySine(d.id), {}, 0);
    }
    return plan;
}

SceneSample SampleScene(const ScenePlan& plan, TimeNs elapsed, std::span<const HitEvent> hits, const LockedTarget* locked) {
    SceneSample scene;
    const auto mask = VisibleTargets(plan);
    const auto evaluate = [&](const CompiledTrack& track, bool moving, bool enabled) {
        auto state = moving && locked && locked->id == track.spec.id ? locked->state : Evaluate(track, elapsed);
        state.hitMix = 0;
        state.enabled = enabled;
        state.exposed = state.enabled;
        state.scale = state.head.y / plan.meshHeadCenterY;
        if (state.exposed && state.head.z != plan.eyeZ) {
            for (const auto& wall : plan.walls) {
                const double u = (wall.z - plan.eyeZ) / (state.head.z - plan.eyeZ);
                if (u <= 0 || u >= 1) continue;
                const double x = std::lerp(plan.eyeX, state.head.x, u);
                const double y = std::lerp(plan.eyeY, state.head.y, u);
                if (x >= wall.x0 && x <= wall.x1 && y >= wall.y0 && y <= wall.y1) {
                    state.exposed = false;
                    break;
                }
            }
        }
        if (plan.practiceFeedback && state.exposed) {
            for (const auto& hit : hits) {
                if (hit.visible && hit.id == track.spec.id && hit.moving == moving && hit.time <= elapsed) {
                    state.hitMix = std::max(state.hitMix, 1.0 - (Seconds(elapsed) - Seconds(hit.time)) / .08);
                }
            }
        }
        return state;
    };
    for (size_t i = 0; i < scene.fixed.size(); ++i) {
        scene.fixed[i] = evaluate(plan.fixed[i], false, mask.fixed[i]);
        scene.moving[i] = evaluate(plan.moving[i], true, mask.moving[i]);
    }
    return scene;
}
} // namespace vrr::core
