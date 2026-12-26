#pragma once

#include "vrr/core/Types.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace vrr::core {

struct YawLoadSector {
    double centerYawDeg = 42.5;
    double sigmaYawDeg = 15.0;
    double fpsDropRatio = 0.45;
};

enum class TimeModulationType { None, Sine, Step };

struct TimeModulation {
    TimeModulationType type = TimeModulationType::None;
    double amplitudeFps = 0.0;
    double frequencyHz = 0.25;
    double dutyCycle = 0.5;
};

enum class HitchTriggerType { Timestamp, YawCrossing };

struct HitchEvent {
    HitchTriggerType trigger = HitchTriggerType::Timestamp;
    double triggerTimeSec = 0.0;
    double triggerYawDeg = 0.0;
    double durationMs = 20.0;
    int burstFrames = 1;
    double burstDecay = 1.0;
    bool fired = false;
    int remainingBurstFrames = 0;
    int firedBurstIndex = 0;
};

std::vector<HitchEvent> StudyHitchEvents(uint64_t armSeed, double segmentSeconds,
                                         std::optional<uint64_t> onsetSeed = std::nullopt);

struct LoadModulatorConfig {
    double baseFps = 300.0;
    double minFrametimeMs = 0.5;
    double maxFrametimeMs = 200.0;
    BottleneckMode bottleneck = BottleneckMode::CpuPaced;
    std::vector<YawLoadSector> yawSectors;
    TimeModulation timeMod;
    std::vector<HitchEvent> hitches;
};

class LoadModulator {
public:
    void Configure(const LoadModulatorConfig& cfg);
    void SetAlphaPattern(std::vector<double> alphaPattern);
    void Reset();
    void SetHitches(std::vector<HitchEvent>);

    double EvaluateBaseFps(double yawDeg, double pitchDeg, double timeSec) const;
    double NextTargetFrametimeMs(double yawDeg, double pitchDeg, double timeSec);

    BottleneckMode GetBottleneckMode() const { return config_.bottleneck; }
    double GetLastHitchMs() const { return lastHitchMs_; }
    double GetLastBaseFps() const { return lastBaseFps_; }
    double GetLastAlpha() const { return lastAlpha_; }

private:
    LoadModulatorConfig config_;
    std::vector<double> alphaPattern_;
    size_t frameIndex_ = 0;
    bool hasPrevYaw_ = false;
    double prevYawDeg_ = 0.0;
    double lastHitchMs_ = 0.0;
    double lastBaseFps_ = 300.0;
    double lastAlpha_ = 1.0;
};

} // namespace vrr::core
