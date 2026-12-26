#include "TestHarness.hpp"
#include "vrr/core/HumanLock.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>
#include <bit>
#include <numeric>
#include <random>
#include <stdexcept>

using namespace vrr::core;

namespace {
constexpr TimeNs kLength = 12'814'000'000;

void Join(AngularNode a, AngularNode b) {
    VRR_CHECK_NEAR(a.x, b.x, 1e-6);
    VRR_CHECK_NEAR(a.v, b.v, 1e-4);
}
void CheckTurn(const HumanCurve& curve, const LockTurn& turn) {
    if (turn.fallback != FallbackReason::None) {
        for (auto bound : {turn.begin, turn.end}) {
            for (auto t : {std::max<TimeNs>(0, bound - 1), std::min(curve.duration, bound + 1)}) {
                const auto actual = Sample(curve, t);
                Join({actual.yawDeg, actual.yawRate}, SampleCruise(curve, t).yaw);
            }
        }
        return;
    }
    VRR_CHECK(turn.pieces.size() == 7);
    VRR_CHECK(std::abs(turn.actualPeak - turn.desiredPeak) < .01);
    if (turn.pieces.size() != 7) return;
    const auto& brake = turn.pieces[2];
    const auto peak = SamplePiece(brake, brake.end);
    VRR_CHECK(std::abs(turn.incomingSign * (peak.x - turn.theta) - turn.desiredPeak) < .01);
    Join(SampleCruise(curve, turn.begin).yaw, SamplePiece(turn.pieces.front(), turn.begin));
    Join(SamplePiece(turn.pieces.back(), turn.end), SampleCruise(curve, turn.end).yaw);
    for (size_t i = 1; i < turn.pieces.size(); ++i) {
        const auto& a = turn.pieces[i - 1];
        const auto& b = turn.pieces[i];
        VRR_CHECK(a.end == b.begin);
        Join(SamplePiece(a, a.end), SamplePiece(b, b.begin));
    }
}
} // namespace

VRR_TEST(human_lock, ensemble_internal_turns_and_extreme) {
    const auto track = Compile(LegacySine(MovingTargetId::Near5m), {}, kLength);
    const TimeNs halfPeriod = ToTimeNs(kPi / track.spec.omega);
    int fallback = 0, measurable = 0, rejected = 0;
    for (uint64_t seed = 0; seed != 100; ++seed) {
        try {
            const auto curve = BakeHumanLock(track, {}, MotionPairSeed(seed), kLength);
            for (const auto& turn : curve.turns) {
                CheckTurn(curve, turn);
                if (turn.time >= halfPeriod - 1 && turn.time + halfPeriod <= kLength) {
                    ++measurable;
                    if (turn.fallback != FallbackReason::None) ++fallback;
                }
            }
        } catch (const std::invalid_argument&) {
            ++rejected;
            for (const auto& turn : track.turns) if (turn.time >= halfPeriod - 1 && turn.time + halfPeriod <= kLength) {
                ++measurable;
                ++fallback;
            }
        }
    }
    std::printf("  Near5m ensemble fallback: %d/%d (rejected plans %d)\n", fallback, measurable, rejected);
    VRR_CHECK(measurable > 0);
    VRR_CHECK(fallback * 10 < measurable);
    HumanParams extreme;
    extreme.latency = .16;
    extreme.hold = .10;
    extreme.brake = 450;
    const auto curve = BakeHumanLock(track, extreme, MotionPairSeed(42), kLength);
    int joined = 0;
    for (const auto& turn : curve.turns) {
        CheckTurn(curve, turn);
        if (turn.fallback != FallbackReason::None) continue;
        ++joined;
        const auto& end = turn.pieces[4];
        const auto& decel = turn.pieces[5];
        const auto expected = turn.desiredPeak + turn.incomingSign *
            (end.to.x - turn.pieces[4].from.x + decel.to.x - decel.from.x);
        VRR_CHECK_NEAR(turn.incomingSign * (decel.to.x - turn.theta), expected, 1e-6);
        const auto ideal = ComputeCameraLookAtPoint(0, 0, Evaluate(track, decel.end).head);
        VRR_CHECK_NEAR(turn.catchTargetDelta, decel.to.x - ideal.yawDeg, 1e-9);
        VRR_CHECK_NEAR(turn.catchCruiseDelta, decel.to.x - SampleCruise(curve, decel.end).yaw.x, 1e-9);
    }
    VRR_CHECK(joined > 0);
}

