#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "vrr/core/Types.hpp"
#include "vrr/core/QueuePolicy.hpp"
#include "vrr/core/FrameTrace.hpp"
#include "vrr/core/FramePacer.hpp"

namespace vrr::render {

struct AdapterInfo {
    LUID adapterLuid{};
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    std::string description;
    uint64_t dedicatedVideoMemoryMb = 0;
    std::string outputName;          // e.g. "\\\\.\\DISPLAY1"
    int desktopLeft = 0;
    int desktopTop = 0;
    int desktopWidth = 1920;
    int desktopHeight = 1080;
    int nativeWidth = 1920;
    int nativeHeight = 1080;
    double displayPixelAspect = 1.0;
    bool displayLandscape = true;
    double refreshHz = 60.0;
};

struct Dx12InitOptions {
    HWND hwnd = nullptr;
    uint32_t width = 1920;
    uint32_t height = 1080;
    bool enableDebugLayer = false;
};

enum class FrameOutput { Present, Readback, ComputeOnly };
struct FrameWork {
    uint64_t markerId = 0;
    std::function<void(core::FrameTrace&)> simulate;
    std::function<void()> submitStart;
    std::function<void(core::FrameTrace&)> record;
    std::function<void(core::FrameTrace&, bool begin)> cacheTimestamp;
    std::function<void(core::FrameTrace&)> finishRecording;
    std::function<void()> submitted;
    std::function<void()> readback;
    std::function<void()> presentStart;
    std::function<void()> presentEnd;
};
struct FrameResult {
    bool attempted = false;
    HRESULT hr = S_OK;
    core::FrameTrace trace;
};

class Dx12Context {
public:
    Dx12Context();
    ~Dx12Context();

    Dx12Context(const Dx12Context&) = delete;
    Dx12Context& operator=(const Dx12Context&) = delete;

    // Enumerates physical adapters (skipping virtual display adapters) and picks the best
    // one with a connected physical output. Does not require a window.
    static bool QueryBestPhysicalAdapter(AdapterInfo& outInfo, std::string& outError);

    bool Initialize(const Dx12InitOptions& options, const AdapterInfo& desktop,
                    const core::QueuePolicy& policy, std::string* outError = nullptr);
    bool CreateChain(const core::QueuePolicy& policy, LUID adapterLuid, std::string& error);
    void Shutdown();

    FrameResult ExecutePresentTransaction(core::FrameKind kind, const FrameWork& work);
    static constexpr core::TimeNs kRepeatTargetGapMarginNs = 50'000;
    core::TimeNs GetRepeatTargetGapTicks(core::KeepAlive mode) const;
    void PaceRepeats(core::FramePacer& pacer, double intervalMs, core::KeepAlive mode);
    core::RepeatResult TryPresentCached(core::TimeNs deadline);
    const auto& GetRepeatOutcomes() const { return repeatOutcomes_; }
    const core::PresentTally& GetPresentTally(core::FrameKind kind) const {
        return presentTallies_[static_cast<size_t>(kind)];
    }
    uint64_t GetRepeatWaitAttempts() const { return repeatWaitAttempts_; }
    void BeginComputeFrame();
    void SubmitComputeFrame();
    void ClearBackBufferBlack();
    void ClearBackBufferGray(double encoded);
    void WaitForGpuIdle();

    static int64_t QpcNow();
    uint64_t GetQpcFrequency() const { return qpcFreq_; }
    void SetTraceEpoch(int64_t origin) { epochQpc_ = origin; ++epoch_; }
    const core::QueuePolicy& GetQueuePolicy() const { return policy_; }
    uint32_t GetMaximumLatencyReadback() const { return latencyReadback_; }
    uint64_t GetCompletedFence() const;
    uint64_t GetChainEpoch() const { return chainEpoch_; }
    bool HasFailed() const { return poisoned_; }
    const char* GetAdmissionFailure() const { return admissionFailure_; }
    uint64_t GetRepeatSkipped() const { return repeatSkipped_; }
    uint64_t GetWaitableAdmissions() const { return waitableAdmissions_; }
    uint64_t GetComputeSubmissions() const { return computeSubmissions_; }
    const core::PresentTraceRing& GetPresentTrace() const { return trace_; }
    void PublishGpuTicks(const core::LoadTicket& ticket, const core::GpuStageTicks& stages);

