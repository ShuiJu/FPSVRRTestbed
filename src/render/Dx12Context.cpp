#include "vrr/render/Dx12Context.hpp"
#include "vrr/render/D3D12Helpers.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {

std::string Utf8(const wchar_t* text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();
    return result;
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool IsVirtualAdapterName(const std::string& desc) {
    const std::string d = Lower(desc);
    static const char* kSkip[] = {"gameviewer", "sudomaker", "virtual", "parsec", "idd", "microsoft basic"};
    for (const char* k : kSkip) {
        if (d.find(k) != std::string::npos) return true;
    }
    return false;
}

bool IsRealVendor(uint32_t vid) {
    return vid == 0x10DE || vid == 0x1002 || vid == 0x8086;
}

std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

} // namespace

Dx12Context::Dx12Context() = default;

Dx12Context::~Dx12Context() {
    Shutdown();
}

bool Dx12Context::QueryBestPhysicalAdapter(AdapterInfo& outInfo, std::string& outError) {
    outInfo = AdapterInfo{};
    outError.clear();

    ComPtr<IDXGIFactory6> factory6;
    ComPtr<IDXGIFactory1> factory1;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory6));
    if (SUCCEEDED(hr)) {
        hr = factory6.As(&factory1);
    }
    if (FAILED(hr) || !factory1) {
        outError = "CreateDXGIFactory2 failed: " + HrToString(hr);
        return false;
    }

    struct Candidate {
        ComPtr<IDXGIAdapter1> adapter;
        AdapterInfo info;
        int score = 0;
    };
    std::vector<Candidate> candidates;

    auto consider = [&](IDXGIAdapter1* ad) {
        if (!ad) return;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(ad->GetDesc1(&desc))) return;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) return;
        auto description = Utf8(desc.Description);
        if (IsVirtualAdapterName(description)) return;

        Candidate c;
        c.adapter = ad;
        c.info.vendorId = desc.VendorId;
        c.info.deviceId = desc.DeviceId;
        c.info.description = std::move(description);
        c.info.dedicatedVideoMemoryMb = static_cast<uint64_t>(desc.DedicatedVideoMemory) / (1024ull * 1024ull);
        c.score = IsRealVendor(desc.VendorId) ? 50 : 10;

        ComPtr<IDXGIOutput> output;
        if (SUCCEEDED(ad->EnumOutputs(0, &output)) && output) {
            c.score += 100;
            DXGI_OUTPUT_DESC odesc{};
            if (SUCCEEDED(output->GetDesc(&odesc))) {
                c.info.outputName = Utf8(odesc.DeviceName);
                c.info.desktopLeft = odesc.DesktopCoordinates.left;
                c.info.desktopTop = odesc.DesktopCoordinates.top;
                c.info.desktopWidth = odesc.DesktopCoordinates.right - odesc.DesktopCoordinates.left;
                c.info.desktopHeight = odesc.DesktopCoordinates.bottom - odesc.DesktopCoordinates.top;

                DEVMODEW dm{};
                dm.dmSize = sizeof(dm);
                if (EnumDisplaySettingsExW(odesc.DeviceName, ENUM_CURRENT_SETTINGS, &dm, 0)) {
                    if (dm.dmDisplayFrequency > 1) c.info.refreshHz = static_cast<double>(dm.dmDisplayFrequency);
                }
            }
        }
        candidates.push_back(std::move(c));
    };

    if (factory6) {
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> ad;
            if (FAILED(factory6->EnumAdapterByGpuPreference(
                    i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad))))
                break;
            consider(ad.Get());
        }
    }
    if (candidates.empty()) {
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> ad;
            if (factory1->EnumAdapters1(i, &ad) == DXGI_ERROR_NOT_FOUND) break;
            consider(ad.Get());
        }
    }
    if (candidates.empty()) {
        outError = "no physical adapter found";
        return false;
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    outInfo = candidates.front().info;
    return true;
}

