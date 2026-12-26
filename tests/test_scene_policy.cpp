#include "TestHarness.hpp"
#include "vrr/core/Trajectory.hpp"

using namespace vrr::core;

VRR_TEST(scene_policy, explicit_sets_do_not_follow_center_ray_occlusion) {
    auto plan = MakeRangeScene();
    for (const double x : {-2.0, 0.0, 2.0}) {
        plan.eyeX = x;
        for (const auto t : {TimeNs{0}, ToTimeNs(kPi / 2.2), ToTimeNs(1.233)}) {
            const auto mask = VisibleTargets(plan);
            const auto sample = SampleScene(plan, t);
            VRR_CHECK(mask.fixed[0] && mask.fixed[1] && !mask.fixed[2]);
            VRR_CHECK(mask.moving[0] && mask.moving[1] && !mask.moving[2]);
            for (size_t i = 0; i < 3; ++i) {
                VRR_CHECK(sample.fixed[i].enabled == mask.fixed[i]);
                VRR_CHECK(sample.moving[i].enabled == mask.moving[i]);
            }
        }
    }
    const auto legacy = VisibleTargets(MakeLegacyScene());
    VRR_CHECK(legacy.fixed[2] && legacy.moving[2]);
    // The projected door opening is nonempty at 40 m, not a basis for blanket occlusion.
    const double halfOpening = kCorridorOccluders[3].x1 * -40.0 / kCorridorOccluders[3].z;
    VRR_CHECK(halfOpening > 0.13 && halfOpening < 0.14);
}

VRR_TEST(scene_policy, common_color_and_depth_sample_count) {
    VRR_CHECK(SelectSampleCount(0, 7, 7) == 4);
    VRR_CHECK(SelectSampleCount(0, 7, 3) == 2);
    VRR_CHECK(SelectSampleCount(0, 7, 1) == 1);
    VRR_CHECK(SelectSampleCount(1, 7, 7) == 1);
    VRR_CHECK(SelectSampleCount(4, 7, 7) == 4);
    VRR_CHECK(SelectSampleCount(4, 7, 3) == 0);
    VRR_CHECK(SelectSampleCount(2, 1, 7) == 0);
    VRR_CHECK(SelectSampleCount(3, 7, 7) == 0);
}

VRR_TEST(scene_policy, actual_far_trajectory_through_door_with_lateral_eye) {
    const auto t = ToTimeNs(ComputeMovingTargetLeftmostTimeSec(MovingTargetId::Far40m));
    auto plan = MakeLegacyScene();
    const auto farCenter = Evaluate(plan.moving[2], t).head;
    VRR_CHECK(farCenter.x > 0.19 && farCenter.x < 0.21); // not at x=0 on the unmodified track
    const double doorZ = kCorridorOccluders[3].z;
    plan.eyeX = -farCenter.x * doorZ / (farCenter.z - doorZ);
    VRR_CHECK(SampleScene(plan, t).moving[2].exposed);
    plan.layout = SceneLayout::Experiment;
    VRR_CHECK(!SampleScene(plan, t).moving[2].enabled);
}
