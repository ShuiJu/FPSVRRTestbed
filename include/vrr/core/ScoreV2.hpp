#pragma once

#include "vrr/core/InputTimeline.hpp"
#include "vrr/core/HumanLock.hpp"
#include "vrr/core/CausalTracker.hpp"
#include <filesystem>

namespace vrr::core {

struct ScoreMetaV2 {
    uint32_t dpi = 1600;
    double sensitivity = .4, mYaw = .022, mPitch = .022;
    double configuredHz = 0, observedHz = 0, activeHz = 0;
    uint32_t quality = PerPacket;
    uint64_t dropped = 0;
    std::string name;
};
struct ScoreScene {
    TrajectorySpec track;
    uint32_t targetId = 0, faction = 0, layout = 0, aspect = 0;
    double radius = kAgentHeadRadiusM, eyeX = 0, eyeY = kCameraEyeY, eyeZ = 0;
    double yaw0 = 0, pitch0 = 0, fov4x3 = 90;
    uint32_t width = 1920, height = 1080, flags = 0;
};
struct ScoreKey { Segment segment; uint32_t kind; };
enum class ScoreTracker { None, Perfect, HumanLockV1, CausalTrackerV1 };
enum class ScoreLighting { BrightNeutral, DarkStress };
using ScoreWall = WallBox;
struct ScoreEvent { TimeNs t; uint32_t id, type; };
struct ScorePlan {
    ScoreTracker tracker = ScoreTracker::None;
    ScoreLighting lighting = ScoreLighting::BrightNeutral;
    uint64_t motionSeed = 0, digest = 0;
    std::vector<double> params;
    std::vector<ScoreWall> walls;
    std::vector<ScoreEvent> events;
};
struct ScoreCut {
    int64_t cutTick = 0;
    uint64_t lastSeq = kEmptySequence, contentId = 0;
    TimeNs sceneElapsedNs = 0;
};
struct ScoreHit { int64_t tick; uint64_t seq; uint32_t targetId, result; };
struct ScoreDocument {
    uint32_t version = 2;
    InputScoreData legacy;
    uint64_t qpcHz = 1000000000;
    int64_t originQpc = 0, durationTicks = 0;
    ScoreMetaV2 meta;
    ScoreScene scene;
    std::vector<ScoreKey> keys;
    ScorePlan plan;
    std::vector<RawPacket> packets;
    std::vector<ScoreCut> cuts{{}};
    std::vector<ScoreHit> hits;
};
inline constexpr size_t kMaxScoreRecords = 5000000;
bool EncodeScoreV2(const ScoreDocument&, std::vector<uint8_t>&, std::string&);
bool DecodeScoreV2(std::span<const uint8_t>, ScoreDocument&, std::string&);
bool LoadScoreDocument(const std::filesystem::path&, ScoreDocument&, std::string&);
bool SaveScoreV2(const std::filesystem::path&, const ScoreDocument&, std::string* error = nullptr);

enum class ReplayClock { EventTime, OriginalCuts };
struct ReplaySample {
    InputPose camera;
    TimeNs elapsed = 0;
    uint64_t lastSeq = kEmptySequence;
    TargetState target;
    std::optional<SceneSample> practice;
    bool evaluable = false;
};
// A cursor belongs to one immutable document; Reset before changing documents.
class ScoreReplay {
public:
    void Reset(const ScoreDocument&);
    ReplaySample At(const ScoreDocument&, TimeNs, ReplayClock);
    ReplaySample AtCut(const ScoreDocument&, size_t index);
private:
    ReplaySample ApplyPrefix(const ScoreDocument&, uint64_t, TimeNs, TimeNs);
    void ResetPose(const ScoreDocument&);
    InputPose pose_;
    uint64_t next_ = 0;
    TimeNs eventTime_ = 0;
    CompiledTrack track_;
    std::optional<LockPlan> lock_;
    std::optional<CausalCurve> causal_;
    bool evaluable_ = false;
};
bool CanReplay(const ScoreDocument&);
ReplaySample ReplayAt(const ScoreDocument&, TimeNs, ReplayClock);

} // namespace vrr::core
