#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "vrr/render/Dx12Context.hpp"

namespace vrr::render {

struct GpuLoadCalibrationReport {
    bool calibrated = false;
    bool converged = false;
    double interceptMs = 0.0;
    double slopeMsPerIter = 0.0;
    double trimScale = 1.0;
    uint32_t iterationsAt4Ms = 0;
    double measuredAt4Ms = 0.0;
    double slopeRSquared = 0.0;
    std::string notes;
};

class SyntheticGpuLoad {
public:
    SyntheticGpuLoad();
    ~SyntheticGpuLoad();

    SyntheticGpuLoad(const SyntheticGpuLoad&) = delete;
    SyntheticGpuLoad& operator=(const SyntheticGpuLoad&) = delete;

    bool Initialize(Dx12Context& ctx, std::string* outError = nullptr);
    void Shutdown();

    // Fits the dispatch cost in isolation, then trims against GPU timestamps from the real frame pipeline.
    bool Calibrate(Dx12Context& ctx, double targetMs, const std::function<double()>& measureFrameMs,
                   std::string* outError = nullptr);

    void SetTargetGpuMs(double ms);
    double GetTargetGpuMs() const { return targetMs_; }
    uint32_t GetIterationsForTarget(double ms) const;
    uint32_t GetCurrentIterations() const { return currentIterations_; }

    // Turns the load on/off for the next calls (a disabled load records an empty dispatch).
    void SetEnabled(bool on) { enabled_ = on; }
    bool IsEnabled() const { return enabled_; }

    void SetFixedIterations(uint32_t n);
    static constexpr uint32_t DispatchGroups = 1024, ThreadsPerGroup = 256;
    static constexpr auto ShaderId = "SyntheticLoadCS.hlsl:CSMain/cs_5_0";
    uint64_t GetMissingLoadSlots() const { return ring_.Missing(); }
    uint64_t GetTimestampFrequency() const { return timestampFreq_; }
    core::GpuClockSample SampleClock(Dx12Context& ctx) const;

    void StampStage(Dx12Context& ctx, core::FrameTrace& frame, const core::LoadTicket& ticket,
                    core::GpuStage stage, bool begin);
    void ResolveStages(Dx12Context& ctx, const core::FrameTrace& frame, const core::LoadTicket& ticket);
    void RecordLoadPass(Dx12Context& ctx, core::FrameTrace& frame, const core::LoadTicket& ticket);
    core::LoadTicket ReserveLoadSlot(uint64_t loadSerial) { return ring_.ReserveLoadSlot(loadSerial); }
    void CommitLoad(const core::LoadTicket& ticket, const core::FrameTrace& frame);
    // Only read completed fences. No wait and no read of an in-flight slot.
    double CollectCompleted(Dx12Context& ctx, uint64_t measurePresent = 0);

    const GpuLoadCalibrationReport& GetCalibrationReport() const { return report_; }

private:
    bool CreateResources(Dx12Context& ctx, std::string* outError);
    bool CreatePipeline(Dx12Context& ctx, std::string* outError);
    uint32_t MeasureSinglePass(Dx12Context& ctx, uint32_t iterations, uint32_t slot);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12Resource> outputBuffer_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> queryHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> queryReadback_;

    UINT64 timestampFreq_ = 0;
    double interceptMs_ = 0.0;
    double slopeMsPerIter_ = 0.0;
    double trimScale_ = 1.0;
    double targetMs_ = 0.0;
    uint32_t currentIterations_ = 0;
    bool enabled_ = false;
    bool initialized_ = false;
    bool fixedIterations_ = false;
    core::LoadTraceRing ring_;
    GpuLoadCalibrationReport report_;
};

} // namespace vrr::render
