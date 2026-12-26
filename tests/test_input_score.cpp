#include "vrr/core/ScoreV2.hpp"
#include "TestHarness.hpp"
#include "vrr/core/InputScore.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

using namespace vrr::core;

VRR_TEST(input_score, cs2_edpi_and_cm_per_360) {
    VRR_CHECK_NEAR(ComputeCs2Edpi(1600, 1.0), 1600.0, 1e-12);
    VRR_CHECK_NEAR(ComputeCs2CmPer360(1600, 1.0), 25.9772727272727, 1e-10);
    VRR_CHECK_NEAR(ComputeCs2Edpi(800, 1.0), 800.0, 1e-12);
    VRR_CHECK_NEAR(ComputeCs2CmPer360(800, 1.0), 51.9545454545455, 1e-10);
    VRR_CHECK_NEAR(ComputeCs2Edpi(400, 2.0), 800.0, 1e-12);
    VRR_CHECK_NEAR(ComputeCs2CmPer360(400, 2.0), 51.9545454545455, 1e-10);
    VRR_CHECK_NEAR(ComputeCs2Edpi(800, 1.25), 1000.0, 1e-12);
    VRR_CHECK_NEAR(ComputeCs2CmPer360(800, 1.25), 41.5636363636364, 1e-10);
    VRR_CHECK_NEAR(ComputeCs2CmPer360(800, 1.0, 0.044), 25.9772727272727, 1e-10);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (int dpi : {0, -1}) {
        VRR_CHECK(ComputeCs2Edpi(dpi, 1.0) == 0.0);
        VRR_CHECK(ComputeCs2CmPer360(dpi, 1.0) == 0.0);
    }
    for (double sensitivity : {0.0, -1.0, nan, inf, -inf}) {
        VRR_CHECK(ComputeCs2Edpi(800, sensitivity) == 0.0);
        VRR_CHECK(ComputeCs2CmPer360(800, sensitivity) == 0.0);
    }
    for (double yaw : {0.0, -1.0, nan, inf, -inf})
        VRR_CHECK(ComputeCs2CmPer360(800, 1.0, yaw) == 0.0);
}

namespace {

// Build a 4.0 s, 1000 Hz composite track: 1.0-2.5 s steady 100 deg/s, 2.5-3.2 s flick 200 deg/s,
// rest static. Quantized to integer counts, remainder-preserving, with per-sample dither
// (uniform quantization noise <= 0.5 count).
struct TrackData {
    InputScoreData score;
    std::vector<double> trueYawDeg;  // ground-truth cumulative angle at each sample
    std::vector<double> sampleTimes;
};

TrackData BuildCompositeTrack() {
    TrackData td;
    td.score.meta.dpi = 1600;
    td.score.meta.sensitivity = 1.0;
    td.score.meta.mYaw = kCs2DefaultMYaw;
    td.score.meta.pollingHz = 1000.0;
    td.score.meta.name = "CompositeTrack";
    const double degPerCount = td.score.meta.sensitivity * td.score.meta.mYaw;
    const int N = 4000;
    td.score.samples.resize(N);
    td.trueYawDeg.resize(N);
    td.sampleTimes.resize(N);

    // Deterministic pseudo-random dither in [-0.5, 0.5) count for quantization-noise realism.
    uint64_t state = 0x12345678ull;
    auto nextU = [&]() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>((state >> 11) & 0xFFFFFF) / static_cast<double>(0x1000000);
    };

    double cumDeg = 0.0;
    long long prevCounts = 0;
    for (int i = 0; i < N; ++i) {
        const double t = static_cast<double>(i) * 1e-3;
        td.sampleTimes[i] = t;
        double rate = 0.0;
        if (t >= 1.0 && t < 2.5) rate = 100.0;
        else if (t >= 2.5 && t < 3.2) rate = 200.0;
        cumDeg += rate * 1e-3;
        td.trueYawDeg[i] = cumDeg;

        const double countsExact = cumDeg / degPerCount;
        // Plain nearest-integer quantization of cumulative angle to integer mouse counts.
        const long long counts = std::llround(countsExact);
        InputSample s;
        s.timestampUs = static_cast<uint64_t>(i) * 1000ull;
        s.dx = static_cast<int32_t>(counts - prevCounts);
        s.dy = 0;
        s.wasdMask = WasdMask::WasdNone;
        prevCounts = counts;
        // Also track true yaw at quantized cumulative counts for fair comparison.
        td.score.samples[i] = s;
    }
    return td;
}

