#include "TestHarness.hpp"
#include "vrr/core/PracticePlan.hpp"

using namespace vrr::core;

VRR_TEST(practice_plan, trapezoid_triangle_and_threshold) {
    VRR_CHECK_NEAR(kPeekCritical,.86359,1e-12);
    for (const double length : {.600,kPeekCritical-1e-6,kPeekCritical,kPeekCritical+1e-6,2.0}) {
        const auto p = CompilePeekProfile(length);
        VRR_CHECK_NEAR(p.peak-kPeekB*p.brake,0,1e-12);
        VRR_CHECK_NEAR(.5*p.peak*(p.accel+p.brake)+p.peak*p.cruise,length,1e-12);
        VRR_CHECK((p.cruise > 0) == (length > kPeekCritical));
        VRR_CHECK(p.peak <= kPracticeV);
    }
    VRR_CHECK_NEAR(CompilePeekProfile(.600).peak,4.551079956,1e-9);
}

VRR_TEST(practice_plan, mirrored_occlusion_touch_and_retraction) {
    bool didRetract = false, didHold = false;
    for (const auto depth : kPracticeDepths) for (uint64_t seed = 0; seed < 10; ++seed) {
        const auto r = BuildPractice({PathKind::CoverPeek,depth,1,false,false},seed);
        const auto l = BuildPractice({PathKind::CoverPeek,depth,-1,false,false},seed);
        VRR_CHECK(r.wall->bounds == CoverWall(depth).bounds && r.wall->material == 11);
        VRR_CHECK(r.firstSilhouette == l.firstSilhouette && r.firstHead10 == l.firstHead10 && r.firstCenter == l.firstCenter);
        VRR_CHECK(*r.firstSilhouette < *r.firstHead10 && *r.firstHead10 < *r.firstCenter);
        VRR_CHECK(r.events.front().time >= ToTimeNs(.45) && r.events.front().time <= ToTimeNs(2.4));
        const double slope = r.wall->bounds[3]/r.wall->bounds[2];
        const auto tangent = [&](TimeNs t) { const auto h = Evaluate(r.track,t).head;
            return h.x-slope*h.z+kAgentHeadRadiusM*std::hypot(1.,slope); };
        VRR_CHECK(tangent(*r.firstSilhouette) > 0 && tangent(*r.firstSilhouette-1) <= 0);
        const auto disk = SampleExposure(*r.wall,Evaluate(r.track,*r.firstHead10),r.eye);
        VRR_CHECK(disk.fraction >= .1 && disk.fraction < .5 && !disk.center);
        const auto fire = [&](TimeNs t) { const auto h = Evaluate(r.track,t).head;
            return EvaluateShot(SamplePractice(r,t),{r.eye,{h.x,h.y-r.eye.y,h.z}}); };
        VRR_CHECK(fire(0) == ShotResult::Occluded && fire(*r.firstCenter+1) == ShotResult::Hit);
        const auto end = Evaluate(r.track,r.track.duration);
        const auto stop = Evaluate(r.track,*r.stop);
        VRR_CHECK_NEAR(stop.velocity.x,0,1e-7);
        VRR_CHECK(stop.head.x >= 1.85-1e-7 && stop.head.x <= 2.85+1e-7);
        VRR_CHECK_NEAR(Evaluate(r.track,*r.lowSpeed).velocity.x,.05*kPracticeV,1e-7);
        VRR_CHECK(r.track.duration == *r.firstHead10+kPeekFollowup);
        if (r.events.size() == 3) { didRetract = true; VRR_CHECK_NEAR(end.head.x,0,1e-7); }
        else { didHold = true; VRR_CHECK_NEAR(end.head.x,stop.head.x,1e-7); }
        for (const auto& k : r.track.keys) VRR_CHECK_NEAR(Evaluate(r.track,k.begin).head.x,-Evaluate(l.track,k.begin).head.x,1e-12);
    }
    VRR_CHECK(didRetract && didHold);
    const double rates[] = {59.159,30.839,22.182};
    for (size_t i = 0; i < 3; ++i) {
        const auto z = kPracticeDepths[i];
        VRR_CHECK_NEAR(180/kPi*kPracticeV*z/(z*z+1.2*1.2),rates[i],.001);
    }
}

