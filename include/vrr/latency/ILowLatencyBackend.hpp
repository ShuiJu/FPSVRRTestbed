#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Forward declaration only: the latency layer never dereferences the D3D12 device except to
// hand it to the vendor SDK / driver entry points.
struct ID3D12Device;

namespace vrr::latency {

enum class LowLatencyVendor { None, NvidiaReflex, AmdAntiLag2 };
enum class LowLatencyMode { Off, On, OnBoost };

enum class LatencyMarkerType {
    InputSample,
    TriggerFlash,
    SimulationStart,
    SimulationEnd,
    RenderSubmitStart,
    RenderSubmitEnd,
    PresentStart,
    PresentEnd
};

inline const char* LowLatencyVendorToString(LowLatencyVendor v) {
    switch (v) {
    case LowLatencyVendor::NvidiaReflex:
        return "NvidiaReflex";
    case LowLatencyVendor::AmdAntiLag2:
        return "AmdAntiLag2";
    case LowLatencyVendor::None:
    default:
        return "None";
    }
}

inline const char* LowLatencyModeToString(LowLatencyMode m) {
    switch (m) {
    case LowLatencyMode::On:
        return "on";
    case LowLatencyMode::OnBoost:
        return "boost";
    case LowLatencyMode::Off:
    default:
        return "off";
    }
}

// When synthetic GPU load is active (gpuLoadMs > 0) we are deliberately saturating the GPU to
// measure hardware-side latency; a CPU side FramePacer::WaitFrame sleep would fight the driver's
// Reflex / Anti-Lag 2 sleep and must be bypassed.
inline bool ShouldBypassExternalFramePacer(LowLatencyMode /*mode*/, double gpuLoadMs) {
    return gpuLoadMs > 0.0;
}

struct ReflexAutoCapEstimate {
    double refreshHz = 0.0;
    double formula3600Fps = 0.0;  // H - H^2 / 3600.0
    double formula4096Fps = 0.0;  // H - H^2 / 4096.0
    double margin3600Ms = 0.0;    // 1000/cap - 1000/H
    double margin4096Ms = 0.0;
};

inline ReflexAutoCapEstimate ComputeReflexAutoCap(double refreshHz) {
    ReflexAutoCapEstimate e;
    e.refreshHz = refreshHz;
    if (refreshHz <= 0.0) return e;
    e.formula3600Fps = refreshHz - (refreshHz * refreshHz) / 3600.0;
    e.formula4096Fps = refreshHz - (refreshHz * refreshHz) / 4096.0;
    if (e.formula3600Fps > 0.0)
        e.margin3600Ms = (1000.0 / e.formula3600Fps) - (1000.0 / refreshHz);
    if (e.formula4096Fps > 0.0)
        e.margin4096Ms = (1000.0 / e.formula4096Fps) - (1000.0 / refreshHz);
    return e;
}

struct LatencyTelemetrySnapshot {
    bool supported = false;
    LowLatencyVendor vendor = LowLatencyVendor::None;
    LowLatencyMode mode = LowLatencyMode::Off;
    uint64_t calledSleepCount = 0;
    uint64_t flashMarkerCount = 0;
    uint64_t completedMarkerFrames = 0;
    uint64_t pairingViolationCount = 0;
    bool pclSamplesAvailable = false;
    double lastPcLatencyMs = 0.0;
    double meanPcLatencyMs = 0.0;
    double p99PcLatencyMs = 0.0;
    std::vector<double> recentPcLatencyMs;  // at most the most recent 64 frames
    std::string statusMessage;
};

// Strict pairing validator shared by the backends and unit tests.
//
// Rules:
//  - frameId must be > 0 (otherwise a violation is recorded).
//  - SimulationEnd requires a prior SimulationStart on the same frameId.
//  - RenderSubmitEnd requires a prior RenderSubmitStart on the same frameId.
//  - PresentEnd requires a prior PresentStart on the same frameId; when PresentEnd completes a
//    frame whose three Start/End pairs are all valid and violation-free, completedFrames_++.
//  - A Start/End marker may not be sent twice for the same frameId (duplicate -> violation).
class FrameMarkerPairTracker {
public:
    bool Record(uint64_t frameId, LatencyMarkerType type);
    uint64_t GetViolationCount() const { return violations_; }
    uint64_t GetCompletedFrames() const { return completedFrames_; }
    void Reset();

private:
    bool IsClosed(uint64_t frameId) const;
    void CloseFrame(uint64_t frameId);

    // Consecutive markers need no lookup or allocation. Only interleaved, unfinished frames
    // need individual entries; closed frames are merged into inclusive ID ranges.
    uint64_t hotFrameId_ = 0;
    uint8_t hotMarkers_ = 0;
    std::unordered_map<uint64_t, uint8_t> interleavedFrames_;
    std::map<uint64_t, uint64_t> closedFrames_;
    uint64_t violations_ = 0;
    uint64_t completedFrames_ = 0;
};

class ILowLatencyBackend {
public:
    virtual ~ILowLatencyBackend() = default;

    virtual LowLatencyVendor GetVendor() const = 0;
    virtual const char* GetName() const = 0;
    virtual bool Initialize(ID3D12Device* device, std::string* outError = nullptr) = 0;
    virtual void Shutdown() = 0;
    virtual bool IsSupported() const = 0;

    virtual bool SetMode(LowLatencyMode mode, uint32_t frameLimitUs = 0) = 0;
    virtual LowLatencyMode GetMode() const = 0;

    // Standard 6-phase hooks.
    virtual void BeginFrameSleep(uint64_t frameId) = 0;
    virtual void MarkInputSample(uint64_t frameId) = 0;
    virtual void MarkTriggerFlash(uint64_t frameId) = 0;
    virtual void MarkSimulationStart(uint64_t frameId) = 0;
    virtual void MarkSimulationEnd(uint64_t frameId) = 0;
    virtual void MarkRenderSubmitStart(uint64_t frameId) = 0;
    virtual void MarkRenderSubmitEnd(uint64_t frameId) = 0;
    virtual void MarkEndOfFrameRendering(uint64_t frameId) = 0;  // Anti-Lag 2: call before Present
    virtual void MarkPresentStart(uint64_t frameId) = 0;
    virtual void MarkPresentEnd(uint64_t frameId) = 0;

    virtual LatencyTelemetrySnapshot PollTelemetry() = 0;
};

// Factory: selects a backend from the DXGI adapter PCI VendorId (0x10DE -> Reflex,
// 0x1002 -> Anti-Lag 2, anything else -> inert None backend).
std::unique_ptr<ILowLatencyBackend> CreateLowLatencyBackendForVendor(uint32_t pciVendorId);

}  // namespace vrr::latency
