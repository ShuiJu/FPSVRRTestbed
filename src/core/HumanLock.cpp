#include "vrr/core/HumanLock.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace vrr::core {
namespace {
constexpr TimeNs kStep = 1'000'000;
constexpr TimeNs kWarmup = 2'000 * kStep;
constexpr TimeNs kApproach = 200 * kStep;
constexpr double kH = .001;
constexpr double kDeg = 180 / kPi;

struct Stream {
    uint64_t key;
    Stream(uint64_t pairSeed, uint64_t stream) : key(SplitMix64(pairSeed ^ stream)) {}
    double U(uint64_t j) const {
        return std::min((static_cast<double>(SplitMix64(key + j) >> 11) + .5) * 0x1p-53,
                        std::nextafter(1., 0.));
    }
    double Normal(uint64_t j) const {
        return std::sqrt(-2 * std::log(U(j * 2))) * std::cos(2 * kPi * U(j * 2 + 1));
    }
};

double Tri(double a, double m, double b, double u) {
    return u < (m - a) / (b - a) ? a + std::sqrt(u * (b - a) * (m - a))
                                 : b - std::sqrt((1 - u) * (b - a) * (b - m));
}

double Smooth(double u) {
    u = Clamp(u, 0, 1);
    return u * u * u * (10 + u * (-15 + 6 * u));
}

double SmoothRate(double u) { return 30 * u * u * (1 - u) * (1 - u); }

LockNode Ideal(const HumanParams& p, const TargetState& t) noexcept {
    const auto angle = ComputeCameraLookAtPoint(p.eyeX, p.eyeZ, t.head, p.eyeY);
    // The bake requires the fixed eye to be in front of the track (z > 0 here),
    // so atan2 already stays on one continuous yaw branch.
    const double x = t.head.x - p.eyeX, z = t.head.z - p.eyeZ;
    const double y = t.head.y - p.eyeY, r = std::hypot(x, z);
    const double vx = t.velocity.x;
    return {{angle.yawDeg, r > 1e-9 ? kDeg * z * vx / (r * r) : 0},
            {angle.pitchDeg, r > 1e-9 && std::abs(angle.pitchDeg) < 85
                 ? -kDeg * y * x * vx / (r * (r * r + y * y)) : 0}};
}

// Polynomial in normalized time: ((a*u+b)*u+c)*u+y0.
struct Cubic { double a, b, c, y0, dt; };
Cubic Hermite(AngularNode from, AngularNode to, TimeNs dt) {
    const double d = Seconds(dt), delta = to.x - from.x;
    return {-2 * delta + d * (from.v + to.v), 3 * delta - d * (2 * from.v + to.v),
            d * from.v, from.x, d};
}
AngularNode At(const Cubic& h, double u) {
    return {((h.a * u + h.b) * u + h.c) * u + h.y0, ((3 * h.a * u + 2 * h.b) * u + h.c) / h.dt};
}

bool CheckJoin(const LockPiece& piece, double sign = 0, double theta = 0) {
    if (piece.begin >= piece.end) return false;
    const auto h = Hermite(piece.from, piece.to, piece.end - piece.begin);
    if (std::abs(piece.to.x - piece.from.x) > 55 * h.dt ||
        std::abs(piece.to.v - piece.from.v) > 700 * h.dt) return false;
    const auto end = At(h, 1);
    if (!(std::abs(end.x - piece.to.x) <= 1e-6 && std::abs(end.v - piece.to.v) <= 1e-4)) return false;
    const double velAt = h.a != 0 ? Clamp(-h.b / (3 * h.a), 0, 1) : 0;
    for (double u : {0., 1., velAt}) if (!(std::abs(At(h, u).v) <= 55)) return false;
    for (double u : {0., 1.}) if (!(std::abs((6 * h.a * u + 2 * h.b) / (h.dt * h.dt)) <= 700)) return false;
    if (sign != 0) {
        const auto legal = [&](double u) { return u < 0 || u > 1 || sign * (At(h, u).x - theta) <= 1e-9; };
        if (!legal(0)) return false;
        // Check every interior position extremum, not just the Hermite knots.
        const double disc = h.b * h.b - 3 * h.a * h.c;
        if (h.a != 0 && disc >= 0) {
            if (!legal((-h.b + std::sqrt(disc)) / (3 * h.a)) ||
                !legal((-h.b - std::sqrt(disc)) / (3 * h.a))) return false;
        } else if (h.a == 0 && h.b != 0 && !legal(-h.c / (2 * h.b))) return false;
    }
    return true;
}

AngularNode FallbackAt(const HumanCurve& curve, const LockTurn& turn, TimeNs t) {
    const auto cruise = SampleCruise(curve, t).yaw;
    const TimeNs lagged = std::max<TimeNs>(0, t - turn.lag);
    auto lag = Ideal(curve.params, Evaluate(curve.track, lagged)).yaw;
    if (t <= turn.lag) lag.v = 0;
    const double edge = Seconds(turn.end - turn.begin) * .25;
    const double left = Seconds(t - turn.begin) / edge;
    const double right = Seconds(turn.end - t) / edge;
    const double u = Clamp(std::min(left, right), 0, 1);
    const double w = Smooth(u), dw = SmoothRate(u) * (left < right ? 1 : -1) / edge;
    return {std::lerp(cruise.x, lag.x, w), std::lerp(cruise.v, lag.v, w) + dw * (lag.x - cruise.x)};
}

LockTurn BakeTurn(const HumanCurve& c, const TurnEvent& event, TimeNs lo, TimeNs hi, const Stream& stream) {
    const TimeNs t = event.time;
    const double sign = event.incomingSign;
    const double theta = Ideal(c.params, Evaluate(c.track, t)).yaw.x;
    const uint64_t j = static_cast<uint64_t>(event.id) * 32;
    const auto& p = c.params.profile.values;
    const double L = c.params.latency.value_or(Tri(p[5] / 1000, p[6] / 1000, p[7] / 1000, stream.U(j)));
    const double D = Tri(p[8], p[9], p[10], stream.U(j + 1));
    const double B = c.params.brake.value_or(std::lerp(p[11], p[12], stream.U(j + 2)));
    const double H = c.params.hold.value_or(Tri(p[13] / 1000, p[14] / 1000, p[15] / 1000, stream.U(j + 3)));
    const double A = std::lerp(p[16], p[17], stream.U(j + 4));
    const double F = std::lerp(p[18], p[19], stream.U(j + 5));
    const double v0 = 2 * D / (L + std::sqrt(L * L + 2 * D / B));
    const double nominalV = Clamp(A * std::lerp(.10, .14, stream.U(j + 6)), 27, 48);
    LockTurn turn;
    turn.time = t;
    turn.lag = ToTimeNs(L);
    turn.theta = theta;
    turn.incomingSign = sign;
    turn.desiredPeak = D;
    turn.begin = std::max(lo, t - kApproach);
    const LockPiece approach{turn.begin, t, SampleCruise(c, turn.begin).yaw, {theta, sign * v0}, LockPhase::Approach};
    if (t - kApproach < lo || t + ToTimeNs(L + v0 / B + H) >= hi) {
        turn.fallback = FallbackReason::TruncatedWindow;
    } else if (sign * (theta - Ideal(c.params, Evaluate(c.track, turn.begin)).yaw.x) < .5) {
        turn.fallback = FallbackReason::ShortApproach;
    } else if (CheckJoin(approach, sign, theta)) {
        std::vector<LockPiece> pieces{approach};
        const auto append = [&](LockPhase phase, TimeNs dt, double accel) {
            const auto prior = pieces.back();
            LockPiece piece{prior.end, prior.end + dt, prior.to, {}, phase, sign * accel};
            piece.to = SamplePiece(piece, piece.end);
            pieces.push_back(piece);
        };
        append(LockPhase::Coast, turn.lag, 0);
        // Quantize the boundaries to integer ns; absorb sub-ns rounding in acceleration
        // so the hold begins at exactly zero angular velocity.
        const auto brakeNs = ToTimeNs(v0 / B);
        append(LockPhase::Brake, brakeNs, -v0 / Seconds(brakeNs));
        const double peak = sign * (pieces.back().to.x - theta);
        append(LockPhase::Hold, ToTimeNs(H), 0);
        const auto tryV = [&](double v) {
            pieces.resize(4);
            const auto accelNs = ToTimeNs(v / A);
            append(LockPhase::CatchAccel, accelNs, -v / Seconds(accelNs));
            const double vf = std::min(v - 2, Clamp(-sign * Ideal(c.params, Evaluate(c.track, pieces.back().end)).yaw.v, 18, 33));
            const auto decelNs = ToTimeNs((v - vf) / F);
            append(LockPhase::CatchDecel, decelNs, (v - vf) / Seconds(decelNs));
            const auto catchEnd = pieces.back();
            for (TimeNs d = 220 * kStep; d <= 500 * kStep && catchEnd.end + d <= hi; d += 20 * kStep) {
                const TimeNs end = catchEnd.end + d;
                LockPiece blend{catchEnd.end, end, catchEnd.to, SampleCruise(c, end).yaw, LockPhase::Blend};
                if (!CheckJoin(blend)) continue;
                turn.end = end;
                turn.actualPeak = peak;
                turn.catchTargetDelta = catchEnd.to.x - Ideal(c.params, Evaluate(c.track, catchEnd.end)).yaw.x;
                turn.catchCruiseDelta = catchEnd.to.x - SampleCruise(c, catchEnd.end).yaw.x;
                pieces.push_back(blend);
                turn.pieces = std::move(pieces);
                return true;
            }
            return false;
        };
        if (tryV(nominalV)) return turn;
        std::array<int, 22> candidates{};
        std::iota(candidates.begin(), candidates.end(), 27);
        std::stable_sort(candidates.begin(), candidates.end(), [nominalV](int a, int b) {
            return std::abs(a - nominalV) < std::abs(b - nominalV);
        });
        for (int v : candidates) if (tryV(v)) return turn;
    }
    if (turn.fallback == FallbackReason::None) turn.fallback = FallbackReason::NoFeasibleJoin;
    turn.begin = lo;
    turn.end = hi;
    if (lo < turn.lag && turn.lag < hi && std::abs(Ideal(c.params, Evaluate(c.track, 0)).yaw.v) > 1e-4) {
        throw std::invalid_argument("HumanLockV1 fallback would cross a discontinuous lag boundary");
    }
    turn.actualPeak = -std::numeric_limits<double>::infinity();
    for (TimeNs at = lo;; at = std::min(at + kStep, hi)) {
        const auto node = FallbackAt(c, turn, at);
        if (!std::isfinite(node.x) || !std::isfinite(node.v)) throw std::invalid_argument("invalid HumanLockV1 fallback");
        turn.actualPeak = std::max(turn.actualPeak, sign * (node.x - theta));
        if (at == hi) break;
    }
    return turn;
}
} // namespace

