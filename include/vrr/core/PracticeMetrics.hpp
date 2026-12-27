#pragma once

#include "vrr/core/InputTimeline.hpp"
#include "vrr/core/CausalTracker.hpp"
#include "vrr/core/PracticePlan.hpp"

namespace vrr::core {

struct PracticeFrame {
    TimeNs sample; // on the input timeline; pose/scene evaluated at this cutoff
    std::optional<TimeNs> present; // successful submit, NOT measured luminance
    uint64_t lastSeq = kEmptySequence, contentId = 0;
};
struct InputTimeline {
    uint64_t hz = 1'000'000'000;
    TimeNs duration = 0;
    InputPose initial;
    std::span<const RawPacket> packets; // relative ticks; sorted by (tick, seq)
    std::span<const PracticeFrame> frames;
    double sensitivity = .4, mYaw = .022, mPitch = .022;
    bool valid = true;
    const CausalCurve* automatic = nullptr; // passive ADAD only; cannot coexist with input packets
    bool perfectLock = false; // passive ADAD exact head lock demo
};
struct PracticeClick {
    TimeNs at;
    uint64_t seq;
    ShotResult world;
    std::optional<ShotResult> submittedFrame;
    bool prepress, cooldown, fired;
};
struct TrackingPoint {
    double angular, yawError, pitchError, normalized, targetYaw, targetYawRate;
    bool hittable, onHead;
};
struct TrackingInterval {
    TimeNs begin, end;
    TrackingPoint point;
};
TrackingPoint MeasureTracking(const SceneSample&, const AimRay&, double yaw, double pitch);
struct Recovery {
    TimeNs anchor;
    std::optional<TimeNs> duration;
    bool neverLost = false, censored = false;
    double overshoot = 0, endpointOvershoot = 0;
};
struct EpisodeMetrics {
    PathKind kind = PathKind::Static;
    double depth = 0;
    bool valid = false, complete = false, catchTrial = false, simpleRt = false;
    int side = 0;
    std::optional<TimeNs> tBodySilhouette, tSilhouette, tCenter, tGeo, tSample, tPresent, tVisible, tDown;
    std::optional<TimeNs> rtFromSample, rtFromPresent, timeToKill, lockHead;
    bool prepressSample = false, prepressPresent = false;
    bool prepress = false, falseAlarm = false, firstShotHit = false, rightCensored = false;
    TimeNs followup = 0, hittable = 0;
    std::optional<double> onHeadPct, rms, peak, submittedOnHeadPct, submittedRms;
    std::vector<PracticeClick> clicks;
    std::vector<Recovery> recovery;
    std::vector<TrackingInterval> tracking;
    size_t commands = 0, forcedCommands = 0;
};
struct DepthReport {
    double depth = 0;
    size_t total = 0, valid = 0, catches = 0, falseAlarms = 0, prepress = 0, firstHits = 0, censored = 0;
    size_t prepressSample = 0, prepressPresent = 0, reactions = 0, recovered = 0, recoveries = 0, recover250 = 0;
    size_t commands = 0, forcedCommands = 0, recoveryCensored = 0, neverLost = 0;
    std::optional<double> firstHitRate, onHeadPct, rms;
    std::array<std::optional<TimeNs>,3> sampleRt{}, presentRt{}, hitQuantile{}, hitQuantileWithoutPrepress{}, recoveryQuantile{};
    // Cumulative hit proportions at 250 ms intervals, through 1.5 s, with/without prepress trials.
    std::array<std::optional<double>,6> cumulative{}, cumulativeWithoutPrepress{};
};
EpisodeMetrics ScoreEpisode(const PracticePlan&, const InputTimeline&);
std::array<DepthReport,3> SummarizePractice(std::span<const EpisodeMetrics>, PathKind kind, bool simpleRt = false);

} // namespace vrr::core