    ID3D12Device* GetDevice() const { return device_.Get(); }
    ID3D12CommandQueue* GetCommandQueue() const { return commandQueue_.Get(); }
    ID3D12GraphicsCommandList* GetCommandList() const { return commandList_.Get(); }
    ID3D12Resource* GetCurrentBackBuffer() const;
    D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentBackBufferRtv() const;
    ID3D12DescriptorHeap* GetRtvHeap() const { return rtvHeap_.Get(); }
    uint32_t GetRtvDescriptorSize() const { return rtvDescriptorSize_; }

    uint32_t GetWidth() const { return width_; }
    uint32_t GetHeight() const { return height_; }
    uint32_t GetBufferCount() const { return bufferCount_; }
    const AdapterInfo& GetAdapterInfo() const { return adapterInfo_; }
    bool IsTearingSupported() const { return tearingSupported_; }

    void SetSyncMode(vrr::core::SyncMode mode) {
        if (syncMode_ != mode) {
            hasCachedBackBuffer_ = false;
            lastContentPresent_ = lastContentCut_ = 0;
            repeatGuard_.Reset();
        }
        syncMode_ = mode;
    }
    vrr::core::SyncMode GetSyncMode() const { return syncMode_; }
    uint64_t GetPresentCallCount() const { return presentCallCount_; }
    HRESULT GetLastPresentHr() const { return lastPresentHr_; }

    bool HasCachedBackBuffer() const { return hasCachedBackBuffer_; }
    uint64_t GetKeepAlivePresentCount() const { return GetPresentTally(core::FrameKind::Repeat).successes; }

private:
    bool CreateSwapChain(const Dx12InitOptions& options, std::string* outError);
    bool CreateBackBufferViews(std::string* outError);
    void ReleaseSyncObjects();
    void ResetFrameCommands();
    void SubmitFrame(FrameOutput output, core::FrameTrace* trace = nullptr, const FrameWork* work = nullptr);
    void PrepareReadbackForPresent();
    void RecordCachedCopy();
    void SubmitCommands(core::FrameTrace* trace = nullptr);
    HRESULT CallPresent(core::FrameTrace& trace);
    uint64_t FinishFrame(bool content = false);
    void WaitForFence(uint64_t value);
    void Require(HRESULT hr, const char* operation);

    Dx12InitOptions options_{};
    core::QueuePolicy policy_{};
    core::PresentTraceRing trace_;
    uint32_t latencyReadback_ = 0;
    uint64_t qpcFreq_ = 0, chainEpoch_ = 0, epoch_ = 0, contentId_ = 0, cachedContentId_ = 0;
    int64_t epochQpc_ = 0;
    uint64_t repeatSkipped_ = 0, waitableAdmissions_ = 0, computeSubmissions_ = 0;
    bool poisoned_ = false, inTransaction_ = false;
    const char* admissionFailure_ = nullptr;
    std::array<bool, 3> contentInFlight_{};

    AdapterInfo adapterInfo_{};
    vrr::core::SyncMode syncMode_ = vrr::core::SyncMode::VRR_VSyncOn;
    bool tearingSupported_ = false;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t bufferCount_ = 3;
    uint32_t rtvDescriptorSize_ = 0;
    uint32_t frameIndex_ = 0;

    Microsoft::WRL::ComPtr<IDXGIFactory4> factory_;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> commandQueue_;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> backBuffers_[3];
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocators_[3];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList_;

    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    uint64_t fenceValues_[3] = {0, 0, 0};
    uint64_t nextFenceValue_ = 1;
    HANDLE fenceEvent_ = nullptr;
    HANDLE frameLatencyWaitable_ = nullptr;

    Microsoft::WRL::ComPtr<ID3D12Resource> cachedBackBuffer_;
    bool hasCachedBackBuffer_ = false;
    bool frameClearedBlack_ = false;
    uint64_t cachedChainEpoch_ = 0, repeatWaitAttempts_ = 0;
    int64_t lastContentPresent_ = 0, lastContentCut_ = 0;
    core::RepeatGuard repeatGuard_;
    // Timing proposal only, scoped to the synchronous pacer callback. No wait token is stored.
    std::optional<core::RepeatWindow> pendingRepeat_;
    std::array<uint64_t, static_cast<size_t>(core::RepeatResult::Count)> repeatOutcomes_{};
    std::array<core::PresentTally, static_cast<size_t>(core::FrameKind::Readback) + 1> presentTallies_{};
    void CountRepeat(core::RepeatResult result, uint64_t n = 1);

    uint64_t presentCallCount_ = 0;
    HRESULT lastPresentHr_ = S_OK;
    bool frameBegun_ = false;
    bool frameListClosed_ = false;
    bool initialized_ = false;
};

} // namespace vrr::render