uint64_t SplitMix64(uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}
uint64_t MotionPairSeed(uint64_t root, uint64_t trialPair) noexcept {
    return SplitMix64(SplitMix64(root) ^ trialPair);
}
std::string_view LockStyleName(LockStyle style) noexcept {
    return style == LockStyle::HumanLockV1 ? "HumanLockV1" : "Perfect";
}
std::string_view LockPhaseName(LockPhase phase) noexcept {
    constexpr std::string_view names[] = {"Cruise", "Approach", "Coast", "Brake", "Hold", "CatchAccel", "CatchDecel", "Blend", "Fallback"};
    return names[static_cast<unsigned>(phase)];
}

AngularNode SamplePiece(const LockPiece& p, TimeNs t) noexcept {
    const double dt = Seconds(t - p.begin);
    if (p.phase == LockPhase::Approach || p.phase == LockPhase::Blend) {
        return At(Hermite(p.from, p.to, p.end - p.begin), dt / Seconds(p.end - p.begin));
    }
    return {p.from.x + (p.from.v + .5 * p.acceleration * dt) * dt, p.from.v + p.acceleration * dt};
}

LockNode SampleCruise(const HumanCurve& c, TimeNs t) noexcept {
    t = std::clamp<TimeNs>(t, 0, c.duration);
    const auto i = static_cast<size_t>(t / kStep);
    if (i + 1 >= c.grid.size()) return c.grid.back();
    const double u = static_cast<double>(t % kStep) / kStep;
    return {At(Hermite(c.grid[i].yaw, c.grid[i + 1].yaw, kStep), u),
            At(Hermite(c.grid[i].pitch, c.grid[i + 1].pitch, kStep), u)};
}

