#pragma once

#include <array>
#include <cmath>
#include <filesystem>
#include <span>
#include <cstdint>
#include <string>
#include <vector>

namespace vrr::core {

constexpr double kCs2DefaultMYaw = 0.022;              // deg/count
constexpr double kCs2DefaultMPitch = 0.022;            // deg/count
constexpr double kCmPerInch = 2.54;
constexpr double kCs2StandardHfovDeg = 106.260205;     // 16:9 horizontal FOV

inline double ComputeCs2Edpi(int dpi, double sensitivity) {
    if (dpi <= 0 || !std::isfinite(sensitivity) || sensitivity <= 0.0) return 0.0;
    return static_cast<double>(dpi) * sensitivity;
}

inline double ComputeCs2CmPer360(int dpi, double sensitivity, double mYaw = kCs2DefaultMYaw) {
    const double edpi = ComputeCs2Edpi(dpi, sensitivity);
    if (edpi <= 0.0 || !std::isfinite(mYaw) || mYaw <= 0.0) return 0.0;
    return 360.0 * kCmPerInch / (edpi * mYaw);
}

inline double QuantizationSigmaDeg(double sensitivity, double mYaw = kCs2DefaultMYaw) {
    return (sensitivity * mYaw) / std::sqrt(12.0);
}

enum WasdMask : uint8_t {
    WasdNone = 0,
    WasdW = 1 << 0,
    WasdA = 1 << 1,
    WasdS = 1 << 2,
    WasdD = 1 << 3
};

struct ScoreMetadata {
    uint32_t dpi = 1600;
    double sensitivity = 1.0;
    double mYaw = kCs2DefaultMYaw;
    double pollingHz = 1000.0;
    std::string name;
};

struct InputSample {
    uint64_t timestampUs = 0;
    int32_t dx = 0;
    int32_t dy = 0;
    uint8_t wasdMask = WasdNone;
};

struct InputScoreData {
    ScoreMetadata meta;
    std::vector<InputSample> samples;

    double DurationSec() const {
        if (samples.empty()) return 0.0;
        return static_cast<double>(samples.back().timestampUs) / 1e6;
    }
};

struct CameraPose {
    double yawDeg = 0.0;
    double pitchDeg = 0.0;
    uint8_t wasdMask = WasdNone;
};

inline uint32_t ScoreCrc32(std::span<const uint8_t> bytes) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < t.size(); ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (auto byte : bytes) crc = table[(crc ^ byte) & 255u] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// .vrrscore binary format (little-endian POD).
bool SaveVrrScore(const std::string& path, const InputScoreData& score);
bool LoadVrrScore(const std::string& path, InputScoreData& outScore, std::string* outError = nullptr);

bool LoadVrrScorePath(const std::filesystem::path&, InputScoreData&, std::string* outError = nullptr);

struct CubicSplineSegment {
    double x0 = 0.0;
    double x1 = 0.0;
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0; // g(x) = a + b*t + c*t^2 + d*t^3, t = x - x0
};

class SmoothCubicSpline1D {
public:
    // Reinsch natural smoothing cubic spline via O(N) banded LDL^T (half-bandwidth 2).
    bool FitReinsch(const std::vector<double>& x,
                    const std::vector<double>& y,
                    double sigma,
                    double smoothingScale = 1.0);
    double Evaluate(double t) const;
    double EvaluateDerivative(double t) const;
    bool IsValid() const { return !segments_.empty(); }

private:
    std::vector<CubicSplineSegment> segments_;
    double xMin_ = 0.0;
    double xMax_ = 0.0;
};

enum class PlaybackMode { SmoothSpline, RawDiscrete };
enum class PlaybackState { Idle, Countdown, Playing, Finished };

class ScorePlayer {
public:
    static constexpr double kCountdownSec = 1.0;

    bool LoadScore(const InputScoreData& score, double smoothingScale = 1.0);
    void SetPlaybackMode(PlaybackMode mode);
    void SetVirtualDownsampleHz(double hz);
    void Trigger();
    void StopAndReset();
    void Advance(double dtSec);
    CameraPose SampleAtTime(double playTimeSec) const;
    CameraPose GetCurrentPose() const;

    PlaybackState GetState() const { return state_; }
    double GetCountdownRemainingSec() const { return countdownRemaining_; }
    double GetPlayTimeSec() const { return playTimeSec_; }
    double GetDurationSec() const { return durationSec_; }

private:
    struct RawNode {
        double t = 0.0;
        double yawDeg = 0.0;
        double pitchDeg = 0.0;
        uint8_t wasdMask = WasdNone;
    };
    void RebuildNodes();

    InputScoreData score_;
    double smoothingScale_ = 1.0;
    PlaybackMode mode_ = PlaybackMode::SmoothSpline;
    double virtualDownsampleHz_ = 0.0;
    double durationSec_ = 0.0;

    SmoothCubicSpline1D yawSpline_;
    SmoothCubicSpline1D pitchSpline_;
    std::vector<RawNode> rawNodes_; // cumulative angles at sample times (possibly downsampled)

    PlaybackState state_ = PlaybackState::Idle;
    double countdownRemaining_ = 0.0;
    double playTimeSec_ = 0.0;
};

enum class BuiltinScoreId {
    Score01_SteadyTrack,
    Score02_EntryClear,
    Score03_StrafeMirror,
    Score04_LoadSectorSweep
};

InputScoreData GenerateBuiltinScore(BuiltinScoreId id, const ScoreMetadata& meta = {});

} // namespace vrr::core
