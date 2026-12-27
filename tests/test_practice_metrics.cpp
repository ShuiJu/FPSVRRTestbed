#include "TestHarness.hpp"
#include "vrr/core/PracticeMetrics.hpp"

using namespace vrr::core;
namespace {
constexpr TimeNs ms = 1'000'000;
std::vector<PracticeFrame> Frames(TimeNs end, int hz) {
    std::vector<PracticeFrame> frames;
    for (int i = 0; i * 1'000'000'000LL/hz <= end; ++i) {
        const auto t = i * 1'000'000'000LL/hz;
        frames.push_back({t,t+ms});
    }
    return frames;
}
PracticePlan Linear() {
    PracticePlan p;
    p.task = {PathKind::ReactiveADAD,10};
    const TrajectorySpec s{1,p.task.kind,MovingTargetId::Mid15m,1,0,1,0,p.eye.y,10};
    const Segment k{0,1000*ms,0,1,0,0};
    p.track = Compile(s,{&k,1},k.end);
    return p;
}
RawPacket Click(TimeNs t, uint64_t seq) { return {t,seq,0,0,1,1,0,PacketKind::Mouse,Applied}; }
}

VRR_TEST(practice_metrics, constant_velocity_integral_independent_of_content_cadence) {
    const auto plan = Linear();
    const auto f240 = Frames(plan.track.duration,240), f540 = Frames(plan.track.duration,540);
    const auto a = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,{}, {},f240});
    const auto b = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,{}, {},f540});
    VRR_CHECK(a.onHeadPct == b.onHeadPct && a.rms == b.rms && a.peak == b.peak);
    VRR_CHECK_NEAR(*a.onHeadPct,100*kAgentHeadRadiusM,.051);
    double square = 0;
    for (int i = 0; i < 20'000; ++i) { const auto e = std::atan((i+.5)/200'000.)*180/kPi; square += e*e; }
    VRR_CHECK_NEAR(*a.rms,std::sqrt(square/20'000),1e-6);
    VRR_CHECK(a.submittedRms != b.submittedRms);
    VRR_CHECK(!a.tVisible);
}

VRR_TEST(practice_metrics, honest_timestamps_duplicate_click_cooldown_and_catch) {
    const auto plan = BuildPractice({PathKind::CoverPeek,5,1,false,false},2);
    const auto at = *plan.stop;
    const auto h = Evaluate(plan.track,at).head;
    const auto camera = ComputeCameraLookAtPoint(0,0,h,plan.eye.y);
    const InputPose initial{camera.yawDeg,camera.pitchDeg};
    const auto frames = Frames(plan.track.duration,240);
    const auto second = Frames(plan.track.duration,540);
    const std::array packets{Click(at,7),Click(at,7),Click(at+100*ms,8),Click(at+150*ms,9)};
    const auto m = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,initial,packets,frames});
    const auto m540 = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,initial,packets,second});
    VRR_CHECK(m.clicks.size() == 3 && m540.clicks.size() == 3 && m.clicks[1].cooldown);
    VRR_CHECK(m.clicks[0].fired && !m.clicks[1].fired && !m.clicks[2].fired && !m.clicks[2].cooldown);
    VRR_CHECK(m.firstShotHit && m.timeToKill && !m.rightCensored && !m.tVisible);
    VRR_CHECK(m.timeToKill == m540.timeToKill && m.prepress == m540.prepress && m.rms == m540.rms);
    VRR_CHECK(m.tSample && m.tPresent && *m.rtFromPresent == *m.rtFromSample-ms);
    const auto earlier = Click(*plan.firstHead10+99*ms,0);
    const auto pre = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,{}, {&earlier,1},frames});
    VRR_CHECK(pre.prepress && pre.prepressSample && pre.prepressPresent && pre.rightCensored);
    PracticePlan catchPlan;
    for (uint64_t seed = 0; !catchPlan.catchTrial && seed < 100; ++seed) catchPlan = BuildPractice({PathKind::CoverPeek,10,1},seed);
    VRR_CHECK(catchPlan.catchTrial);
    const auto c = ScoreEpisode(catchPlan,{1'000'000'000,catchPlan.track.duration,{},packets,{}});
    VRR_CHECK(c.falseAlarm && !c.tGeo && !c.tVisible && !c.rightCensored && !c.firstShotHit);
    std::vector episodes(8,m);
    episodes.back().rightCensored = true; episodes.back().timeToKill.reset();
    episodes.push_back(c);
    const auto reports = SummarizePractice(episodes,PathKind::CoverPeek);
    VRR_CHECK(reports[0].valid == 8 && reports[0].censored == 1 && reports[0].hitQuantile[0] && !reports[0].hitQuantile[1]);
    VRR_CHECK_NEAR(*reports[0].cumulative.back(),7./8.,1e-12);
    VRR_CHECK(reports[1].catches == 1 && reports[1].falseAlarms == 1 && !reports[1].firstHitRate && reports[2].total == 0);
}

VRR_TEST(practice_metrics, submitted_pose_uses_the_captured_packet_prefix) {
    auto p = Linear();
    p.track.keys.front().v0 = 0;
    const std::array<RawPacket,2> moves{{{0,0,500,0,1},{0,1,-500,0,1}}};
    const std::array<PracticeFrame,2> frames{{{0,0,0},{0,500*ms,1}}};
    const auto m = ScoreEpisode(p,{1'000'000'000,p.track.duration,{},moves,frames});
    VRR_CHECK_NEAR(*m.onHeadPct,100.,1e-12);
    VRR_CHECK_NEAR(*m.submittedOnHeadPct,50.,1e-12);
    VRR_CHECK_NEAR(*m.submittedRms,4.4/std::sqrt(2.),1e-12);
}

VRR_TEST(practice_metrics, recovery_80ms_never_lost_censor_and_overshoot) {
    auto p = Linear();
    p.track.keys.front().v0 = 0;
    p.events = {{100*ms,1,PracticeEventKind::Turn,80*ms,{},1},
        {700*ms,2,PracticeEventKind::Turn,650*ms,{},-1}, {800*ms,3,PracticeEventKind::Turn,780*ms,{},1,true}};
    const RawPacket in{180*ms,1,-500,0,1};
    auto m = ScoreEpisode(p,{1'000'000'000,900*ms,{4.4,0},{&in,1},{}});
    VRR_CHECK(m.recovery.size() == 2 && m.recovery[0].duration == 80*ms && !m.recovery[0].neverLost);
    VRR_CHECK_NEAR(m.recovery[0].overshoot,4.4,1e-12);
    VRR_CHECK(m.recovery[1].duration == 0 && m.recovery[1].neverLost);
    m = ScoreEpisode(p,{1'000'000'000,250*ms,{4.4,0},{&in,1},{}});
    VRR_CHECK(!m.complete && m.recovery.front().censored && !m.recovery.front().duration);
}

VRR_TEST(practice_metrics, click_proxy_keeps_the_displayed_camera_after_a_fast_turn) {
    auto plan = Linear();
    plan.track.keys.front().v0 = 0;
    const std::array packets{RawPacket{100*ms,0,1800,0,1},Click(101*ms,1)};
    const std::array<PracticeFrame,2> frames{{{0,ms},{100*ms,110*ms,0}}};
    const auto m = ScoreEpisode(plan,{1'000'000'000,plan.track.duration,{},packets,frames});
    VRR_CHECK(m.clicks.size() == 1);
    if (!m.clicks.empty()) {
        VRR_CHECK(m.clicks.front().world == ShotResult::Miss);
        VRR_CHECK(m.clicks.front().submittedFrame == ShotResult::Hit);
    }
}

VRR_TEST(practice_metrics, depth_summary_weights_hittable_time_and_discloses_recovery) {
    const auto episode = [](TimeNs duration, double onHead, double rms) {
        EpisodeMetrics m;
        m.kind = PathKind::ReactiveADAD; m.depth = 10;
        m.valid = m.complete = true; m.hittable = duration;
        m.onHeadPct = onHead; m.rms = rms;
        return m;
    };
    auto a = episode(2000*ms,80,2), b = episode(6000*ms,40,4);
    a.recovery.push_back({100*ms,0,true,false});
    b.recovery.push_back({200*ms,{},false,true});
    const std::array episodes{a,b};
    const auto r = SummarizePractice(episodes,PathKind::ReactiveADAD)[1];
    VRR_CHECK(r.onHeadPct && r.rms);
    VRR_CHECK_NEAR(r.onHeadPct.value_or(-1),50,1e-12);
    VRR_CHECK_NEAR(r.rms.value_or(-1),std::sqrt(13.),1e-12);
    VRR_CHECK(r.recoveries == 2 && r.recovered == 1 && r.recoveryCensored == 1 && r.neverLost == 1);
}

VRR_TEST(practice_metrics, perfect_lock_automatic_demo_achieves_zero_error) {
    const auto plan = BuildPractice({PathKind::ReactiveADAD, 10}, 77);
    const auto frames = Frames(plan.track.duration, 240);
    const auto m = ScoreEpisode(plan, {1'000'000'000, plan.track.duration, {}, {}, frames, .4, .022, .022, true, nullptr, true});
    VRR_CHECK(m.valid && m.onHeadPct && m.rms);
    VRR_CHECK_NEAR(m.onHeadPct.value_or(-1), 100.0, 1e-12);
    VRR_CHECK_NEAR(m.rms.value_or(-1), 0.0, 1e-12);
    for (const auto& rec : m.recovery) VRR_CHECK(rec.neverLost);
}