HumanCurve BakeHumanLock(const CompiledTrack& track, const HumanParams& params, uint64_t pairSeed, TimeNs duration) {
    const auto valid = [](std::optional<double> v, double lo, double hi) { return !v || (*v >= lo && *v <= hi); };
    if (track.spec.kind != PathKind::LegacySine || track.spec.omega == 0 || track.spec.amp == 0 || duration <= 0 || duration > track.duration ||
        Seconds(duration) > 600 || track.spec.z - params.eyeZ <= .1 ||
        !(std::abs(params.eyeZ) < 1000 && std::abs(params.eyeX) < 1000) ||
        !valid(params.latency, .08, .16) || !valid(params.hold, .04, .1) || !valid(params.brake, 450, 620)) {
        throw std::invalid_argument("HumanLockV1 requires a bounded passive LegacySine plan and supported parameters");
    }
    const auto& p = params.profile.values;
    // Limits of the numerical bake, not of the PLAN metadata reader.
    const auto ordered = [&](size_t i) { return p[i] <= p[i+1] && p[i+1] <= p[i+2] && p[i] < p[i+2]; };
    if (!std::isfinite(params.eyeY) || !std::ranges::all_of(p, [](double v) { return v >= 1e-3 && v <= 1e6; }) ||
        !ordered(5) || !ordered(8) || !ordered(13) || !(p[11] < p[12] && p[16] < p[17] && p[18] < p[19])) {
        throw std::invalid_argument("HumanLockV1 profile is outside the numerical bake limits");
    }
    HumanCurve c{track, params, pairSeed, duration, {}, {}};
    const Stream yaw(pairSeed, 2), nudges(pairSeed, 3), pitch(pairSeed, 4), turns(pairSeed, 5);
    struct Nudge { double start = -2, width = 0, amplitude = 0; };
    const auto nextNudge = [&nudges](double previous, uint64_t i) {
        const uint64_t j = 4 * i;
        return Nudge{previous + .25 - std::log(nudges.U(j)) / .7, std::lerp(.12, .28, nudges.U(j + 1)),
            (nudges.U(j + 2) < .5 ? -1 : 1) * std::lerp(.12, .42, nudges.U(j + 3))};
    };
    uint64_t nudgeId = 0;
    auto next = nextNudge(-2, nudgeId++);
    Nudge active, previous;
    const double yr = std::exp(-kH / (p[0] / 1000)), yf = std::exp(-kH / (p[2] / 1000));
    const double er = std::exp(-kH / (p[4] / 1000));
    const double pr = std::exp(-kH / (p[20] / 1000)), pf = std::exp(-kH / (p[22] / 1000));
    const double ySigma = p[1] * std::sqrt(1 - yr * yr), pSigma = p[21] * std::sqrt(1 - pr * pr);
    double yu = 0, ylp = 0, e = 0, pu = 0, plp = 0;
    const auto last = (duration + kStep - 1) / kStep;
    c.grid.resize(static_cast<size_t>(last + 1));
    std::vector<std::array<double, 2>> noise(c.grid.size());
    for (TimeNs i = -kWarmup / kStep; i <= last; ++i) {
        const auto t = i * kStep;
        const double sec = Seconds(t);
        const auto ideal = Ideal(params, Evaluate(track, t));
        if (sec >= next.start) {
            previous = active;
            active = next;
            next = nextNudge(active.start, nudgeId++);
        }
        if (i >= 0) {
            // Minimum separation .25s permits a small overlap with a .28s nudge.
            const auto nudgeAt = [sec](Nudge n) {
                const double u = n.width > 0 ? (sec - n.start) / n.width : -1;
                if (u <= 0 || u >= 1) return 0.;
                const double b = std::sin(kPi * u);
                return n.amplitude * b * b;
            };
            const double s = Smooth(sec / .15);
            const auto index = static_cast<size_t>(i);
            noise[index] = {s * (e + nudgeAt(active) + nudgeAt(previous)), s * Clamp(plp, -.65, .65)};
            c.grid[index] = ideal;
        }
        const auto j = static_cast<uint64_t>(i + kWarmup / kStep);
        e = er * e + .18 * (1 - er) * ideal.yaw.v * Clamp(ylp, -p[3], p[3]);
        yu = yr * yu + ySigma * yaw.Normal(j);
        ylp = yf * ylp + (1 - yf) * yu;
        pu = pr * pu + pSigma * pitch.Normal(j);
        plp = pf * plp + (1 - pf) * pu;
    }
    for (size_t i = 0; i < c.grid.size(); ++i) {
        auto& node = c.grid[i];
        const size_t lo = i == 0 ? 0 : i - 1, hi = std::min(i + 1, c.grid.size() - 1);
        const double d = static_cast<double>(hi - lo) * kH;
        node.yaw.x += noise[i][0];
        const double rawPitch = node.pitch.x + noise[i][1];
        node.pitch.x = Clamp(rawPitch, -85, 85);
        if (i != 0) {
            node.yaw.v += (noise[hi][0] - noise[lo][0]) / d;
            node.pitch.v = rawPitch != node.pitch.x ? 0 : node.pitch.v + (noise[hi][1] - noise[lo][1]) / d;
        }
        // Bound both Hermite Bezier control points without clamping the sampled curve
        // (a sample-time clamp could introduce a derivative discontinuity).
        const double maxPitchRate = 3 * (85 - std::abs(node.pitch.x)) / kH;
        node.pitch.v = Clamp(node.pitch.v, -maxPitchRate, maxPitchRate);
    }
    const auto lastTurn = std::lower_bound(track.turns.begin(), track.turns.end(), duration,
        [](const TurnEvent& event, TimeNs t) { return event.time < t; });
    for (auto it = track.turns.begin(); it != lastTurn; ++it) {
        const TimeNs lo = it == track.turns.begin() ? 0 : std::midpoint((it - 1)->time, it->time);
        const TimeNs hi = it + 1 == lastTurn ? duration : std::midpoint(it->time, (it + 1)->time);
        c.turns.push_back(BakeTurn(c, *it, lo, hi, turns));
    }
    return c;
}