VRR_TEST(human_lock, random_access_and_reference_only) {
    const auto plan = MakeLockPlan(LegacySine(MovingTargetId::Near5m), LockStyle::HumanLockV1, MotionPairSeed(42), kLength);
    const auto fields = [](const LockSample& s) {
        return std::array{s.yawDeg, s.pitchDeg, s.yawRate, s.pitchRate, s.yawError, s.pitchError,
            s.target.head.x, s.target.head.y, s.target.head.z, s.target.velocity.x, s.target.velocity.y,
            s.target.velocity.z, s.target.radius, s.target.scale, s.target.hitMix};
    };
    std::mt19937 rng(42);
    std::vector<TimeNs> times(10000);
    std::vector<LockSample> expected;
    for (auto& t : times) t = static_cast<TimeNs>((static_cast<uint64_t>(rng()) << 32 | rng()) % kLength);
    // Include clocks sampled at 240 and 540 FPS, plus non-grid clock jitter.
    for (size_t i = 0; i < 3000; ++i) times[i] = static_cast<TimeNs>(i) * 1'000'000'000 / 240;
    for (size_t i = 0; i < 3000; ++i) times[i + 3000] = static_cast<TimeNs>(i) * 1'000'000'000 / 540 + rng() % 51000;
    for (auto t : times) expected.push_back(QueryLock(plan, t));
    std::vector<size_t> order(times.size());
    std::iota(order.begin(), order.end(), 0);
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 1) std::reverse(order.begin(), order.end());
        if (pass == 2) std::shuffle(order.begin(), order.end(), rng);
        for (size_t i : order) {
            const auto got = QueryLock(plan, times[i]);
            const auto actual = fields(got), reference = fields(expected[i]);
            for (size_t n = 0; n < actual.size(); ++n) {
                VRR_CHECK(std::isfinite(actual[n]));
                VRR_CHECK(std::bit_cast<uint64_t>(actual[n]) == std::bit_cast<uint64_t>(reference[n]));
            }
            VRR_CHECK(got.phase == expected[i].phase && got.target.eventId == expected[i].target.eventId &&
                got.target.enabled == expected[i].target.enabled && got.target.exposed == expected[i].target.exposed);
            VRR_CHECK(std::bit_cast<uint64_t>(QueryLock(plan, times[i]).yawDeg) == std::bit_cast<uint64_t>(got.yawDeg));
        }
    }
    std::vector<double> speed, accel;
    double pitchSum = 0, pitch2 = 0, prev = 0;
    for (TimeNs t = 0; t <= kLength; t += 1'000'000) {
        const auto s = QueryLock(plan, t);
        speed.push_back(std::abs(s.yawRate));
        if (t > 0) accel.push_back(std::abs(s.yawRate - prev) * 1000);
        prev = s.yawRate;
        pitchSum += s.pitchDeg;
        pitch2 += s.pitchDeg * s.pitchDeg;
    }
    const double n = static_cast<double>(speed.size());
    std::sort(speed.begin(), speed.end());
    std::sort(accel.begin(), accel.end());
    std::printf("  Reference only (raw 1ms): |v| P50 %.2f P95 %.2f, |a| P95 %.2f, pitch sigma %.3f\n",
        speed[speed.size() / 2], speed[speed.size() * 95 / 100], accel[accel.size() * 95 / 100],
        std::sqrt(pitch2 / n - (pitchSum / n) * (pitchSum / n)));
}

VRR_TEST(human_lock, rejects_non_passive_and_non_sine) {
    for (auto kind : {PathKind::ReactiveADAD, PathKind::CoverPeek}) {
        TrajectorySpec spec;
        spec.kind = kind;
        const Segment key{0, kLength, 0, 1, 0, 0};
        const auto track = Compile(spec, std::span(&key, 1), kLength);
        bool rejected = false;
        try { (void)BakeHumanLock(track, {}, 0, kLength); }
        catch (const std::invalid_argument&) { rejected = true; }
        VRR_CHECK(rejected);
    }
    bool rejected = false;
    try { (void)MakeLockPlan(LegacySine(MovingTargetId::Near5m), LockStyle::HumanLockV1, 0, kLength, {}, false); }
    catch (const std::invalid_argument&) { rejected = true; }
    VRR_CHECK(rejected);
}

VRR_TEST(human_lock, scaled_geometry_real_time_and_duration_boundary) {
    constexpr TimeNs duration = 12'814'000'123;
    for (double speed : {.5, 2.}) {
        const auto plan = MakeLockPlan(LegacySine(MovingTargetId::Near5m, speed), LockStyle::HumanLockV1,
                                       MotionPairSeed(42), duration);
        const auto& curve = *plan.curve;
        for (const auto& turn : curve.turns) CheckTurn(curve, turn);
        for (TimeNs t = 0; t < duration; t += 997'293) {
            const auto actual = QueryLock(plan, t);
            const auto expected = Evaluate(plan.track, t);
            VRR_CHECK(actual.target.head.x == expected.head.x && actual.target.velocity.x == expected.velocity.x);
            VRR_CHECK(std::isfinite(actual.yawDeg) && std::isfinite(actual.pitchDeg) &&
                      std::isfinite(actual.yawRate) && std::isfinite(actual.pitchRate));
        }
        const auto end = QueryLock(plan, duration);
        const auto beyond = QueryLock(plan, duration + 1);
        const auto nearEnd = QueryLock(plan, duration - 1);
        VRR_CHECK(end.phase == LockPhase::Cruise && end.phase == beyond.phase);
        VRR_CHECK(end.yawDeg == beyond.yawDeg && end.yawRate == beyond.yawRate && end.pitchDeg == beyond.pitchDeg &&
                  end.pitchRate == beyond.pitchRate && end.target.head.x == beyond.target.head.x);
        VRR_CHECK(end.target.head.x == Evaluate(plan.track, duration).head.x);
        Join({end.yawDeg, end.yawRate}, {nearEnd.yawDeg, nearEnd.yawRate});
        Join({end.pitchDeg, end.pitchRate}, {nearEnd.pitchDeg, nearEnd.pitchRate});
    }
}
