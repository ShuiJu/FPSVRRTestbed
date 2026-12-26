#include "TestHarness.hpp"
#include "vrr/core/Trajectory.hpp"
#include "vrr/core/PracticePlan.hpp"

#include <limits>
#include <stdexcept>

using namespace vrr::core;

VRR_TEST(trajectory, analytic_sine_and_legacy_tolerance) {
    for (const auto& d : kMovingTargets) {
        constexpr TimeNs length = 12'814'000'000;
        const auto track = Compile(LegacySine(d.id), {}, length);
        VRR_CHECK(!track.turns.empty() && track.turns.front().id == 0);
        VRR_CHECK(track.turns.front().time == ToTimeNs(kPi / d.angularSpeed));
        for (const auto& event : track.turns) {
            const auto state = Evaluate(track, event.time);
            VRR_CHECK_NEAR(state.head.x, d.baseX + event.incomingSign * d.amplitudeX, 1e-12);
            VRR_CHECK_NEAR(state.velocity.x, 0, 1e-8);
            VRR_CHECK(state.eventId == event.id);
        }
        for (TimeNs t = 0; t < length; t += 1'002'771) {
            const float oldX = d.baseX + d.amplitudeX * std::sin(d.angularSpeed * static_cast<float>(Seconds(t)) + d.phase);
            VRR_CHECK_NEAR(Evaluate(track, t).head.x, oldX, 1e-5);
            VRR_CHECK(Evaluate(track, t).head.x == EvaluateMovingTargetCenter(d.id, Seconds(t)).x);
        }
        const auto offset = Compile(LegacySine(d.id, .5, ToTimeNs(1.2)), {}, length);
        const auto at = Evaluate(offset, ToTimeNs(.8));
        VRR_CHECK_NEAR(at.head.x, Evaluate(track, ToTimeNs(1.6)).head.x, 1e-12);
        VRR_CHECK_NEAR(at.velocity.x, .5 * Evaluate(track, ToTimeNs(1.6)).velocity.x, 1e-12);
    }
}

VRR_TEST(trajectory, segment_seek_and_validation) {
    TrajectorySpec spec;
    spec.kind = PathKind::ReactiveADAD;
    spec.speed = 2;
    spec.anim0 = ToTimeNs(.5);
    const Segment keys[] = {{0, ToTimeNs(1), 0, 1, 2, 7}, {ToTimeNs(1), ToTimeNs(2), 2, 3, -2, 8}};
    const auto track = Compile(spec, keys, ToTimeNs(1));
    const auto at = [&](double t) { return Evaluate(track, ToTimeNs(t)); };
    VRR_CHECK_NEAR(at(.75).head.x, 4, 1e-12);
    VRR_CHECK(at(.75).velocity.x == 0 && at(.8).head.x == 4);
    VRR_CHECK(at(.25).eventId == 8 && at(.25).head.x == 2 && at(.25).velocity.x == 6);
    VRR_CHECK(at(0).eventId == 7 && at(0).head.x == .75 && at(0).velocity.x == 4);
    const auto rejects = [](const TrajectorySpec& s, std::span<const Segment> k) {
        try { (void)Compile(s, k, ToTimeNs(1)); }
        catch (const std::invalid_argument&) { return true; }
        return false;
    };
    for (TimeNs delta : {-1, 1}) {
        Segment bad[] = {keys[0], keys[1]};
        bad[1].begin += delta;
        VRR_CHECK(rejects(spec, bad));
    }
    Segment bad[] = {keys[0], keys[1]};
    bad[1].x0 += .01;
    VRR_CHECK(rejects(spec, bad));
    spec.speed = std::numeric_limits<double>::quiet_NaN();
    VRR_CHECK(rejects(spec, keys));
    spec.speed = 1;
    spec.version = 2;
    VRR_CHECK(rejects(spec, keys));
}

VRR_TEST(trajectory, scene_geometry_and_visible_practice_hit) {
    auto plan = MakeLegacyScene();
    const HitEvent hits[] = {{ToTimeNs(.97), MovingTargetId::Near5m, true, true},
        {ToTimeNs(1.01), MovingTargetId::Near5m, true, true},
        {ToTimeNs(.99), MovingTargetId::Near5m, true, false},
        {ToTimeNs(.92), MovingTargetId::Near5m, true, true}};
    const auto original = SampleScene(plan, ToTimeNs(1), hits);
    VRR_CHECK(original.moving[0].hitMix == 0 && original.fixed[0].head.x == kStaticTargets[0].x);
    VRR_CHECK(original.moving[2].enabled && !original.moving[2].exposed);
    plan.practiceFeedback = true;
    plan.layout = SceneLayout::Experiment;
    const auto practice = SampleScene(plan, ToTimeNs(1), hits);
    VRR_CHECK(!practice.moving[2].enabled && !practice.fixed[2].enabled);
    VRR_CHECK_NEAR(practice.moving[0].hitMix, .625, 1e-12);
    VRR_CHECK(practice.moving[0].head.x == original.moving[0].head.x);
    VRR_CHECK(practice.fixed[0].hitMix == 0);
    const LockedTarget chosen{MovingTargetId::Near5m, practice.moving[0]};
    VRR_CHECK(SampleScene(plan, 0, {}, &chosen).moving[0].head.x == chosen.state.head.x);
}

VRR_TEST(trajectory, practice_layout_and_shared_target_state) {
    const auto plan = BuildPractice({PathKind::CoverPeek,14,-1,false,false},3);
    const auto at = *plan.firstCenter;
    const auto scene = SamplePractice(plan,at);
    VRR_CHECK(scene.practice && scene.wall && scene.wall->bounds == plan.wall->bounds);
    VRR_CHECK(scene.practiceTarget.head.x == Evaluate(plan.track,at).head.x);
    for (const auto& t : scene.fixed) VRR_CHECK(!t.enabled);
    for (const auto& t : scene.moving) VRR_CHECK(!t.enabled);
    const auto restored = SampleScene(MakeLegacyScene(),at);
    VRR_CHECK(!restored.practice && !restored.wall && restored.fixed[0].enabled && restored.moving[2].enabled);
}