LockSample Sample(const HumanCurve& c, TimeNs elapsed) noexcept {
    const TimeNs t = std::clamp<TimeNs>(elapsed, 0, c.duration);
    auto pose = SampleCruise(c, t);
    LockPhase phase = LockPhase::Cruise;
    const auto turn = std::upper_bound(c.turns.begin(), c.turns.end(), t,
        [](TimeNs at, const LockTurn& e) { return at < e.begin; });
    if (turn != c.turns.begin() && t < (turn - 1)->end) {
        const auto& e = *(turn - 1);
        if (e.fallback != FallbackReason::None) {
            pose.yaw = FallbackAt(c, e, t);
            phase = LockPhase::Fallback;
        } else {
            const auto piece = std::upper_bound(e.pieces.begin(), e.pieces.end(), t,
                [](TimeNs at, const LockPiece& p) { return at < p.end; });
            pose.yaw = SamplePiece(*piece, t);
            phase = piece->phase;
        }
    }
    const auto target = Evaluate(c.track, t);
    const auto ideal = Ideal(c.params, target);
    return {pose.yaw.x, pose.pitch.x, pose.yaw.v, pose.pitch.v,
            pose.yaw.x - ideal.yaw.x, pose.pitch.x - ideal.pitch.x, target, phase};
}

LockPlan MakeLockPlan(const TrajectorySpec& spec, LockStyle style, uint64_t pairSeed, TimeNs duration,
                      const HumanParams& params, bool passive) {
    if (style == LockStyle::HumanLockV1 && !passive) throw std::invalid_argument("HumanLockV1 is passive only");
    LockPlan plan{style, pairSeed, Compile(spec, {}, duration), params, {}};
    if (style == LockStyle::HumanLockV1) plan.curve = BakeHumanLock(plan.track, params, pairSeed, duration);
    return plan;
}

LockSample QueryLock(const LockPlan& plan, TimeNs elapsed) {
    if (plan.style == LockStyle::HumanLockV1) return Sample(plan.curve.value(), elapsed);
    const auto target = Evaluate(plan.track, elapsed);
    const auto pose = Ideal(plan.params, target);
    return {pose.yaw.x, pose.pitch.x, pose.yaw.v, pose.pitch.v, 0, 0, target, LockPhase::Cruise};
}

} // namespace vrr::core
