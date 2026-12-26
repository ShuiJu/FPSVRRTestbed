#include "TestHarness.hpp"
#include "vrr/core/LoadModulator.hpp"

#include <cmath>
#include <vector>

using namespace vrr::core;

VRR_TEST(load_modulator, yaw_sector_gaussian_and_wrap) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    YawLoadSector sec;
    sec.centerYawDeg = 42.5;
    sec.sigmaYawDeg = 15.0;
    sec.fpsDropRatio = 0.45;
    cfg.yawSectors.push_back(sec);

    LoadModulator mod;
    mod.Configure(cfg);

    const double atCenter = mod.EvaluateBaseFps(42.5, 0.0, 0.0);
    const double farAway = mod.EvaluateBaseFps(180.0, 0.0, 0.0);
    std::printf("  yaw center fps=%.3f far=%.3f\n", atCenter, farAway);
    VRR_CHECK_NEAR(atCenter, 300.0 * 0.55, 1e-6);
    VRR_CHECK_NEAR(farAway, 300.0, 1e-6);
    VRR_CHECK(atCenter < mod.EvaluateBaseFps(42.5 + 15.0, 0.0, 0.0));

    // Wrap-around: sector centered at -179 deg, test yaw +179 (20 deg away across boundary).
    LoadModulatorConfig cfg2;
    cfg2.baseFps = 300.0;
    YawLoadSector wrapSec;
    wrapSec.centerYawDeg = -179.0;
    wrapSec.sigmaYawDeg = 10.0;
    wrapSec.fpsDropRatio = 0.5;
    cfg2.yawSectors.push_back(wrapSec);
    mod.Configure(cfg2);
    const double across = mod.EvaluateBaseFps(179.0, 0.0, 0.0);
    const double nearSide = mod.EvaluateBaseFps(-179.0 + 2.0, 0.0, 0.0); // 2 deg away (wrap check via -177)
    const double far = mod.EvaluateBaseFps(10.0, 0.0, 0.0);
    VRR_CHECK_NEAR(far, 300.0, 1e-6);
    // d(179 - (-179)) = 358 -> wrap -> -2 deg, smooth and close to center-like drop.
    const double expectedD = 2.0;
    const double expected = 300.0 * (1.0 - 0.5 * std::exp(-(expectedD * expectedD) / (2.0 * 100.0)));
    VRR_CHECK_NEAR(across, expected, 1e-6);
    VRR_CHECK(across < 200.0);
    VRR_CHECK(nearSide < 200.0);
}

VRR_TEST(load_modulator, alpha_and_clamp) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    cfg.minFrametimeMs = 0.5;
    cfg.maxFrametimeMs = 50.0;
    LoadModulator mod;
    mod.Configure(cfg);
    mod.SetAlphaPattern({1.0, 1.5, 0.5});

    const double baseMs = 1000.0 / 300.0;
    const double f0 = mod.NextTargetFrametimeMs(0.0, 0.0, 0.0);
    const double f1 = mod.NextTargetFrametimeMs(0.0, 0.0, 0.001);
    const double f2 = mod.NextTargetFrametimeMs(0.0, 0.0, 0.002);
    const double f3 = mod.NextTargetFrametimeMs(0.0, 0.0, 0.003);
    VRR_CHECK_NEAR(f0, baseMs * 1.0, 1e-9);
    VRR_CHECK_NEAR(f1, baseMs * 1.5, 1e-9);
    VRR_CHECK_NEAR(f2, baseMs * 0.5, 1e-9);
    VRR_CHECK_NEAR(f3, baseMs * 1.0, 1e-9);
    VRR_CHECK_NEAR(mod.GetLastAlpha(), 1.0, 1e-9);
    VRR_CHECK_NEAR(mod.GetLastBaseFps(), 300.0, 1e-9);
    VRR_CHECK(mod.GetBottleneckMode() == BottleneckMode::CpuPaced);

    // Clamp: huge alpha -> max, tiny alpha -> min.
    mod.Reset();
    mod.SetAlphaPattern({1000.0});
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 0.0), 50.0, 1e-9);
    mod.SetAlphaPattern({1e-6});
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 0.0), 0.5, 1e-9);
}

VRR_TEST(load_modulator, time_modulation) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    cfg.timeMod.type = TimeModulationType::Sine;
    cfg.timeMod.amplitudeFps = 50.0;
    cfg.timeMod.frequencyHz = 0.25;
    LoadModulator mod;
    mod.Configure(cfg);
    const double atQuarter = mod.EvaluateBaseFps(0.0, 0.0, 1.0); // sin(pi/2)=1 -> 350
    const double atThreeQuarter = mod.EvaluateBaseFps(0.0, 0.0, 3.0); // sin(3pi/2)=-1 -> 250
    VRR_CHECK_NEAR(atQuarter, 350.0, 1e-6);
    VRR_CHECK_NEAR(atThreeQuarter, 250.0, 1e-6);

    LoadModulatorConfig cfg2;
    cfg2.baseFps = 300.0;
    cfg2.timeMod.type = TimeModulationType::Step;
    cfg2.timeMod.amplitudeFps = 100.0;
    cfg2.timeMod.frequencyHz = 1.0;
    cfg2.timeMod.dutyCycle = 0.5;
    mod.Configure(cfg2);
    VRR_CHECK_NEAR(mod.EvaluateBaseFps(0.0, 0.0, 0.25), 200.0, 1e-6); // frac 0.25 < 0.5 -> drop
    VRR_CHECK_NEAR(mod.EvaluateBaseFps(0.0, 0.0, 0.75), 300.0, 1e-6);
    // Negative time wraps phase properly: -0.25 -> frac 0.75 (no drop); -1.25 -> frac 0.75.
    VRR_CHECK_NEAR(mod.EvaluateBaseFps(0.0, 0.0, -0.25), 300.0, 1e-6);
    VRR_CHECK_NEAR(mod.EvaluateBaseFps(0.0, 0.0, -1.25), 300.0, 1e-6);
    VRR_CHECK_NEAR(mod.EvaluateBaseFps(0.0, 0.0, -0.75), 200.0, 1e-6);
}

