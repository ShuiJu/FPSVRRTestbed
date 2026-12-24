#pragma once

#include <cstdint>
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

namespace vrr::render {

struct AdapterInfo {
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    std::string description;
    uint64_t dedicatedVideoMemoryMb = 0;
    std::string outputName;          // e.g. "\\\\.\\DISPLAY1"
    int desktopLeft = 0;
    int desktopTop = 0;
    int desktopWidth = 1920;
    int desktopHeight = 1080;
    double refreshHz = 60.0;
};

struct Dx12InitOptions {
    HWND hwnd = nullptr;
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t bufferCount = 3;
    uint32_t maxFrameLatency = 1;
    bool enableDebugLayer = false;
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

    bool Initialize(const Dx12InitOptions& options, std::string* outError = nullptr);
    void Shutdown();

    void BeginFrame();
    void EndFrameAndPresent();

    // Closes and submits the current frame's command list without presenting yet (used by
    // --capture-screenshots so the back buffer can be read back before Present).
    void SubmitFrameForCapture();
    // Presents a frame previously submitted via SubmitFrameForCapture().
    void PresentSubmittedFrame();
    // After FrameReadbackExporter, transitions the captured back buffer RENDER_TARGET ->
    // PRESENT and presents the previously submitted frame. Requires GPU idle.
    void PresentAfterCapture();

    void WaitForGpuIdle();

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

    void SetSyncMode(vrr::core::SyncMode mode) { syncMode_ = mode; }
    vrr::core::SyncMode GetSyncMode() const { return syncMode_; }
    uint64_t GetPresentCallCount() const { return presentCallCount_; }
    HRESULT GetLastPresentHr() const { return lastPresentHr_; }

    ID3D12Resource* GetMotionVectorBuffer() const { return motionVectorBuffer_.Get(); }
    ID3D12Resource* GetResolvedDepthBuffer() const { return resolvedDepthBuffer_.Get(); }

private:
    bool CreateSwapChain(const Dx12InitOptions& options, std::string* outError);
    bool CreateBackBufferViews(std::string* outError);
    void ReleaseSyncObjects();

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

    // Reserved for future Reflex 2 Frame Warp extension (created but not written yet).
    Microsoft::WRL::ComPtr<ID3D12Resource> motionVectorBuffer_;
    Microsoft::WRL::ComPtr<ID3D12Resource> resolvedDepthBuffer_;

    uint64_t presentCallCount_ = 0;
    HRESULT lastPresentHr_ = S_OK;
    bool frameBegun_ = false;
    bool frameListClosed_ = false;
    bool backBufferIsPresent_ = true;
    bool initialized_ = false;
};

} // namespace vrr::render
