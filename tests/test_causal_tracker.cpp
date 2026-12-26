#include "TestHarness.hpp"
#include "vrr/core/CausalTracker.hpp"
#include "vrr/core/PracticePlan.hpp"
#include "vrr/core/HumanLock.hpp"
#include <bit>
#include <stdexcept>

using namespace vrr::core;

VRR_TEST(causal_tracker, acceleration_velocity_and_continuous_step) {
    auto s = StepDelayed({},{90,90,0,0},{0,0});
    VRR_CHECK_NEAR(s.yawRate,.7,1e-12);
    VRR_CHECK_NEAR(s.yaw,.00035,1e-12);
    for (int i = 0; i < 1000; ++i) s = StepDelayed(s,{900,-900,0,0},{0,0});
    VRR_CHECK(s.yawRate == 65 && s.pitchRate == -65);
}

VRR_TEST(causal_tracker, future_fork_is_bitwise_hidden_through_visual_delay) {
    constexpr TimeNs fork = 509'123'456, end = 1'200'000'000, delay = 120'000'000;
    const TrajectorySpec spec{1,PathKind::ReactiveADAD,MovingTargetId::Near5m,1,0,1,0,1.6,5};
    const std::array a{Segment{0,fork,0,0,0,0},Segment{fork,end,0,0,20,1}};
    auto b = a; b[1].a = -20;
    const auto track = Compile(spec,a,end);
    const Eye eye{0,1.65,0};
    const auto x = BakeCausalTracker(track,eye,42,end);
    const auto y = BakeCausalTracker(Compile(spec,b,end),eye,42,end);
    const auto bits = [](TrackerState s) { return std::bit_cast<std::array<uint64_t,4>>(s); };
    for (TimeNs t = 0; t < fork+delay; t += 273'011)
        VRR_CHECK(bits(QueryCausalTracker(x,t)) == bits(QueryCausalTracker(y,t)));
    VRR_CHECK(bits(QueryCausalTracker(x,fork+delay-1)) == bits(QueryCausalTracker(y,fork+delay-1)));
    VRR_CHECK(bits(QueryCausalTracker(x,end)) != bits(QueryCausalTracker(y,end)));
    const auto rejectsHuman = [](const CompiledTrack& candidate) {
        try { (void)BakeHumanLock(candidate,{},42,candidate.duration); }
        catch (const std::invalid_argument&) { return true; }
        return false;
    };
    VRR_CHECK(rejectsHuman(track));
    const auto cover = BuildPractice({PathKind::CoverPeek,5,1,false,false},42);
    VRR_CHECK(rejectsHuman(cover.track));
}