bool Dx12Context::CreateSwapChain(const Dx12InitOptions& options, std::string* outError) {
    // Enable optional tearing support query.
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory_.As(&factory5)) && factory5) {
        BOOL allow = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow)))) {
            tearingSupported_ = allow != FALSE;
        }
    }

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = options.width;
    scd.Height = options.height;
    scd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.Stereo = FALSE;
    scd.SampleDesc.Count = 1;
    scd.SampleDesc.Quality = 0;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = options.bufferCount;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    scd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (tearingSupported_) scd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForHwnd(commandQueue_.Get(), options.hwnd, &scd, nullptr, nullptr, &sc1);
    if (FAILED(hr)) {
        if (outError) *outError = "CreateSwapChainForHwnd failed: " + HrToString(hr);
        return false;
    }
    HRESULT hr3 = sc1.As(&swapChain_);
    if (FAILED(hr3)) {
        // Fallback: keep IDXGISwapChain1 not possible since member is SC3; fail explicitly.
        if (outError) *outError = "Query IDXGISwapChain3 failed: " + HrToString(hr3);
        return false;
    }

    factory_->MakeWindowAssociation(options.hwnd, DXGI_MWA_NO_ALT_ENTER);

    swapChain_->SetMaximumFrameLatency(options.maxFrameLatency);
    frameLatencyWaitable_ = swapChain_->GetFrameLatencyWaitableObject();
    (void)DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    return true;
}

bool Dx12Context::CreateBackBufferViews(std::string* outError) {
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = bufferCount_;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    HRESULT hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateDescriptorHeap(RTV) failed: " + HrToString(hr);
        return false;
    }
    rtvDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < bufferCount_; ++i) {
        hr = swapChain_->GetBuffer(i, IID_PPV_ARGS(&backBuffers_[i]));
        if (FAILED(hr)) {
            if (outError) *outError = "GetBuffer failed: " + HrToString(hr);
            return false;
        }
        device_->CreateRenderTargetView(backBuffers_[i].Get(), nullptr, rtvHandle);
        rtvHandle.ptr += rtvDescriptorSize_;
    }
    return true;
}

