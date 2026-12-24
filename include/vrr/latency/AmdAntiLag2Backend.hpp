#pragma once

#include "vrr/latency/ILowLatencyBackend.hpp"

#include <functional>
#include <string>

namespace vrr::latency {

// Injectable function table for AMD Anti-Lag 2. The default constructor binds the real
// header-only AMD::AntiLag2DX12 entry points; tests can inject mocks to validate call order,
// disabled-state arguments, maxFps conversion, failure fallback and idempotent Shutdown().
struct AntiLag2ApiOps {
    std::function<long(void** ctx, ID3D12Device* dev)> initialize;
    std::function<long(void* ctx, bool enabled, uint32_t maxFps)> update;
    std::function<long(void* ctx)> markEndOfFrame;
    std::function<long(void* ctx)> deInitialize;  // unsigned SDK refcount carried in the existing long slot
};

class AmdAntiLag2Backend final : public ILowLatencyBackend {
public:
    AmdAntiLag2Backend();
    explicit AmdAntiLag2Backend(AntiLag2ApiOps ops);
    ~AmdAntiLag2Backend() override;
    AmdAntiLag2Backend(const AmdAntiLag2Backend&) = delete;
    AmdAntiLag2Backend& operator=(const AmdAntiLag2Backend&) = delete;

    LowLatencyVendor GetVendor() const override { return LowLatencyVendor::AmdAntiLag2; }
    const char* GetName() const override { return "AMD Anti-Lag 2"; }

    bool Initialize(ID3D12Device* device, std::string* outError = nullptr) override;
    void Shutdown() override;
    bool IsSupported() const override { return supported_; }

    bool SetMode(LowLatencyMode mode, uint32_t frameLimitUs = 0) override;
    LowLatencyMode GetMode() const override { return mode_; }

    void BeginFrameSleep(uint64_t frameId) override;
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
    uint32_t ComputeMaxFps() const;

    void* context_ = nullptr;  // owned by the API binding until Shutdown
    AntiLag2ApiOps ops_;
    bool supported_ = false;
    LowLatencyMode mode_ = LowLatencyMode::Off;
    uint32_t frameLimitUs_ = 0;
    uint64_t calledSleepCount_ = 0;
    uint64_t flashMarkerCount_ = 0;
    FrameMarkerPairTracker tracker_;
    std::string statusMessage_;
};

}  // namespace vrr::latency