double PixelFromDeg(double deg) {
    // 2560 px over HFOV 106.26 deg.
    return deg * 2560.0 / kCs2StandardHfovDeg;
}

} // namespace

VRR_TEST(input_score, quantization_sigma_basic) {
    VRR_CHECK_NEAR(QuantizationSigmaDeg(1.0), 0.022 / std::sqrt(12.0), 1e-12);
    VRR_CHECK_NEAR(QuantizationSigmaDeg(2.0), 0.044 / std::sqrt(12.0), 1e-12);
}

VRR_TEST(input_score, reinsch_spline_dealiasing) {
    const TrackData td = BuildCompositeTrack();
    const double sigma = QuantizationSigmaDeg(td.score.meta.sensitivity, td.score.meta.mYaw);
    VRR_CHECK(sigma > 0.0);

    // Smoothing budget S = 2 * n: suppresses the periodic quantization sawtooth of the
    // 100 deg/s track below the 0.01 px threshold while staying below sigma noise level.
    ScorePlayer smooth;
    VRR_CHECK(smooth.LoadScore(td.score, 2.0));
    smooth.SetPlaybackMode(PlaybackMode::SmoothSpline);

    ScorePlayer raw;
    VRR_CHECK(raw.LoadScore(td.score, 2.0));
    raw.SetPlaybackMode(PlaybackMode::RawDiscrete);

    // Evaluate at 300 FPS frame times. Steady windows exclude the instantaneous velocity
    // discontinuities at t=1.0 / 2.5 / 3.2 where any C2 smoothing spline rings briefly.
    const double frameDt = 1.0 / 300.0;
    double sumSqPose = 0.0, sumSqPoseRaw = 0.0;
    double sumSqDisp = 0.0, sumSqDispRaw = 0.0;
    int countPose = 0, countDisp = 0;
    double maxFlickErr = 0.0;
    double prevTruth = 0.0, prevSmooth = 0.0, prevRaw = 0.0;
    bool havePrev = false;
    for (double t = 1.0; t < 3.25; t += frameDt) {
        const double idxF = t * 1000.0;
        const size_t i0 = static_cast<size_t>(std::floor(idxF));
        if (i0 + 1 >= td.trueYawDeg.size()) break;
        const double frac = idxF - static_cast<double>(i0);
        const double truth = td.trueYawDeg[i0] * (1.0 - frac) + td.trueYawDeg[i0 + 1] * frac;
        const double ys = smooth.SampleAtTime(t).yawDeg;
        const double yr = raw.SampleAtTime(t).yawDeg;

        const bool trackSteady = (t >= 1.10 && t < 2.40);
        if (trackSteady) {
            const double ps = PixelFromDeg(ys - truth);
            const double pr = PixelFromDeg(yr - truth);
            sumSqPose += ps * ps;
            sumSqPoseRaw += pr * pr;
            ++countPose;
            if (havePrev) {
                const double dTruth = truth - prevTruth;
                const double es = PixelFromDeg((ys - prevSmooth) - dTruth);
                const double er = PixelFromDeg((yr - prevRaw) - dTruth);
                sumSqDisp += es * es;
                sumSqDispRaw += er * er;
                ++countDisp;
            }
        }
        if (t >= 2.55 && t < 3.15) {
            const double es = std::abs(ys - truth);
            if (es > maxFlickErr) maxFlickErr = es;
        }
        prevTruth = truth;
        prevSmooth = ys;
        prevRaw = yr;
        havePrev = true;
    }
    const double poseSmooth = std::sqrt(sumSqPose / countPose);
    const double poseRaw = std::sqrt(sumSqPoseRaw / countPose);
    const double dispSmooth = std::sqrt(sumSqDisp / countDisp);
    const double dispRaw = std::sqrt(sumSqDispRaw / countDisp);
    const double ratio = dispRaw / std::max(1e-12, dispSmooth);
    std::printf("  Reinsch track (1.10-2.40 s): pose RMSE smooth=%.6f px raw=%.6f px\n", poseSmooth, poseRaw);
    std::printf("  Reinsch displacement RMSE: smooth=%.6f px raw=%.6f px improvement=%.1fx; flick peak err=%.5f deg\n",
                dispSmooth, dispRaw, ratio, maxFlickErr);
    VRR_CHECK(dispSmooth < 0.01);
    VRR_CHECK(ratio > 100.0);
    VRR_CHECK(maxFlickErr < 0.03);

    // Zero-margin check: spline exact for linear data with no noise.
    std::vector<double> x(100), y(100);
    for (int i = 0; i < 100; ++i) {
        x[i] = i * 0.001;
        y[i] = 50.0 * x[i];
    }
    SmoothCubicSpline1D spl;
    VRR_CHECK(spl.FitReinsch(x, y, 0.0, 1.0));
    VRR_CHECK(spl.IsValid());
    // Evaluate within data span.
    VRR_CHECK_NEAR(spl.Evaluate(0.05), 2.5, 1e-6);
    VRR_CHECK_NEAR(spl.EvaluateDerivative(0.05), 50.0, 1e-3);
}