bool Dx12Context::Initialize(const Dx12InitOptions& options, std::string* outError) {
    Shutdown();
    if (!options.hwnd || options.width == 0 || options.height == 0) {
        if (outError) *outError = "invalid window handle or size";
        return false;
    }
    if (options.bufferCount < 2 || options.bufferCount > 3) {
        if (outError) *outError = "bufferCount must be 2 or 3";
        return false;
    }
    width_ = options.width;
    height_ = options.height;
    bufferCount_ = options.bufferCount;

    std::string err;
    if (!QueryBestPhysicalAdapter(adapterInfo_, err)) {
        if (outError) *outError = err;
        return false;
    }

    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateDXGIFactory2 failed: " + HrToString(hr);
        return false;
    }
    ComPtr<IDXGIFactory6> f6;
    ComPtr<IDXGIAdapter1> chosen;
    if (SUCCEEDED(factory_.As(&f6)) && f6) {
        for (UINT i = 0;; ++i) {
            ComPtr<IDXGIAdapter1> ad;
            if (FAILED(f6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad))))
                break;
            DXGI_ADAPTER_DESC1 d{};
            if (FAILED(ad->GetDesc1(&d))) continue;
            if (d.VendorId == adapterInfo_.vendorId && d.DeviceId == adapterInfo_.deviceId) {
                chosen = ad;
                break;
            }
        }
    }
    if (!chosen) {
        if (outError) *outError = "failed to re-acquire selected adapter";
        return false;
    }
    adapter_ = chosen;

    if (options.enableDebugLayer) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))) && dbg) dbg->EnableDebugLayer();
    }

    hr = D3D12CreateDevice(adapter_.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        if (outError) *outError = "D3D12CreateDevice failed: " + HrToString(hr);
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    qd.NodeMask = 0;
    hr = device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&commandQueue_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateCommandQueue failed: " + HrToString(hr);
        return false;
    }

    if (!CreateSwapChain(options, outError)) {
        Shutdown();
        return false;
    }
    if (!CreateBackBufferViews(outError)) {
        Shutdown();
        return false;
    }

    for (uint32_t i = 0; i < bufferCount_; ++i) {
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&commandAllocators_[i]));
        if (FAILED(hr)) {
            if (outError) *outError = "CreateCommandAllocator failed: " + HrToString(hr);
            Shutdown();
            return false;
        }
        fenceValues_[i] = 0;
    }

    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, commandAllocators_[0].Get(), nullptr,
                                    IID_PPV_ARGS(&commandList_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateCommandList failed: " + HrToString(hr);
        Shutdown();
        return false;
    }
    commandList_->Close();

    // Fence + event.
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateFence failed: " + HrToString(hr);
        Shutdown();
        return false;
    }
    nextFenceValue_ = 1;
    fenceEvent_ = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    if (!fenceEvent_) {
        if (outError) *outError = "CreateEventExW failed";
        Shutdown();
        return false;
    }

    // Match the swap-chain resource exactly so CopyResource can be used in both directions.
    D3D12_HEAP_PROPERTIES cacheHeap{};
    cacheHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC cacheDesc{};
    cacheDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    cacheDesc.Width = width_;
    cacheDesc.Height = height_;
    cacheDesc.DepthOrArraySize = 1;
    cacheDesc.MipLevels = 1;
    cacheDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    cacheDesc.SampleDesc.Count = 1;
    cacheDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    cacheDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
    hr = device_->CreateCommittedResource(&cacheHeap, D3D12_HEAP_FLAG_NONE, &cacheDesc,
                                           D3D12_RESOURCE_STATE_COPY_SOURCE, nullptr,
                                           IID_PPV_ARGS(&cachedBackBuffer_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateCommittedResource(cached frame) failed: " + HrToString(hr);
        Shutdown();
        return false;
    }
    hasCachedBackBuffer_ = false;

    // Reserved Frame Warp resources (created but not yet written).
    auto createTex = [&](DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags, ComPtr<ID3D12Resource>& out) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = width_;
        rd.Height = height_;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = fmt;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags = flags;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = fmt;
        const D3D12_CLEAR_VALUE* cvPtr = nullptr;
        if (flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) {
            cvPtr = &cv;
        }
        return device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                cvPtr, IID_PPV_ARGS(&out));
    };
    createTex(DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, motionVectorBuffer_);
    createTex(DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, resolvedDepthBuffer_);

    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
    presentCallCount_ = 0;
    lastPresentHr_ = S_OK;
    frameBegun_ = false;
    frameListClosed_ = false;
    initialized_ = true;
    return true;
}

void Dx12Context::ReleaseSyncObjects() {
    if (frameLatencyWaitable_) {
        CloseHandle(frameLatencyWaitable_);
        frameLatencyWaitable_ = nullptr;
    }
    if (fenceEvent_) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }
}

void Dx12Context::Shutdown() {
    if (initialized_ || device_) {
        WaitForGpuIdle();
    }
    ReleaseSyncObjects();
    for (auto& bb : backBuffers_) bb.Reset();
    for (auto& ca : commandAllocators_) ca.Reset();
    commandList_.Reset();
    motionVectorBuffer_.Reset();
    resolvedDepthBuffer_.Reset();
    cachedBackBuffer_.Reset();
    hasCachedBackBuffer_ = false;
    frameClearedBlack_ = false;
    keepAlivePresentCount_ = 0;
    rtvHeap_.Reset();
    swapChain_.Reset();
    fence_.Reset();
    commandQueue_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory_.Reset();
    initialized_ = false;
    frameBegun_ = false;
}

