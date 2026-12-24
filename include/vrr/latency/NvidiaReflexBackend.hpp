#pragma once

#include "vrr/latency/ILowLatencyBackend.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace vrr::latency {

class NvidiaReflexBackend final : public ILowLatencyBackend {
public:
    NvidiaReflexBackend();
    ~NvidiaReflexBackend() override;
    NvidiaReflexBackend(const NvidiaReflexBackend&) = delete;
    NvidiaReflexBackend& operator=(const NvidiaReflexBackend&) = delete;

    LowLatencyVendor GetVendor() const override { return LowLatencyVendor::NvidiaReflex; }
    const char* GetName() const override { return "NVIDIA Reflex"; }

    bool Initialize(ID3D12Device* device, std::string* outError = nullptr) override;
    void Shutdown() override;
    bool IsSupported() const override { return supported_; }

    bool SetMode(LowLatencyMode mode, uint32_t frameLimitUs = 0) override;
    LowLatencyMode GetMode() const override { return mode_; }

    void BeginFrameSleep(uint64_t frameId) override;
    // The app may sample input/trigger the flash before simulation. Reflex requires
    // SIMULATION_START first, so pre-simulation markers are emitted immediately after it.
    void MarkInputSample(uint64_t frameId) override;
    void MarkTriggerFlash(uint64_t frameId) override;
    void MarkSimulationStart(uint64_t frameId) override;
    void MarkSimulationEnd(uint64_t frameId) override;
    void MarkRenderSubmitStart(uint64_t frameId) override;
    void MarkRenderSubmitEnd(uint64_t frameId) override;
    void MarkEndOfFrameRendering(uint64_t frameId) override;
    void MarkPresentStart(uint64_t frameId) override;
    void MarkPresentEnd(uint64_t frameId) override;

    LatencyTelemetrySnapshot PollTelemetry() override;

    const FrameMarkerPairTracker& GetPairTracker() const { return tracker_; }
    uint64_t GetCalledSleepCount() const { return calledSleepCount_; }
    uint64_t GetFlashMarkerCount() const { return flashMarkerCount_; }
    const std::string& GetStatusMessage() const { return statusMessage_; }

private:
    struct PendingMarker {
        uint64_t frameId;
        LatencyMarkerType type;
    };
    struct LatencySample {
        uint64_t frameId;
        double milliseconds;
    };

    bool SendMarker(uint64_t frameId, LatencyMarkerType type);
    void RecordAndSendMarker(uint64_t frameId, LatencyMarkerType type);
    void QueueOrSendMarker(uint64_t frameId, LatencyMarkerType type);
    void RecordLatencySample(uint64_t frameId, double milliseconds);
    void SetDriverError(const char* operation, int status);

    ID3D12Device* device_ = nullptr;  // borrowed until Shutdown
    bool nvapiInitialized_ = false;
    bool supported_ = false;
    LowLatencyMode mode_ = LowLatencyMode::Off;
    uint32_t frameLimitUs_ = 0;

    uint64_t calledSleepCount_ = 0;
    uint64_t flashMarkerCount_ = 0;

    FrameMarkerPairTracker tracker_;
    uint64_t lastSimulationFrameId_ = 0;
    bool simulationOpen_ = false;
    std::vector<PendingMarker> pendingMarkers_;

    // Deduplicated driver frames, oldest first (simulation start -> GPU render end).
    std::array<LatencySample, 64> pcLatencySamples_{};
    std::size_t sampleCount_ = 0;
    const char* lastFailedOperation_ = nullptr;
    int lastDriverError_ = 0;
    std::string statusMessage_;
};

}  // namespace vrr::latency