VRR_TEST(load_modulator, hitch_timestamp_and_burst) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    HitchEvent h;
    h.trigger = HitchTriggerType::Timestamp;
    h.triggerTimeSec = 1.0;
    h.durationMs = 20.0;
    h.burstFrames = 3;
    h.burstDecay = 0.5;
    cfg.hitches.push_back(h);
    LoadModulator mod;
    mod.Configure(cfg);
    const double baseMs = 1000.0 / 300.0;

    // Before trigger.
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 0.5), baseMs, 1e-9);
    VRR_CHECK_NEAR(mod.GetLastHitchMs(), 0.0, 1e-9);
    // Trigger frame: +20ms.
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 1.0), baseMs + 20.0, 1e-9);
    VRR_CHECK_NEAR(mod.GetLastHitchMs(), 20.0, 1e-9);
    // Burst 2: +20*0.5 = 10ms.
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 1.01), baseMs + 10.0, 1e-9);
    // Burst 3: +20*0.25 = 5ms.
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 1.02), baseMs + 5.0, 1e-9);
    // After burst.
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 1.03), baseMs, 1e-9);
    VRR_CHECK_NEAR(mod.GetLastHitchMs(), 0.0, 1e-9);
}

VRR_TEST(load_modulator, hitch_yaw_crossing) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    HitchEvent h;
    h.trigger = HitchTriggerType::YawCrossing;
    h.triggerYawDeg = 45.0;
    h.durationMs = 12.0;
    h.burstFrames = 1;
    cfg.hitches.push_back(h);
    LoadModulator mod;
    mod.Configure(cfg);
    const double baseMs = 1000.0 / 300.0;

    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(40.0, 0.0, 0.0), baseMs, 1e-9); // first frame establishes prev
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(50.0, 0.0, 0.01), baseMs + 12.0, 1e-9);
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(60.0, 0.0, 0.02), baseMs, 1e-9); // only fires once

    // Reset re-arms the event.
    mod.Reset();
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(40.0, 0.0, 0.0), baseMs, 1e-9);
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(50.0, 0.0, 0.01), baseMs + 12.0, 1e-9);

    // Downward crossing also fires.
    mod.Reset();
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(50.0, 0.0, 0.0), baseMs, 1e-9);
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(40.0, 0.0, 0.01), baseMs + 12.0, 1e-9);

    // Large wrap jump (>90 deg) must not trigger.
    mod.Reset();
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(-100.0, 0.0, 0.0), baseMs, 1e-9);
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(100.0, 0.0, 0.01), baseMs, 1e-9);
}

VRR_TEST(load_modulator, gpu_bound_mode) {
    LoadModulatorConfig cfg;
    cfg.baseFps = 300.0;
    cfg.bottleneck = BottleneckMode::GpuBound;
    LoadModulator mod;
    mod.Configure(cfg);
    VRR_CHECK(mod.GetBottleneckMode() == BottleneckMode::GpuBound);
    VRR_CHECK_NEAR(mod.NextTargetFrametimeMs(0.0, 0.0, 0.0), 1000.0 / 300.0, 1e-9);
}

VRR_TEST(load_modulator, study_hitches_use_seed_and_wall_time_not_yaw) {
    int counts[4]{};
    for (uint64_t seed = 0; seed < 128; ++seed) {
        auto events = StudyHitchEvents(seed, 8);
        if (events.empty()) { ++counts[0]; continue; }
        const auto& h = events.front();
        const double onset = h.triggerTimeSec, ms = h.durationMs;
        VRR_CHECK(events.size() == 1 && h.trigger == HitchTriggerType::Timestamp && onset >= .3 && onset < 7.7);
        VRR_CHECK(StudyHitchEvents(seed, 8).front().triggerTimeSec == onset);
        const auto active = StudyHitchEvents(seed, 8, 999 + seed);
        VRR_CHECK(active.size() == 1 && active.front().triggerTimeSec != onset &&
            active.front().durationMs == ms && active.front().burstFrames == h.burstFrames);
        ++counts[ms == 24 ? 1 : ms == 8 ? 2 : 3];
        LoadModulator mod;
        mod.SetHitches(std::move(events));
        mod.NextTargetFrametimeMs(80, 0, onset - .01);
        VRR_CHECK(mod.GetLastHitchMs() == 0);
        mod.NextTargetFrametimeMs(-80, 0, onset);
        VRR_CHECK(mod.GetLastHitchMs() == ms);
    }
    for (const int count : counts) VRR_CHECK(count > 0);
}