VRR_TEST(practice_plan, adad_1000_commands_continuous_bounded_seeded) {
    size_t commands = 0, turns = 0, pauses = 0, forced = 0;
    for (uint64_t seed = 0; commands < 1000; ++seed) {
        const auto p = BuildPractice({PathKind::ReactiveADAD},seed);
        const auto repeat = BuildPractice({PathKind::ReactiveADAD},seed);
        commands += p.commands; forced += p.forcedCommands;
        VRR_CHECK(std::abs(Evaluate(p.track,0).head.x) <= .4);
        VRR_CHECK(p.track.keys.back().end == p.track.duration && p.track.keys.size() == repeat.track.keys.size());
        for (size_t i = 0; i < p.track.keys.size(); ++i) {
            const auto& k = p.track.keys[i];
            VRR_CHECK_NEAR(k.x0,repeat.track.keys[i].x0,0);
            VRR_CHECK_NEAR(k.a,repeat.track.keys[i].a,0);
            const auto dt = Seconds(k.end-k.begin);
            const auto v1 = k.v0+k.a*dt;
            const auto x1 = k.x0+(k.v0+.5*k.a*dt)*dt;
            VRR_CHECK(std::abs(k.x0) <= 2.8 && std::abs(x1) <= 2.8 && std::abs(v1) <= kPracticeV+1e-8);
            VRR_CHECK(std::abs(k.a) <= kPeekB+1e-3);
            if (i+1 < p.track.keys.size()) {
                VRR_CHECK_NEAR(x1,p.track.keys[i+1].x0,1e-12);
                VRR_CHECK_NEAR(v1,p.track.keys[i+1].v0,1e-12);
            }
        }
        for (const auto& e : p.events) {
            pauses += e.paused;
            if (e.kind == PracticeEventKind::Turn) {
                ++turns;
                VRR_CHECK(e.command < e.time);
                VRR_CHECK_NEAR(Evaluate(p.track,e.time).velocity.x,0,1e-6);
                if (e.twentyPct) VRR_CHECK(*e.twentyPct > e.time);
            }
        }
    }
    VRR_CHECK(turns > 250 && pauses > 50 && forced > 0 && forced < commands/3);
}

VRR_TEST(practice_plan, adad_speed_markers_follow_actual_motion_phases) {
    size_t fromRest = 0, continuations = 0;
    for (uint64_t seed = 0; seed < 64; ++seed) {
        const auto p = BuildPractice({PathKind::ReactiveADAD},seed);
        for (const auto& e : p.events) {
            if (e.kind != PracticeEventKind::Start) continue;
            if (Evaluate(p.track,e.command).velocity.x == 0) {
                if (!e.twentyPct) continue; // An episode may end before the threshold.
                ++fromRest;
                VRR_CHECK(*e.twentyPct > e.command);
                VRR_CHECK_NEAR(std::abs(Evaluate(p.track,*e.twentyPct).velocity.x),
                    kPeekA*Seconds(*e.twentyPct-e.command),1e-8);
            } else {
                ++continuations;
                VRR_CHECK(!e.twentyPct);
            }
        }
    }
    VRR_CHECK(fromRest > 0 && continuations > 0);

    // Both requested directions fail the reserve check while already moving.
    const auto p = BuildPractice({PathKind::ReactiveADAD,14,1},3258362);
    const auto e = std::find_if(p.events.begin(),p.events.end(),[](const auto& event) {
        return event.kind == PracticeEventKind::Stop && event.forced && !event.paused;
    });
    VRR_CHECK(e != p.events.end());
    if (e != p.events.end()) {
        const auto before = Evaluate(p.track,e->command).velocity.x;
        VRR_CHECK(e->time > e->command && e->time == e->command+ToTimeNs(std::abs(before)/kPeekB));
        VRR_CHECK_NEAR(Evaluate(p.track,e->time).velocity.x,0,1e-8);
        VRR_CHECK(!e->twentyPct);
    }
}

VRR_TEST(practice_plan, humanoid_body_silhouette_precedes_head_and_respects_asymmetry) {
    const auto base = BuildPractice({PathKind::CoverPeek, 5, 1, false, false}, 42);
    VRR_CHECK(base.firstBodySilhouette == base.firstSilhouette);
    constexpr std::array<CoverClearance, 3> asym{{{0.50, 0.28}, {0.50, 0.28}, {0.50, 0.28}}};
    for (size_t di = 0; di < kPracticeDepths.size(); ++di) {
        const double depth = kPracticeDepths[di];
        const auto l = BuildPractice({PathKind::CoverPeek, depth, -1, false, false, 8, asym}, 42);
        const auto r = BuildPractice({PathKind::CoverPeek, depth, 1, false, false, 8, asym}, 42);
        const auto hidden = l.events.front().time;
        VRR_CHECK(l.firstBodySilhouette && r.firstBodySilhouette && l.firstSilhouette && r.firstSilhouette);
        VRR_CHECK(hidden < *l.firstBodySilhouette && *l.firstBodySilhouette < *l.firstSilhouette);
        VRR_CHECK(hidden < *r.firstBodySilhouette && *r.firstBodySilhouette < *r.firstSilhouette);
        VRR_CHECK(*l.firstSilhouette < *l.firstHead10 && *l.firstHead10 < *l.firstCenter);
        VRR_CHECK(*l.firstBodySilhouette < *r.firstBodySilhouette);
        VRR_CHECK(*l.firstSilhouette == *r.firstSilhouette);
        const double slope = l.wall->bounds[3] / l.wall->bounds[2];
        const auto bodyEdge = [&](const PracticePlan& p, TimeNs t, double clearance) {
            const auto h = Evaluate(p.track, t).head;
            return std::abs(h.x) - slope * h.z + clearance;
        };
        VRR_CHECK(bodyEdge(l, *l.firstBodySilhouette, asym[di].left) > 0 &&
                  bodyEdge(l, *l.firstBodySilhouette - 1, asym[di].left) <= 0);
        VRR_CHECK(bodyEdge(r, *r.firstBodySilhouette, asym[di].right) > 0 &&
                  bodyEdge(r, *r.firstBodySilhouette - 1, asym[di].right) <= 0);
    }
}