VRR_TEST(input_score, long_frame_time_index_zero_drift) {
    InputScoreData sc;
    sc.meta.name = "Steady100";
    const double degPerCount = sc.meta.sensitivity * sc.meta.mYaw;
    const int N = 1001;
    sc.samples.resize(N);
    double cumDeg = 0.0;
    long long prev = 0;
    for (int i = 0; i < N; ++i) {
        if (i > 0) cumDeg += 100.0 * 1e-3;
        const long long counts = std::llround(cumDeg / degPerCount);
        InputSample s;
        s.timestampUs = static_cast<uint64_t>(i) * 1000ull;
        s.dx = static_cast<int32_t>(counts - prev);
        prev = counts;
        sc.samples[i] = s;
    }
    ScorePlayer player;
    VRR_CHECK(player.LoadScore(sc, 1.0));
    player.SetPlaybackMode(PlaybackMode::SmoothSpline);
    player.Trigger();
    player.Advance(1.0); // finish countdown exactly
    VRR_CHECK(player.GetState() == PlaybackState::Playing);
    VRR_CHECK_NEAR(player.GetPlayTimeSec(), 0.0, 1e-12);

    player.Advance(0.500); // normal frame times
    const double tBefore = player.GetPlayTimeSec();
    VRR_CHECK_NEAR(tBefore, 0.5, 1e-12);
    player.Advance(0.020); // injected 20 ms long frame
    VRR_CHECK_NEAR(player.GetPlayTimeSec(), 0.520, 1e-12);

    const double sampleA = 0.5;
    const double yawA = player.SampleAtTime(sampleA).yawDeg;
    const double yawB = player.GetCurrentPose().yawDeg;
    std::printf("  long frame yaw jump: %.6f deg (expect 2.000 deg)\n", yawB - yawA);
    VRR_CHECK_NEAR(yawB - yawA, 2.0, 1e-3);

    // Advance to the end: clamps exactly to duration, enters Finished.
    player.Advance(10.0);
    VRR_CHECK(player.GetState() == PlaybackState::Finished);
    VRR_CHECK_NEAR(player.GetPlayTimeSec(), player.GetDurationSec(), 1e-12);
    VRR_CHECK_NEAR(player.GetDurationSec(), 1.0, 1e-12);

    // Countdown state machine honors 1.0 s minimum, excess rolls into play.
    ScorePlayer p2;
    VRR_CHECK(p2.LoadScore(sc, 1.0));
    p2.Trigger();
    VRR_CHECK(p2.GetState() == PlaybackState::Countdown);
    VRR_CHECK_NEAR(p2.GetCountdownRemainingSec(), 1.0, 1e-12);
    p2.Advance(0.4);
    VRR_CHECK(p2.GetState() == PlaybackState::Countdown);
    VRR_CHECK_NEAR(p2.GetCountdownRemainingSec(), 0.6, 1e-12);
    p2.Advance(0.6 + 0.1);
    VRR_CHECK(p2.GetState() == PlaybackState::Playing);
    VRR_CHECK_NEAR(p2.GetPlayTimeSec(), 0.1, 1e-12);
    p2.StopAndReset();
    VRR_CHECK(p2.GetState() == PlaybackState::Idle);
    VRR_CHECK_NEAR(p2.GetPlayTimeSec(), 0.0, 1e-12);
}