void Dx12Context::WaitForGpuIdle() {
    if (!commandQueue_ || !fence_) return;
    const uint64_t value = nextFenceValue_++;
    if (FAILED(commandQueue_->Signal(fence_.Get(), value))) return;
    if (fence_->GetCompletedValue() < value) {
        if (fenceEvent_ && SUCCEEDED(fence_->SetEventOnCompletion(value, fenceEvent_))) {
            WaitForSingleObject(fenceEvent_, INFINITE);
        } else {
            while (fence_->GetCompletedValue() < value) {
                SwitchToThread();
            }
        }
    }
}

ID3D12Resource* Dx12Context::GetCurrentBackBuffer() const {
    if (!swapChain_) return nullptr;
    uint32_t idx = swapChain_->GetCurrentBackBufferIndex();
    return backBuffers_[idx].Get();
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12Context::GetCurrentBackBufferRtv() const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    if (!swapChain_) return h;
    uint32_t idx = swapChain_->GetCurrentBackBufferIndex();
    h.ptr += static_cast<SIZE_T>(idx) * rtvDescriptorSize_;
    return h;
}

void Dx12Context::BeginFrame() {
    BeginFrameCommands(true);
}

void Dx12Context::BeginComputeFrame() {
    BeginFrameCommands(false);
}

void Dx12Context::ClearBackBufferBlack() {
    frameClearedBlack_ = true;
    hasCachedBackBuffer_ = false;
    constexpr float black[] = {0.0f, 0.0f, 0.0f, 1.0f};
    const auto barrier = d3dutil::Transition(GetCurrentBackBuffer(), D3D12_RESOURCE_STATE_PRESENT,
                                             D3D12_RESOURCE_STATE_RENDER_TARGET);
    commandList_->ResourceBarrier(1, &barrier);
    commandList_->ClearRenderTargetView(GetCurrentBackBufferRtv(), black, 0, nullptr);
}

void Dx12Context::BeginFrameCommands(bool waitForSwapChain) {
    if (!initialized_ || frameBegun_) return;
    frameClearedBlack_ = false;
    // frameIndex_ keeps in sync with swapchain back buffer index.
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
    // Wait if the allocator for this frame slot is still in flight.
    if (fenceValues_[frameIndex_] != 0 && fence_->GetCompletedValue() < fenceValues_[frameIndex_]) {
        if (fenceEvent_ && SUCCEEDED(fence_->SetEventOnCompletion(fenceValues_[frameIndex_], fenceEvent_))) {
            WaitForSingleObject(fenceEvent_, INFINITE);
        }
    }
    // Wait for swapchain frame latency object to avoid DXGI queueing growth.
    if (waitForSwapChain && frameLatencyWaitable_) {
        WaitForSingleObjectEx(frameLatencyWaitable_, 1000, TRUE);
    }
    commandAllocators_[frameIndex_]->Reset();
    commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr);
    frameBegun_ = true;
    frameListClosed_ = false;
}

void Dx12Context::SubmitFrame(FrameOutput output) {
    if (!initialized_ || !frameBegun_ || frameListClosed_) return;
    const bool cacheFrame = output == FrameOutput::Present &&
        syncMode_ == vrr::core::SyncMode::Fixed_VSyncOff_Tearing &&
        !frameClearedBlack_ && cachedBackBuffer_;
    if (cacheFrame) {
        auto* backBuffer = GetCurrentBackBuffer();
        const D3D12_RESOURCE_BARRIER toCopy[] = {
            d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                D3D12_RESOURCE_STATE_COPY_SOURCE),
            d3dutil::Transition(cachedBackBuffer_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                D3D12_RESOURCE_STATE_COPY_DEST),
        };
        commandList_->ResourceBarrier(2, toCopy);
        commandList_->CopyResource(cachedBackBuffer_.Get(), backBuffer);
        const D3D12_RESOURCE_BARRIER afterCopy[] = {
            d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE,
                                D3D12_RESOURCE_STATE_PRESENT),
            d3dutil::Transition(cachedBackBuffer_.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                D3D12_RESOURCE_STATE_COPY_SOURCE),
        };
        commandList_->ResourceBarrier(2, afterCopy);
    } else if (output == FrameOutput::Present) {
        const auto barrier = d3dutil::Transition(GetCurrentBackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                 D3D12_RESOURCE_STATE_PRESENT);
        commandList_->ResourceBarrier(1, &barrier);
    }
    const HRESULT hr = commandList_->Close();
    if (SUCCEEDED(hr)) {
        ID3D12CommandList* lists[] = {commandList_.Get()};
        commandQueue_->ExecuteCommandLists(1, lists);
        if (cacheFrame) hasCachedBackBuffer_ = true;
    }
    frameListClosed_ = true;
    if (output == FrameOutput::ComputeOnly) FinishFrame();
}

