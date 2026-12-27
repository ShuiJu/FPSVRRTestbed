#include "vrr/core/PracticePlan.hpp"
#include "vrr/core/HumanLock.hpp"

#include <limits>
#include <stdexcept>
#include <tuple>

namespace vrr::core {
namespace {
constexpr double inf = std::numeric_limits<double>::infinity();
using Point = TargetPoint3D;
Point operator-(Point a, Point b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Point operator+(Point a, Point b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Point operator*(Point a, double s) { return {a.x*s,a.y*s,a.z*s}; }
double Dot(Point a, Point b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Point Unit(Point d) { const auto n = std::hypot(d.x,d.y,d.z); return n > 0 ? d*(1/n) : Point{}; }
double Sphere(const AimRay& r, const TargetState& t) {
    const auto d = t.head-r.eye;
    const double b = Dot(d,r.direction), c = Dot(d,d)-t.radius*t.radius;
    const double delta = b*b-c;
    if (delta < 0 || !t.enabled || Dot(r.direction,r.direction) == 0) return inf;
    const double root = std::sqrt(delta);
    if (b-root >= 0) return b-root;
    return b+root >= 0 ? b+root : inf;
}
double Box(const WallBox& box, const AimRay& ray) {
    const double o[]{ray.eye.x,ray.eye.y,ray.eye.z}, d[]{ray.direction.x,ray.direction.y,ray.direction.z};
    double lo = 0, hi = inf;
    for (size_t i = 0; i != 3; ++i) {
        double a = box.bounds[i], b = box.bounds[i+3];
        if (d[i] == 0) { if (o[i] < a || o[i] > b) return inf; continue; }
        a = (a-o[i])/d[i]; b = (b-o[i])/d[i];
        if (a > b) std::swap(a,b);
        lo = std::max(lo,a); hi = std::min(hi,b);
        if (lo > hi) return inf;
    }
    return lo;
}
struct Draws {
    uint64_t key, slot = 0;
    double Uniform() {
        return std::min((static_cast<double>(SplitMix64(key + slot++) >> 11)+.5)*0x1p-53, std::nextafter(1.,0.));
    }
    double In(double lo, double hi) { return std::lerp(lo,hi,Uniform()); }
    double Exp(double mean, double lo, double hi) {
        return lo-mean*std::log1p(-Uniform()*(-std::expm1(-(hi-lo)/mean)));
    }
};
struct Builder {
    std::vector<Segment> keys;
    TimeNs time = 0;
    double x = 0, v = 0;
    void Add(TimeNs dt, double a, uint32_t id) {
        if (dt <= 0) return;
        keys.push_back({time,time+dt,x,v,a,id});
        const auto sec = Seconds(dt);
        x += (v+.5*a*sec)*sec; v += a*sec; time += dt;
    }
    void AddSec(double dt, double a, uint32_t id) { Add(ToTimeNs(dt),a,id); }
    void ToSpeed(double speed, double rate, uint32_t id, TimeNs limit) {
        const auto dt = ToTimeNs(std::abs(speed-v)/rate);
        if (dt > 0) Add(std::min(dt,limit),(speed-v)/Seconds(dt),id);
        // Snap completed phases, including changes smaller than half a nanosecond.
        // A truncated phase must keep its actual residual velocity.
        if (dt <= limit) v = speed;
    }
};
double StepCs2Speed(double speed, double targetSpeed, double dt) {
    double v = speed;
    if (v > 0.1 * kCs2UnitMeters) {
        const double control = std::max(v, kCs2StopSpeed);
        v = std::max(0.0, v - control * kCs2Friction * dt);
    }
    const double add = targetSpeed - v;
    if (add > 0.0) {
        v += std::min(add, kCs2Accelerate * dt * targetSpeed);
    }
    return v;
}

template<class Emit>
double WalkPull(double length, Emit&& emit) {
    double dist = 0.0;
    double cur = 0.0;
    while (dist < length - 1e-12) {
        const double rem = length - dist;
        if (cur >= kPracticeV - 1e-9) {
            emit(rem / kPracticeV, 0.0, true, false);
            return kPracticeV;
        }
        const double next = StepCs2Speed(cur, kPracticeV, kCs2TickSec);
        const double aMag = (next - cur) / kCs2TickSec;
        const double stepDist = 0.5 * (cur + next) * kCs2TickSec;
        if (stepDist >= rem) {
            const double dt = aMag > 1e-12
                ? (-cur + std::sqrt(cur * cur + 2.0 * aMag * rem)) / aMag
                : (rem / std::max(cur, 1e-12));
            emit(dt, aMag, false, true);
            return cur + aMag * dt;
        }
        emit(kCs2TickSec, aMag, false, false);
        cur = next;
        dist += stepDist;
    }
    return cur;
}

void Pull(Builder& b, double length, int side, uint32_t id) {
    WalkPull(length, [&](double dt, double aMag, bool cruise, bool partial) {
        if (cruise) b.Add(ToTimeNs(dt), 0.0, id);
        else if (partial) b.Add(std::max<TimeNs>(1, ToTimeNs(dt)), side * aMag, id);
        else b.Add(kCs2TickNs, side * aMag, id);
    });
    // Instant counter-strafe stop at peak peek offset; position b.x remains continuous.
    b.v = 0.0;
}
template<class Pred>
TimeNs FirstTrue(TimeNs lo, TimeNs hi, Pred pred) {
    while (lo < hi) {
        const auto m = lo+(hi-lo)/2;
        if (pred(m)) hi = m; else lo = m+1;
    }
    return lo;
}
// With the fixed eye and head below the wall top, the front side edge is
// the silhouette tangent. Full ray/box checks are used for center and disk.
bool PastTangent(const PracticePlan& p, const TargetState& t) {
    const auto& w = p.wall->bounds;
    const double m = w[3]/w[2];
    return std::abs(t.head.x)-m*t.head.z+t.radius*std::hypot(1.,m) > 0;
}
void Cover(PracticePlan& p, Builder& b, Draws& rng) {
    p.wall = CoverWall(p.task.depth);
    const auto hidden = ToTimeNs(.45+rng.Exp(.65,0,1.95));
    const double length = rng.In(1.85,2.85), hold = rng.In(.10,.35);
    const bool retract = rng.Uniform() < .5;
    b.Add(hidden,0,0);
    p.catchTrial = rng.Uniform() < .15 && p.task.allowCatch;
    if (p.catchTrial) { b.Add(kPeekFollowup+ToTimeNs(.5),0,0); return; }
    p.events.push_back({hidden,1,PracticeEventKind::Start});
    Pull(b,length,p.side,1);
    p.stop = b.time;
    p.lowSpeed = b.time;
    p.events.push_back({b.time,2,PracticeEventKind::Stop,b.time,{},static_cast<double>(p.side)});
    // Query the same quantized, compiled polynomial used by the renderer.
    CompiledTrack path{p.track.spec,b.keys,{},b.time};
    const auto at = [&](TimeNs t) { return Evaluate(path,t); };
    p.firstSilhouette = FirstTrue(hidden,b.time,[&](TimeNs t) { return PastTangent(p,at(t)); });
    const size_t di = static_cast<size_t>(
        std::find(kPracticeDepths.begin(), kPracticeDepths.end(), p.task.depth) - kPracticeDepths.begin());
    const double m = p.wall->bounds[3] / p.wall->bounds[2];
    const double bodyEff = std::max(p.side < 0 ? p.task.bodyClearance[di].left : p.task.bodyClearance[di].right,
                                    kAgentHeadRadiusM * std::hypot(1.0, m));
    p.firstBodySilhouette = FirstTrue(hidden, b.time, [&](TimeNs t) {
        const auto h = at(t).head;
        return std::abs(h.x) - m * h.z + bodyEff > 0;
    });
    p.firstHead10 = FirstTrue(hidden,b.time,[&](TimeNs t) { return SampleExposure(*p.wall,at(t),p.eye).fraction >= .1; });
    p.firstCenter = FirstTrue(hidden,b.time,[&](TimeNs t) { return SampleExposure(*p.wall,at(t),p.eye).center; });
    b.AddSec(hold,0,2);
    if (retract) {
        p.events.push_back({b.time,3,PracticeEventKind::Retract});
        Pull(b,length,-p.side,3);
    }
    b.Add(*p.firstHead10+kPeekFollowup-b.time,0,4);
}
// Advance toward a requested velocity using CS2 64-tick ground acceleration.
// Counter-strafing (reversal or goal==0) stops instantly without braking distance.
void Drive(Builder& b, double goal, TimeNs dt, uint32_t id) {
    if (dt <= 0) return;
    if (goal == 0.0) {
        b.v = 0.0;
        b.Add(dt, 0.0, id);
        return;
    }
    if (b.v * goal < 0.0) b.v = 0.0;
    const double sign = goal < 0.0 ? -1.0 : 1.0;
    const double targetMag = std::abs(goal);
    const TimeNs until = b.time + dt;
    while (b.time < until) {
        const TimeNs stepNs = std::min(until - b.time, kCs2TickNs);
        const double stepSec = Seconds(stepNs);
        const double cur = std::abs(b.v);
        if (std::abs(cur - targetMag) <= 1e-9) {
            b.v = sign * targetMag;
            b.Add(until - b.time, 0.0, id);
            break;
        }
        double next = cur;
        if (cur < targetMag) {
            next = StepCs2Speed(cur, targetMag, stepSec);
        } else {
            const double control = std::max(cur, kCs2StopSpeed);
            next = std::max(targetMag, cur - control * kCs2Friction * stepSec);
        }
        b.Add(stepNs, sign * (next - cur) / stepSec, id);
        if (std::abs(next - targetMag) <= 1e-9) b.v = sign * targetMag;
    }
}
bool Safe(const Builder& b, double goal, TimeNs dt) {
    constexpr double limit = 2.8-1e-8;
    Builder candidate{{},0,b.x,b.v};
    Drive(candidate,goal,dt,0);
    if (std::abs(candidate.x) > limit) return false;
    return std::all_of(candidate.keys.begin(),candidate.keys.end(),[&](const Segment& k) {
        return std::abs(k.x0) <= limit;
    });
}
void Adad(PracticePlan& p, Builder& b, Draws& rng) {
    b.x = rng.In(-.4,.4);
    int sign = p.side;
    const auto duration = ToTimeNs(p.task.adadSeconds);
    while (b.time < duration) {
        const auto id = static_cast<uint32_t>(++p.commands);
        const auto begin = b.time;
        const double before = b.v;
        const auto ms = std::min(ToTimeNs(rng.Exp(.3,.18,.55)),duration-begin);
        const double decision = rng.Uniform();
        const bool pause = id > 1 && decision >= .85;
        if (pause) {
            const auto dt = std::min(ToTimeNs(rng.In(.05,.18)),duration-begin);
            Drive(b,0,dt,id);
            p.events.push_back({begin,id,PracticeEventKind::Stop,begin,{},0,false,true});
            continue;
        }
        const int chosen = id == 1 || decision >= .60 ? sign : -sign;
        const double z = p.task.depth;
        const auto speed = [&] { return std::min(kPracticeV,rng.In(15,35)*(kPi/180)*z*(1+(b.x/z)*(b.x/z))); };
        double goal = 0;
        bool forced = false;
        for (int attempt = 0; attempt < 8; ++attempt) {
            const double trial = chosen*speed();
            if (Safe(b,trial,ms)) { goal = trial; break; }
        }
        if (goal == 0) {
            forced = true; ++p.forcedCommands;
            const double trial = -chosen*speed();
            if (Safe(b,trial,ms)) goal = trial;
        }
        const size_t firstSeg = b.keys.size();
        Drive(b,goal,ms,id);
        if (goal == 0) {
            p.events.push_back({begin,id,PracticeEventKind::Stop,begin,{},0,forced});
            continue;
        }
        const bool turn = before*goal < 0;
        PracticeEvent event{begin,id,
            turn ? PracticeEventKind::Turn : PracticeEventKind::Start,begin,{},turn ? (before > 0 ? 1. : -1.) : 0.,forced};
        if (turn || before == 0) {
            const double thresh = 0.2 * std::abs(goal);
            for (size_t si = firstSeg; si < b.keys.size(); ++si) {
                const auto& seg = b.keys[si];
                const double v0 = std::abs(seg.v0);
                const double segSec = Seconds(seg.end - seg.begin);
                const double v1 = std::abs(seg.v0 + seg.a * segSec);
                if (v1 >= thresh && std::abs(seg.a) > 1e-12) {
                    const double dtCross = std::clamp((thresh - v0) / std::abs(seg.a), 0.0, segSec);
                    event.twentyPct = seg.begin + ToTimeNs(dtCross);
                    break;
                }
            }
        }
        p.events.push_back(event);
        sign = goal < 0 ? -1 : 1;
    }
}
} // namespace

PeekProfile CompilePeekProfile(double length) {
    if (!(length > 0 && std::isfinite(length))) throw std::invalid_argument("invalid pull length");
    double accelTime = 0.0;
    double cruiseTime = 0.0;
    const double cur = WalkPull(length, [&](double dt, double, bool cruise, bool) {
        if (cruise) cruiseTime += dt;
        else accelTime += dt;
    });
    return {cur, accelTime, cruiseTime, 0.0};
}
WallBox CoverWall(double depth) {
    const auto z = .75*depth;
    return {{-.9,0,z-.05,.9,2.4,z+.05},11};
}
PracticePlan BuildPractice(TaskSpec task, uint64_t seed) {
    if ((task.kind != PathKind::CoverPeek && task.kind != PathKind::ReactiveADAD) ||
        task.side < -1 || task.side > 1 || !(task.adadSeconds >= 6 && task.adadSeconds <= 10) ||
        (task.simpleRt && (task.kind != PathKind::CoverPeek || !task.side)))
        throw std::invalid_argument("invalid practice task");
    for (const auto& clearance : task.bodyClearance) {
        if (!std::isfinite(clearance.left) || !std::isfinite(clearance.right) ||
            clearance.left < 0.0 || clearance.right < 0.0)
            throw std::invalid_argument("invalid body clearance");
    }
    Draws rng{SplitMix64(seed ^ 1)};
    const auto depthIndex = static_cast<size_t>(rng.In(0,3));
    if (task.depth == 0) task.depth = kPracticeDepths[depthIndex];
    const auto depth = std::find(kPracticeDepths.begin(),kPracticeDepths.end(),task.depth);
    if (depth == kPracticeDepths.end()) throw std::invalid_argument("invalid practice depth stratum");
    PracticePlan p;
    p.task = task;
    const int side = rng.Uniform() < .5 ? -1 : 1;
    p.side = task.side ? task.side : side;
    p.track.spec = {1,task.kind,static_cast<MovingTargetId>(depth-kPracticeDepths.begin()),seed,0,1,0,1.60,task.depth};
    Builder b;
    if (task.kind == PathKind::CoverPeek) Cover(p,b,rng); else Adad(p,b,rng);
    p.track.spec.baseX = b.keys.front().x0;
    p.track = Compile(p.track.spec,b.keys,b.time);
    return p;
}
SceneSample PracticeScene(PathKind kind, std::optional<WallBox> wall, TargetState t) {
    SceneSample s{};
    s.practice = kind == PathKind::CoverPeek || kind == PathKind::ReactiveADAD;
    s.wall = wall; s.practiceTarget = t;
    for (auto& f : s.fixed) f.enabled = false;
    for (auto& m : s.moving) m.enabled = false;
    return s;
}
SceneSample SamplePractice(const PracticePlan& p, TimeNs t) {
    auto state = Evaluate(p.track,t);
    state.enabled = !p.catchTrial;
    return PracticeScene(p.task.kind,p.wall,state);
}
AimRay AimFromAngles(Eye e, double yaw, double pitch) {
    yaw *= kPi/180; pitch *= kPi/180;
    const auto cp = std::cos(pitch);
    return {e,{cp*std::sin(yaw),std::sin(pitch),cp*std::cos(yaw)}};
}
ShotResult EvaluateShot(const SceneSample& s, const AimRay& aim) {
    const AimRay ray{aim.eye,Unit(aim.direction)};
    double t = inf;
    if (s.practice) t = Sphere(ray,s.practiceTarget);
    else {
        for (const auto& v : s.fixed) t = std::min(t,Sphere(ray,v));
        for (const auto& v : s.moving) t = std::min(t,Sphere(ray,v));
    }
    if (t == inf) return ShotResult::Miss;
    return s.wall && Box(*s.wall,ray) <= t ? ShotResult::Occluded : ShotResult::Hit;
}
Exposure SampleExposure(const WallBox& w, const TargetState& t, Eye e) {
    if (!t.enabled) return {};
    const auto d = t.head-e;
    const auto f = Unit(d), u = Unit({f.z,0,-f.x});
    const Point v{f.y*u.z,f.z*u.x-f.x*u.z,-f.y*u.x};
    const auto visible = [&](Point dir) {
        const AimRay ray{e,Unit(dir)};
        const double hit = Sphere(ray,t);
        return hit < inf && hit < Box(w,ray);
    };
    const double distance2 = Dot(d,d);
    if (distance2 <= t.radius*t.radius) return {1,true};
    const auto r = t.radius/std::sqrt(distance2-t.radius*t.radius);
    int n = 0, seen = 0;
    for (int i = -8; i <= 8; ++i) for (int j = -8; j <= 8; ++j) {
        if (i*i+j*j >= 64) continue;
        ++n; seen += visible(f+u*(r*i/8)+v*(r*j/8));
    }
    return {static_cast<double>(seen)/n,visible(d)};
}
} // namespace vrr::core