VRR_TEST(input_score, virtual_downsample_alias) {
    InputScoreData sc;
    const double degPerCount = sc.meta.sensitivity * sc.meta.mYaw;
    const int N = 1001;
    sc.samples.resize(N);
    double cum = 0.0;
    long long prev = 0;
    for (int i = 0; i < N; ++i) {
        if (i > 0) cum += 100.0 * 1e-3;
        const long long c = std::llround(cum / degPerCount);
        InputSample s;
        s.timestampUs = static_cast<uint64_t>(i) * 1000ull;
        s.dx = static_cast<int32_t>(c - prev);
        prev = c;
        sc.samples[i] = s;
    }
    ScorePlayer p500, p1000;
    VRR_CHECK(p500.LoadScore(sc, 1.0));
    p500.SetPlaybackMode(PlaybackMode::RawDiscrete);
    p500.SetVirtualDownsampleHz(500.0);
    VRR_CHECK(p1000.LoadScore(sc, 1.0));
    p1000.SetPlaybackMode(PlaybackMode::RawDiscrete);
    // At 500 Hz downsampling updates only every 2 ms -> step at t=0.5 and t=0.502 differ.
    const double a = p500.SampleAtTime(0.5005).yawDeg;
    const double b = p500.SampleAtTime(0.5010).yawDeg;
    const double c = p500.SampleAtTime(0.5015).yawDeg;
    std::printf("  500Hz downsample step: %.5f %.5f %.5f\n", a, b, c);
    VRR_CHECK_NEAR(a, b, 1e-12); // no update inside the 2ms bucket
    VRR_CHECK(a > 49.0 && a < 50.05); // near 0.5 s * 100 deg/s
    VRR_CHECK(p500.SampleAtTime(0.5021).yawDeg > c + 0.05);
    VRR_CHECK(p1000.SampleAtTime(0.5005).yawDeg != p1000.SampleAtTime(0.5015).yawDeg);
}

VRR_TEST(input_score, virtual_polling_keeps_final_partial_bucket_without_lookahead) {
    InputScoreData score;
    score.samples = {{0, 0, 0, WasdNone}, {1500, 10, 0, WasdNone}, {2400, 15, 0, WasdNone}};
    ScorePlayer player;
    player.SetPlaybackMode(PlaybackMode::RawDiscrete);
    player.SetVirtualDownsampleHz(500.0);
    VRR_CHECK(player.LoadScore(score));
    VRR_CHECK_NEAR(player.SampleAtTime(0.0019).yawDeg, 0.0, 1e-12);
    VRR_CHECK_NEAR(player.SampleAtTime(0.0021).yawDeg, 10.0 * score.meta.mYaw, 1e-12);
    VRR_CHECK_NEAR(player.SampleAtTime(0.0024).yawDeg, 25.0 * score.meta.mYaw, 1e-12);
}