void Dx12Context::PrepareReadbackForPresent() {
    if (!frameBegun_ || !frameListClosed_) return;
    // The readback is done and the GPU is idle, so the frame's allocator can be reused.
    commandAllocators_[frameIndex_]->Reset();
    commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr);
    const auto barrier = d3dutil::Transition(GetCurrentBackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                             D3D12_RESOURCE_STATE_PRESENT);
    commandList_->ResourceBarrier(1, &barrier);
    if (SUCCEEDED(commandList_->Close())) {
        ID3D12CommandList* lists[] = {commandList_.Get()};
        commandQueue_->ExecuteCommandLists(1, lists);
    }
}

void Dx12Context::PresentSubmittedFrame() {
    if (!frameBegun_ || !frameListClosed_) return;
    UINT presentFlags = 0;
    UINT syncInterval = 1;
    switch (syncMode_) {
    case vrr::core::SyncMode::VRR_VSyncOn:
        syncInterval = 1;
        presentFlags = 0;
        break;
    case vrr::core::SyncMode::Fixed_VSyncOff_Tearing:
        syncInterval = 0;
        presentFlags = tearingSupported_ ? DXGI_PRESENT_ALLOW_TEARING : 0;
        break;
    case vrr::core::SyncMode::Fixed_VSyncOn:
        syncInterval = 1;
        presentFlags = 0;
        break;
    case vrr::core::SyncMode::Fixed_FastSync_Sim:
        // Queue the newest complete frame without explicitly allowing tearing. The driver
        // still owns the hardware Fast Sync policy.
        syncInterval = 0;
        presentFlags = 0;
        break;
    }
    lastPresentHr_ = swapChain_->Present(syncInterval, presentFlags);
    ++presentCallCount_;
    FinishFrame();
}

bool Dx12Context::PresentCachedFrame() {
    if (!initialized_ || frameBegun_ || !hasCachedBackBuffer_ || !cachedBackBuffer_ ||
        syncMode_ != vrr::core::SyncMode::Fixed_VSyncOff_Tearing) return false;
    BeginFrameCommands(true);
    if (!frameBegun_) return false;

    auto* backBuffer = GetCurrentBackBuffer();
    const auto toDest = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT,
                                             D3D12_RESOURCE_STATE_COPY_DEST);
    commandList_->ResourceBarrier(1, &toDest);
    commandList_->CopyResource(backBuffer, cachedBackBuffer_.Get());
    const auto toPresent = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                D3D12_RESOURCE_STATE_PRESENT);
    commandList_->ResourceBarrier(1, &toPresent);
    const HRESULT closeHr = commandList_->Close();
    frameListClosed_ = true;
    if (FAILED(closeHr)) {
        FinishFrame();
        return false;
    }
    ID3D12CommandList* lists[] = {commandList_.Get()};
    commandQueue_->ExecuteCommandLists(1, lists);
    lastPresentHr_ = swapChain_->Present(0, tearingSupported_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
    ++presentCallCount_;
    ++keepAlivePresentCount_;
    FinishFrame();
    return SUCCEEDED(lastPresentHr_);
}

void Dx12Context::FinishFrame() {
    const uint64_t value = nextFenceValue_++;
    commandQueue_->Signal(fence_.Get(), value);
    fenceValues_[frameIndex_] = value;
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
    frameBegun_ = false;
    frameListClosed_ = false;
}

} // namespace vrr::render
