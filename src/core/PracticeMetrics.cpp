#include "vrr/core/PracticeMetrics.hpp"

namespace vrr::core {
namespace {
constexpr TimeNs ms = 1'000'000;
constexpr auto rad = kPi/180;
struct Integral {
    TimeNs valid = 0, on = 0;
    double square = 0, peak = 0;
    void Add(TimeNs dt, const TrackingPoint& p) {
        if (!p.hittable) return;
        valid += dt; if (p.onHead) on += dt;
        square += Seconds(dt)*p.angular*p.angular; peak = std::max(peak,p.angular);
    }
    void Finish(std::optional<double>& onHead, std::optional<double>& rms) const {
        if (!valid) return;
        onHead = 100.*static_cast<double>(on)/static_cast<double>(valid);
        rms = std::sqrt(square/Seconds(valid));
    }
};
AimRay Aim(const PracticePlan& plan, const InputPose& pose) { return AimFromAngles(plan.eye,pose.yaw,pose.pitch); }
TrackingPoint Measure(const PracticePlan& plan, const SceneSample& scene, const InputPose& pose) {
    return MeasureTracking(scene,Aim(plan,pose),pose.yaw,pose.pitch);
}
bool AppliedMouse(const RawPacket& p) {
    return p.kind == PacketKind::Mouse && (p.flags & Applied);
}
std::array<std::optional<TimeNs>,3> Quantile(std::vector<TimeNs> values, size_t denominator) {
    std::array<std::optional<TimeNs>,3> q{};
    if (denominator < 5) return q;
    std::sort(values.begin(),values.end());
    size_t i = 0;
    for (const size_t pct : {50,90,95}) {
        const auto rank = (pct*denominator+99)/100;
        if (rank <= values.size()) q[i] = values[rank-1];
        ++i;
    }
    return q;
}
} // namespace

TrackingPoint MeasureTracking(const SceneSample& scene, const AimRay& aim, double yaw, double pitch) {
    const auto& t = scene.practiceTarget;
    const auto& f = aim.direction;
    const TargetPoint3D d{t.head.x-aim.eye.x,t.head.y-aim.eye.y,t.head.z-aim.eye.z};
    const double dist = std::hypot(d.x,d.y,d.z);
    const double idealYaw = std::atan2(d.x,d.z)/rad;
    const double idealPitch = std::atan2(d.y,std::hypot(d.x,d.z))/rad;
    const double angular = std::atan2(std::hypot(f.y*d.z-f.z*d.y,f.z*d.x-f.x*d.z,f.x*d.y-f.y*d.x),
        f.x*d.x+f.y*d.y+f.z*d.z)/rad;
    const double radius = std::asin(dist > t.radius ? t.radius/dist : 1.)/rad;
    const bool hittable = t.enabled && (!scene.wall || EvaluateShot(scene,{aim.eye,d}) == ShotResult::Hit);
    const auto horizontal2 = d.x*d.x+d.z*d.z;
    const auto yawRate = horizontal2 > 0 ? (d.z*t.velocity.x-d.x*t.velocity.z)/horizontal2/rad : 0.;
    return {angular,std::remainder(yaw-idealYaw,360.),pitch-idealPitch,radius > 0 ? angular/radius : 0,
        idealYaw,yawRate,hittable,hittable && angular <= radius && (!scene.wall || EvaluateShot(scene,aim) == ShotResult::Hit)};
}

EpisodeMetrics ScoreEpisode(const PracticePlan& plan, const InputTimeline& input) {
    EpisodeMetrics out;
    out.kind = plan.task.kind; out.depth = plan.task.depth; out.side = plan.side;
    out.catchTrial = plan.catchTrial; out.simpleRt = plan.task.simpleRt;
    out.valid = input.valid && input.hz > 0 && (!(input.automatic || input.perfectLock) ||
        (plan.task.kind == PathKind::ReactiveADAD && input.packets.empty()));
    out.complete = input.duration >= plan.track.duration;
    out.commands = plan.commands; out.forcedCommands = plan.forcedCommands;
    out.tGeo = plan.firstHead10; out.tBodySilhouette = plan.firstBodySilhouette; out.tSilhouette = plan.firstSilhouette; out.tCenter = plan.firstCenter;
    const auto end = std::clamp(input.duration,TimeNs{0},plan.track.duration);
    const bool cover = plan.task.kind == PathKind::CoverPeek;
    if (out.tGeo && *out.tGeo <= end) {
        out.followup = std::min(kPeekFollowup,end-*out.tGeo);
        // Sample and submit are independent observations. A failed submit does not invent a timestamp.
        for (const auto& frame : input.frames) if (frame.sample >= *out.tGeo && frame.sample <= end &&
            SampleExposure(*plan.wall,Evaluate(plan.track,frame.sample),plan.eye).fraction >= .1) {
            if (!out.tSample) out.tSample = frame.sample;
            if (frame.present) { out.tPresent = frame.present; break; }
        }
    }
    if (!out.valid) return out;
    std::vector<const RawPacket*> packets;
    std::vector<TimeNs> breaks{0,end};
    uint64_t last = kEmptySequence;
    for (const auto& p : input.packets) {
        const auto at = TickToNs(p.tick,input.hz);
        if (p.tick < 0 || at > end || (last != kEmptySequence && p.seq <= last)) continue;
        last = p.seq;
        if (!AppliedMouse(p)) continue;
        packets.push_back(&p); breaks.push_back(at);
    }
    for (const auto& k : plan.track.keys) if (k.end < end) breaks.push_back(k.end);
    for (const auto& e : plan.events) for (auto t : {e.time,e.command,e.time+80*ms,e.time+250*ms,e.time+300*ms,e.time+500*ms})
        if (t <= end) breaks.push_back(t);
    for (TimeNs t = ms; t < end; t += ms) breaks.push_back(t);
    if (out.tCenter && *out.tCenter <= end) breaks.push_back(*out.tCenter);
    std::sort(breaks.begin(),breaks.end()); breaks.erase(std::unique(breaks.begin(),breaks.end()),breaks.end());

    auto pose = input.initial, submittedPose = input.initial;
    size_t next = 0, nextFrame = 0, submittedPrefix = 0;
    std::optional<TimeNs> lastFire, lastSubmitted, lockStart;
    const auto observeFrames = [&](TimeNs now) {
        while (nextFrame < input.frames.size()) {
            const auto& frame = input.frames[nextFrame];
            if (frame.present && *frame.present > now) break;
            if (frame.present) {
                lastSubmitted = frame.sample;
                if (input.perfectLock) {
                    const auto camera = ComputeCameraLookAtPoint(plan.eye.x,plan.eye.z,Evaluate(plan.track,frame.sample).head,plan.eye.y);
                    submittedPose.yaw = camera.yawDeg; submittedPose.pitch = camera.pitchDeg;
                } else if (input.automatic) {
                    const auto camera = QueryCausalTracker(*input.automatic,frame.sample);
                    submittedPose.yaw = camera.yaw; submittedPose.pitch = camera.pitch;
                } else if (frame.lastSeq != kEmptySequence) {
                    // Same-tick packets can straddle two contents; use the recorded prefix.
                    for (; submittedPrefix < packets.size() && packets[submittedPrefix]->seq <= frame.lastSeq; ++submittedPrefix)
                        ApplyPacket(submittedPose,*packets[submittedPrefix],input.sensitivity,input.mYaw,input.mPitch);
                }
            }
            ++nextFrame;
        }
    };
    Integral world, submitted;
    auto& slices = out.tracking;
    slices.reserve(breaks.size());
    for (size_t i = 0; i < breaks.size(); ++i) {
        const auto now = breaks[i];
        observeFrames(now);
        for (; next < packets.size() && TickToNs(packets[next]->tick,input.hz) <= now; ++next) {
            const auto& p = *packets[next];
            ApplyPacket(pose,p,input.sensitivity,input.mYaw,input.mPitch);
            if (!(p.buttons & 1u) || (p.flags & Ambiguous)) continue;
            const bool cooldown = lastFire && now-*lastFire < 150*ms;
            const auto actual = EvaluateShot(SamplePractice(plan,now),Aim(plan,pose));
            const auto proxy = lastSubmitted ? std::optional(EvaluateShot(SamplePractice(plan,*lastSubmitted),Aim(plan,submittedPose))) : std::nullopt;
            const bool pre = cover && !plan.catchTrial &&
                now < out.tGeo.value_or(end)+100*ms;
            const bool fired = !cooldown && !(cover && out.timeToKill);
            out.clicks.push_back({now,p.seq,actual,proxy,pre,cooldown,fired});
            if (!fired) continue;
            lastFire = now;
            if (plan.catchTrial) out.falseAlarm = true;
            if (!out.tDown) {
                out.tDown = now;
                out.prepress = pre;
                out.firstShotHit = actual == ShotResult::Hit;
                if (out.tSample) out.rtFromSample = now-*out.tSample;
                if (out.tPresent) out.rtFromPresent = now-*out.tPresent;
                out.prepressSample = out.rtFromSample && *out.rtFromSample < 100*ms;
                out.prepressPresent = out.rtFromPresent && *out.rtFromPresent < 100*ms;
            }
            // A legal hit in the sliver before 10% exposure is an anticipatory kill at the start of follow-up.
            if (cover && actual == ShotResult::Hit && out.tGeo && now-*out.tGeo <= kPeekFollowup)
                out.timeToKill = std::max(TimeNs{0},now-*out.tGeo);
        }
        if (i+1 == breaks.size()) break;
        const auto dt = breaks[i+1]-now;
        auto aim = pose;
        if (input.perfectLock) {
            const auto camera = ComputeCameraLookAtPoint(plan.eye.x,plan.eye.z,Evaluate(plan.track,now+dt/2).head,plan.eye.y);
            aim.yaw = camera.yawDeg; aim.pitch = camera.pitchDeg;
        } else if (input.automatic) {
            const auto camera = QueryCausalTracker(*input.automatic,now+dt/2);
            aim.yaw = camera.yaw; aim.pitch = camera.pitch;
        }
        const auto point = Measure(plan,SamplePractice(plan,now+dt/2),aim);
        world.Add(dt,point);
        // Presentation breakpoints affect only the submitted-content proxy, never world quadrature.
        for (auto begin = now; begin < now+dt;) {
            auto limit = now+dt;
            if (nextFrame < input.frames.size() && input.frames[nextFrame].present)
                limit = std::min(limit,*input.frames[nextFrame].present);
            if (lastSubmitted) submitted.Add(limit-begin,Measure(plan,SamplePractice(plan,*lastSubmitted),submittedPose));
            begin = limit;
            observeFrames(begin);
        }
        slices.push_back({now,now+dt,point});
        if (!point.onHead) lockStart.reset();
        else if (!lockStart) lockStart = now;
        if (lockStart && !out.lockHead && out.tGeo && now+dt-*lockStart >= 50*ms)
            out.lockHead = *lockStart-*out.tGeo;
    }
    out.hittable = world.valid;
    world.Finish(out.onHeadPct,out.rms);
    submitted.Finish(out.submittedOnHeadPct,out.submittedRms);
    if (world.valid) out.peak = world.peak;
    out.rightCensored = cover && !plan.catchTrial && !out.timeToKill;
    for (size_t i = 0; i < plan.events.size(); ++i) {
        const auto& e = plan.events[i];
        if ((cover ? e.kind != PracticeEventKind::Stop : e.kind != PracticeEventKind::Turn) ||
            e.forced || e.paused || e.time >= end) continue;
        auto nextEvent = end;
        for (size_t j = i+1; j < plan.events.size(); ++j) {
            const auto& after = plan.events[j];
            if (after.kind == PracticeEventKind::Turn || after.kind == PracticeEventKind::Retract || after.forced || after.paused) {
                nextEvent = std::min(nextEvent,after.time); break;
            }
        }
        const auto limit = std::min(nextEvent,e.time+500*ms);
        const auto peakLimit = std::min(nextEvent,e.time+300*ms);
        auto it = std::lower_bound(slices.begin(),slices.end(),e.time,[](const TrackingInterval& s, TimeNs t) { return s.begin < t; });
        Recovery r{e.time,{},false,true,0,0};
        const auto endpoint = Evaluate(plan.track,e.time).head;
        const double endpointYaw = std::atan2(endpoint.x-plan.eye.x,endpoint.z-plan.eye.z)/rad;
        std::optional<TimeNs> in;
        bool concealed = false;
        for (; it != slices.end() && it->begin < limit; ++it) {
            if (!it->point.hittable) { concealed = true; break; }
            if (it->begin < peakLimit) {
                r.overshoot = std::max(r.overshoot,e.incomingSign*it->point.yawError);
                r.endpointOvershoot = std::max(r.endpointOvershoot,e.incomingSign*
                    std::remainder(it->point.yawError+it->point.targetYaw-endpointYaw,360.));
            }
            if (!it->point.onHead) { in.reset(); continue; }
            if (!in) in = it->begin;
            if (!r.duration && std::min(it->end,limit)-*in >= 80*ms) {
                r.duration = *in-e.time; r.neverLost = *r.duration == 0; r.censored = false;
            }
        }
        if (concealed && !r.duration) r.censored = true;
        out.recovery.push_back(r);
    }
    return out;
}

std::array<DepthReport,3> SummarizePractice(std::span<const EpisodeMetrics> episodes, PathKind kind, bool simpleRt) {
    std::array<DepthReport,3> out{};
    for (size_t i = 0; i < out.size(); ++i) {
        auto& r = out[i]; r.depth = kPracticeDepths[i];
        std::vector<TimeNs> sample, present, hits, hitsClean, recovery;
        double measuredSeconds = 0, weightedOnHead = 0, weightedSquare = 0;
        for (const auto& e : episodes) {
            if (e.depth != r.depth || e.kind != kind || e.simpleRt != simpleRt) continue;
            ++r.total;
            if (!e.valid || !e.complete) continue;
            if (e.catchTrial) { ++r.catches; r.falseAlarms += e.falseAlarm; continue; }
            ++r.valid; r.firstHits += e.firstShotHit; r.prepress += e.prepress; r.censored += e.rightCensored;
            r.prepressSample += e.prepressSample; r.prepressPresent += e.prepressPresent;
            if (!e.prepressSample && e.rtFromSample) { sample.push_back(*e.rtFromSample); ++r.reactions; }
            if (!e.prepressPresent && e.rtFromPresent) present.push_back(*e.rtFromPresent);
            if (e.timeToKill) { hits.push_back(*e.timeToKill); if (!e.prepress) hitsClean.push_back(*e.timeToKill); }
            if (e.rms && e.onHeadPct && e.hittable > 0) {
                const double seconds = Seconds(e.hittable);
                measuredSeconds += seconds;
                weightedOnHead += seconds * *e.onHeadPct;
                weightedSquare += seconds * *e.rms * *e.rms;
            }
            r.commands += e.commands; r.forcedCommands += e.forcedCommands;
            for (const auto& v : e.recovery) {
                ++r.recoveries; r.recoveryCensored += v.censored; r.neverLost += v.neverLost;
                if (!v.duration) continue;
                ++r.recovered; r.recover250 += *v.duration <= 250*ms; recovery.push_back(*v.duration);
            }
        }
        r.sampleRt = Quantile(sample,sample.size()); r.presentRt = Quantile(present,present.size());
        r.hitQuantile = Quantile(hits,r.valid); r.hitQuantileWithoutPrepress = Quantile(hitsClean,r.valid-r.prepress);
        r.recoveryQuantile = Quantile(recovery,r.recoveries);
        if (measuredSeconds > 0) {
            r.onHeadPct = weightedOnHead/measuredSeconds;
            r.rms = std::sqrt(weightedSquare/measuredSeconds);
        }
        if (kind != PathKind::CoverPeek || !r.valid) continue;
        r.firstHitRate = static_cast<double>(r.firstHits)/static_cast<double>(r.valid);
        for (size_t j = 0; j < r.cumulative.size(); ++j) {
            const auto limit = static_cast<TimeNs>(j+1)*250*ms;
            const auto count = [=](const auto& v) { return static_cast<double>(std::count_if(v.begin(),v.end(),[=](auto t) { return t <= limit; })); };
            r.cumulative[j] = count(hits)/static_cast<double>(r.valid);
            if (r.valid > r.prepress) r.cumulativeWithoutPrepress[j] = count(hitsClean)/static_cast<double>(r.valid-r.prepress);
        }
    }
    return out;
}
} // namespace vrr::core