VRR_TEST(input_score, vrrscore_roundtrip_and_corruption) {
    InputScoreData sc;
    sc.meta.dpi = 3200;
    sc.meta.sensitivity = 1.25;
    sc.meta.mYaw = 0.022;
    sc.meta.pollingHz = 2000.0;
    sc.meta.name = "RoundTripScore";
    for (int i = 0; i < 50; ++i) {
        InputSample s;
        s.timestampUs = static_cast<uint64_t>(i) * 500ull;
        s.dx = (i % 7) - 3;
        s.dy = (i % 5) - 2;
        s.wasdMask = static_cast<uint8_t>((i % 4 == 0) ? WasdW : WasdNone);
        sc.samples.push_back(s);
    }
    const std::string path = "vrr_test_tmp.vrrscore";
    VRR_CHECK(SaveVrrScore(path, sc));
    InputScoreData loaded;
    std::string err;
    VRR_CHECK(LoadVrrScore(path, loaded, &err));
    VRR_CHECK(loaded.meta.dpi == sc.meta.dpi);
    VRR_CHECK_NEAR(loaded.meta.sensitivity, sc.meta.sensitivity, 1e-12);
    VRR_CHECK_NEAR(loaded.meta.mYaw, sc.meta.mYaw, 1e-12);
    VRR_CHECK_NEAR(loaded.meta.pollingHz, sc.meta.pollingHz, 1e-12);
    VRR_CHECK(loaded.meta.name == sc.meta.name);
    VRR_CHECK(loaded.samples.size() == sc.samples.size());
    for (size_t i = 0; i < sc.samples.size(); ++i) {
        VRR_CHECK(loaded.samples[i].timestampUs == sc.samples[i].timestampUs);
        VRR_CHECK(loaded.samples[i].dx == sc.samples[i].dx);
        VRR_CHECK(loaded.samples[i].dy == sc.samples[i].dy);
        VRR_CHECK(loaded.samples[i].wasdMask == sc.samples[i].wasdMask);
    }
    VRR_CHECK_NEAR(loaded.DurationSec(), 49 * 0.0005, 1e-9);

    // Corrupt magic -> rejected.
    {
        // Flip first byte via a second temp file using standard streams.
        std::string raw;
        {
            std::ifstream in(path, std::ios::binary);
            raw.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
        std::string bad = raw;
        bad[0] = 'X';
        const std::string badPath = "vrr_test_tmp_bad.vrrscore";
        {
            std::ofstream out(badPath, std::ios::binary | std::ios::trunc);
            out.write(bad.data(), static_cast<std::streamsize>(bad.size()));
        }
        InputScoreData tmp;
        std::string e2;
        VRR_CHECK(!LoadVrrScore(badPath, tmp, &e2));
        VRR_CHECK(!e2.empty());

        // Truncated file -> rejected.
        const std::string truncPath = "vrr_test_tmp_trunc.vrrscore";
        {
            std::ofstream out(truncPath, std::ios::binary | std::ios::trunc);
            out.write(raw.data(), static_cast<std::streamsize>(raw.size() / 2));
        }
        VRR_CHECK(!LoadVrrScore(truncPath, tmp, &e2));

        // Missing file -> rejected.
        VRR_CHECK(!LoadVrrScore("vrr_test_tmp_missing.vrrscore", tmp, &e2));

        std::error_code ec;
        std::filesystem::remove(badPath, ec);
        std::filesystem::remove(truncPath, ec);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

VRR_TEST(input_score, builtin_scores_valid) {
    const BuiltinScoreId ids[4] = {BuiltinScoreId::Score01_SteadyTrack, BuiltinScoreId::Score02_EntryClear,
                                   BuiltinScoreId::Score03_StrafeMirror, BuiltinScoreId::Score04_LoadSectorSweep};
    for (BuiltinScoreId id : ids) {
        const InputScoreData sc = GenerateBuiltinScore(id);
        const double dur = sc.DurationSec();
        std::printf("  builtin '%s': samples=%zu duration=%.3f s dpi=%u pollHz=%.0f\n", sc.meta.name.c_str(),
                    sc.samples.size(), dur, sc.meta.dpi, sc.meta.pollingHz);
        VRR_CHECK(!sc.samples.empty());
        VRR_CHECK(dur >= 6.0 && dur <= 8.0);
        VRR_CHECK(sc.meta.dpi == 1600);
        VRR_CHECK(sc.meta.pollingHz == 1000.0);
        VRR_CHECK(sc.meta.sensitivity > 0.0);
        VRR_CHECK(!sc.meta.name.empty());
        // Timestamps strictly increasing at 1 kHz.
        for (size_t i = 1; i < sc.samples.size(); ++i) {
            VRR_CHECK(sc.samples[i].timestampUs > sc.samples[i - 1].timestampUs);
        }
    }

    // Score04 sweeps across the [0, 65] deg load sector.
    const InputScoreData sweep = GenerateBuiltinScore(BuiltinScoreId::Score04_LoadSectorSweep);
    double cumYaw = 0.0;
    double minYaw = 1e9, maxYaw = -1e9;
    for (const auto& s : sweep.samples) {
        cumYaw += static_cast<double>(s.dx) * sweep.meta.sensitivity * sweep.meta.mYaw;
        minYaw = std::min(minYaw, cumYaw);
        maxYaw = std::max(maxYaw, cumYaw);
    }
    std::printf("  Score04 yaw excursion: [%.2f, %.2f] deg\n", minYaw, maxYaw);
    VRR_CHECK(minYaw <= 1.0);
    VRR_CHECK(maxYaw >= 65.0);

    // Strafe mirror toggles A and D masks.
    const InputScoreData strafe = GenerateBuiltinScore(BuiltinScoreId::Score03_StrafeMirror);
    bool sawA = false, sawD = false;
    for (const auto& s : strafe.samples) {
        if (s.wasdMask & WasdA) sawA = true;
        if (s.wasdMask & WasdD) sawD = true;
    }
    VRR_CHECK(sawA);
    VRR_CHECK(sawD);
}

VRR_TEST(input_score, version_one_read_only_pitch_adapter) {
    using namespace vrr::core;
    InputScoreData source;
    source.meta.sensitivity = .4;
    source.samples = {{0,0,0,0},{1000,0,10,0}};
    const std::string path = "vrr_v1_pitch_test.vrrscore";
    VRR_CHECK(SaveVrrScore(path,source));
    ScoreDocument doc;
    std::string error;
    VRR_CHECK(LoadScoreDocument(std::filesystem::path(path),doc,error) && doc.version == 1);
    VRR_CHECK_NEAR(ReplayAt(doc,1000000,ReplayClock::EventTime).camera.pitch,-.088,1e-14);
    std::error_code ec;
    std::filesystem::remove(path,ec);
}
