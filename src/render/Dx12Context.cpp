#include "vrr/render/Dx12Context.hpp"
#include "vrr/core/InputTimeline.hpp"

#include <limits>
#include <stdexcept>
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
        c.info.adapterLuid = desc.AdapterLuid;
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
    scd.BufferCount = bufferCount_;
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

    const HRESULT setHr = swapChain_->SetMaximumFrameLatency(policy_.maxLatency);
    const HRESULT getHr = SUCCEEDED(setHr) ? swapChain_->GetMaximumFrameLatency(&latencyReadback_) : setHr;
    if (SUCCEEDED(getHr)) frameLatencyWaitable_ = swapChain_->GetFrameLatencyWaitableObject();
    if (!core::CheckQueueReadback(policy_, setHr, getHr, latencyReadback_, frameLatencyWaitable_ != nullptr)) {
        if (outError) *outError = "DXGI latency setup failed (Set=" + HrToString(setHr) + ", Get=" +
            HrToString(getHr) + ", requested=" + std::to_string(policy_.maxLatency) +
            ", readback=" + std::to_string(latencyReadback_) + ", waitable=" +
            (frameLatencyWaitable_ ? "present)" : "missing)");
        return false;
    }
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

bool Dx12Context::Initialize(const Dx12InitOptions& options, const AdapterInfo& desktop,
                             const core::QueuePolicy& policy, std::string* outError) {
    if (factory_ || initialized_ || !options.hwnd || options.width == 0 || options.height == 0) {
        if (outError) *outError = "invalid window/size or context already in use";
        return false;
    }
    options_ = options;
    adapterInfo_ = desktop;
    std::string error;
    const bool ready = CreateChain(policy, desktop.adapterLuid, error);
    if (!ready && outError) *outError = std::move(error);
    return ready;
}

bool Dx12Context::CreateChain(const core::QueuePolicy& policy, LUID adapterLuid, std::string& error) {
    if (!options_.hwnd || !core::CanCreateChain(policy, factory_ != nullptr || initialized_)) {
        error = "queue policy is startup-only; invalid policy or existing chain";
        return false;
    }
    const auto& options = options_;
    auto* outError = &error;
    width_ = options.width;
    height_ = options.height;
    policy_ = policy;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_));
    if (FAILED(hr)) {
        error = "CreateDXGIFactory2 failed: " + HrToString(hr);
        return false;
    }
    auto matches = [adapterLuid](LUID candidate) {
        return core::SameAdapterLuid(adapterLuid.LowPart, adapterLuid.HighPart,
                                     candidate.LowPart, candidate.HighPart);
    };
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> ad;
        if (FAILED(factory_->EnumAdapters1(i, &ad))) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(ad->GetDesc1(&desc)) && matches(desc.AdapterLuid)) {
            adapter_ = std::move(ad);
            break;
        }
    }
    if (!adapter_) {
        error = "failed to re-acquire selected AdapterLuid";
        return false;
    }
    ComPtr<IDXGIOutput> boundOutput;
    DXGI_OUTPUT_DESC outputDesc{};
    if (!adapterInfo_.outputName.empty() &&
        (FAILED(adapter_->EnumOutputs(0, &boundOutput)) || FAILED(boundOutput->GetDesc(&outputDesc)) ||
         Utf8(outputDesc.DeviceName) != adapterInfo_.outputName)) {
        error = "output no longer matches adapter probe";
        return false;
    }

    if (options.enableDebugLayer) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))) && dbg) dbg->EnableDebugLayer();
    }

    hr = D3D12CreateDevice(adapter_.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        if (outError) *outError = "D3D12CreateDevice failed: " + HrToString(hr);
        return false;
    }

    if (!matches(device_->GetAdapterLuid())) {
        error = "D3D12 device LUID does not match adapter probe";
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
    hr = commandList_->Close();
    if (FAILED(hr)) {
        error = "initial command list Close failed: " + HrToString(hr);
        Shutdown();
        return false;
    }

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
    LARGE_INTEGER hz{};
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0) {
        error = "QueryPerformanceFrequency failed";
        Shutdown();
        return false;
    }
    qpcFreq_ = static_cast<uint64_t>(hz.QuadPart);
    trace_.Clear();
    ++chainEpoch_;
    SetTraceEpoch(QpcNow());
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
        // Destruction is best-effort; do not throw from Shutdown on a removed device.
        try { WaitForGpuIdle(); } catch (const std::exception&) {}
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
    latencyReadback_ = 0;
    rtvHeap_.Reset();
    swapChain_.Reset();
    fence_.Reset();
    commandQueue_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory_.Reset();
    initialized_ = false;
    frameBegun_ = false;
    inTransaction_ = false;
    poisoned_ = false;
    admissionFailure_ = nullptr;
    contentId_ = cachedContentId_ = repeatSkipped_ = waitableAdmissions_ = computeSubmissions_ = 0;
    std::fill(std::begin(fenceValues_), std::end(fenceValues_), 0);
    contentInFlight_.fill(false);
    nextFenceValue_ = 1;
}

int64_t Dx12Context::QpcNow() {
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    return tick.QuadPart;
}

void Dx12Context::Require(HRESULT hr, const char* operation) {
    if (SUCCEEDED(hr)) return;
    poisoned_ = true;
    throw std::runtime_error(std::string(operation) + ": " + HrToString(hr));
}

uint64_t Dx12Context::GetCompletedFence() const {
    const auto completed = fence_->GetCompletedValue();
    if (completed == UINT64_MAX) throw std::runtime_error("D3D12 fence reports device removal");
    return completed;
}

void Dx12Context::WaitForFence(uint64_t value) {
    if (GetCompletedFence() >= value) return;
    Require(fence_->SetEventOnCompletion(value, fenceEvent_), "SetEventOnCompletion");
    const DWORD res = WaitForSingleObject(fenceEvent_, 5000);
    if (res != WAIT_OBJECT_0) {
        admissionFailure_ = res == WAIT_TIMEOUT ? "slot_fence_timeout" : "slot_fence_failed";
        Require(res == WAIT_TIMEOUT ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_FAIL, admissionFailure_);
    }
    if (GetCompletedFence() < value) Require(E_FAIL, "incomplete allocator fence");
}

void Dx12Context::WaitForGpuIdle() {
    if (!commandQueue_ || !fence_) return;
    const uint64_t value = nextFenceValue_++;
    Require(commandQueue_->Signal(fence_.Get(), value), "idle Signal");
    WaitForFence(value);
}

ID3D12Resource* Dx12Context::GetCurrentBackBuffer() const {
    if (!swapChain_) return nullptr;
    const uint32_t idx = frameBegun_ ? frameIndex_ : swapChain_->GetCurrentBackBufferIndex();
    return backBuffers_[idx].Get();
}

D3D12_CPU_DESCRIPTOR_HANDLE Dx12Context::GetCurrentBackBufferRtv() const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    if (!swapChain_) return h;
    const uint32_t idx = frameBegun_ ? frameIndex_ : swapChain_->GetCurrentBackBufferIndex();
    h.ptr += static_cast<SIZE_T>(idx) * rtvDescriptorSize_;
    return h;
}

void Dx12Context::BeginComputeFrame() {
    if (!initialized_ || poisoned_ || inTransaction_ || frameBegun_)
        Require(E_UNEXPECTED, "BeginComputeFrame");
    frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
    WaitForFence(fenceValues_[frameIndex_]);
    ResetFrameCommands();
}

void Dx12Context::SubmitComputeFrame() {
    if (!frameBegun_ || inTransaction_) Require(E_UNEXPECTED, "SubmitComputeFrame");
    SubmitFrame(FrameOutput::ComputeOnly);
    ++computeSubmissions_;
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

void Dx12Context::ResetFrameCommands() {
    frameClearedBlack_ = false;
    Require(commandAllocators_[frameIndex_]->Reset(), "allocator Reset");
    Require(commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr), "command list Reset");
    frameBegun_ = true;
    frameListClosed_ = false;
}

void Dx12Context::SubmitCommands(core::FrameTrace* trace) {
    Require(commandList_->Close(), "command list Close");
    ID3D12CommandList* lists[] = {commandList_.Get()};
    if (trace) trace->submit = QpcNow();
    commandQueue_->ExecuteCommandLists(1, lists);
    frameListClosed_ = true;
}

void Dx12Context::SubmitFrame(FrameOutput output, core::FrameTrace* trace, const FrameWork* work) {
    if (!initialized_ || !frameBegun_ || frameListClosed_) return;
    const bool cacheFrame = policy_.repeats && tearingSupported_ && output == FrameOutput::Present &&
        syncMode_ == vrr::core::SyncMode::Fixed_VSyncOff_Tearing &&
        !frameClearedBlack_ && cachedBackBuffer_;
    if (cacheFrame) {
        if (trace && work && work->cacheTimestamp) work->cacheTimestamp(*trace, true);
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
        if (trace && work && work->cacheTimestamp) work->cacheTimestamp(*trace, false);
    } else if (output == FrameOutput::Present) {
        const auto barrier = d3dutil::Transition(GetCurrentBackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                 D3D12_RESOURCE_STATE_PRESENT);
        commandList_->ResourceBarrier(1, &barrier);
    }
    if (trace && work && work->finishRecording) work->finishRecording(*trace);
    SubmitCommands(trace);
    if (cacheFrame) hasCachedBackBuffer_ = true;
    if (output == FrameOutput::ComputeOnly) FinishFrame();
}

void Dx12Context::PrepareReadbackForPresent() {
    if (!frameBegun_ || !frameListClosed_) return;
    // The readback is done and the GPU is idle, so the frame's allocator can be reused.
    Require(commandAllocators_[frameIndex_]->Reset(), "readback allocator Reset");
    Require(commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr), "readback command list Reset");
    const auto barrier = d3dutil::Transition(GetCurrentBackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                             D3D12_RESOURCE_STATE_PRESENT);
    commandList_->ResourceBarrier(1, &barrier);
    SubmitCommands();
}

HRESULT Dx12Context::CallPresent(core::FrameTrace& trace) {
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
        // Zero sync interval, no tearing requested. Not Mailbox or native Fast Sync.
        syncInterval = 0;
        presentFlags = 0;
        break;
    }
    trace.presentId = ++presentCallCount_;
    trace.interval = syncInterval;
    trace.flags = presentFlags;
    trace.swapChainAddress = reinterpret_cast<uintptr_t>(swapChain_.Get());
    trace.pid = GetCurrentProcessId();
    trace.tid = GetCurrentThreadId();
    trace.presentIn = QpcNow();
    lastPresentHr_ = swapChain_->Present(syncInterval, presentFlags);
    trace.presentOut = QpcNow();
    trace.hr = lastPresentHr_;
    return lastPresentHr_;
}

void Dx12Context::RecordCachedCopy() {
    auto* backBuffer = GetCurrentBackBuffer();
    const auto toDest = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT,
                                             D3D12_RESOURCE_STATE_COPY_DEST);
    commandList_->ResourceBarrier(1, &toDest);
    commandList_->CopyResource(backBuffer, cachedBackBuffer_.Get());
    const auto toPresent = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                D3D12_RESOURCE_STATE_PRESENT);
    commandList_->ResourceBarrier(1, &toPresent);
}

bool Dx12Context::PresentCachedFrame() {
    const auto result = ExecutePresentTransaction(core::FrameKind::Repeat, {});
    return result.attempted && result.hr == S_OK;
}

namespace {
core::WaitResult WaitForAdmission(HANDLE handle, uint32_t timeout, bool alertable) {
    switch (WaitForSingleObjectEx(handle, timeout, alertable ? TRUE : FALSE)) {
    case WAIT_OBJECT_0: return core::WaitResult::Ready;
    case WAIT_IO_COMPLETION: return core::WaitResult::Interrupted;
    case WAIT_TIMEOUT: return core::WaitResult::Timeout;
    default: return core::WaitResult::Failed;
    }
}
} // namespace

FrameResult Dx12Context::ExecutePresentTransaction(core::FrameKind kind, const FrameWork& work) {
    using core::FrameKind;
    using core::WaitResult;
    const bool repeat = kind == FrameKind::Repeat;
    if (!initialized_ || poisoned_ || inTransaction_ || frameBegun_)
        Require(E_UNEXPECTED, "Present transaction unavailable");
    const auto skipRepeat = [&]() -> FrameResult { ++repeatSkipped_; return {}; };
    if (repeat && (!policy_.repeats || policy_.gate == core::Gate::NoExplicitWait || !tearingSupported_ ||
                   !hasCachedBackBuffer_ || syncMode_ != core::SyncMode::Fixed_VSyncOff_Tearing))
        return skipRepeat();

    FrameResult result;
    auto& t = result.trace;
    t.chainEpoch = chainEpoch_;
    t.epoch = epoch_;
    t.epochQpc = epochQpc_;
    t.kind = kind;
    t.markerId = work.markerId;
    t.wake = QpcNow();
    inTransaction_ = true;
    try {
        const auto selectSlot = [&] {
            frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
            t.backbufferIndex = frameIndex_;
        };
        if (repeat) {
            selectSlot();
            if (GetCompletedFence() < fenceValues_[frameIndex_]) {
                inTransaction_ = false;
                return skipRepeat();
            }
            t.fenceReady = QpcNow();
            const auto admitted = WaitForAdmission(frameLatencyWaitable_, 0, false);
            if (admitted == WaitResult::Timeout) {
                inTransaction_ = false;
                return skipRepeat();
            }
            if (admitted != WaitResult::Ready) {
                admissionFailure_ = "repeat_waitable_failed";
                Require(E_FAIL, admissionFailure_);
            }
            ++waitableAdmissions_;
            t.slotReady = QpcNow();
            t.waitedOnWaitable = true;
            t.waitableTicks = t.slotReady - t.fenceReady;
        } else {
            core::RunAdmissionOrder(policy_.gate, [&](bool waitable) {
                selectSlot();
                const auto fenceStart = QpcNow();
                WaitForFence(fenceValues_[frameIndex_]);
                t.fenceReady = QpcNow();
                t.fenceWaitTicks = t.fenceReady - fenceStart;
                if (waitable) {
                    const auto origin = QpcNow();
                    const auto nowMs = [&] {
                        return static_cast<uint64_t>(core::TickToNs(QpcNow() - origin, qpcFreq_) / 1'000'000);
                    };
                    const auto admitted = core::WaitWithinBudget(1000, nowMs,
                        [&](uint32_t remaining) { return WaitForAdmission(frameLatencyWaitable_, remaining, true); });
                    if (admitted != WaitResult::Ready) {
                        admissionFailure_ = admitted == WaitResult::Timeout ? "waitable_timeout" : "waitable_failed";
                        Require(admitted == WaitResult::Timeout ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_FAIL,
                                admissionFailure_);
                    }
                    ++waitableAdmissions_;
                }
                t.slotReady = QpcNow();
                t.waitedOnWaitable = waitable;
                if (waitable) t.waitableTicks = t.slotReady - t.fenceReady;
            }, [&] {
                if (work.simulate) work.simulate(t);
                t.submitStart = QpcNow();
                if (work.submitStart) work.submitStart();
            });
        }
        ResetFrameCommands();
        t.contentId = repeat ? cachedContentId_ : ++contentId_;
        if (repeat) {
            RecordCachedCopy();
            SubmitCommands(&t);
        } else {
            if (work.record) work.record(t);
            else ClearBackBufferBlack();
            const auto output = kind == FrameKind::Readback ? FrameOutput::Readback : FrameOutput::Present;
            SubmitFrame(output, &t, &work);
            if (hasCachedBackBuffer_ && output == FrameOutput::Present) cachedContentId_ = t.contentId;
            t.submitEnd = QpcNow();
            if (work.submitted) work.submitted();
            if (output == FrameOutput::Readback) {
                WaitForGpuIdle();
                if (work.readback) work.readback();
                PrepareReadbackForPresent();
            }
        }
        const auto completed = GetCompletedFence();
        for (size_t i = 0; i < contentInFlight_.size(); ++i)
            if (contentInFlight_[i] && fenceValues_[i] > completed) ++t.inflightContent;
        if (t.kind == FrameKind::Content) ++t.inflightContent;
        if (work.presentStart) work.presentStart();
        result.hr = CallPresent(t);
        result.attempted = true;
        if (work.presentEnd) work.presentEnd();
        // Even a failed Present must fence the work that has already been submitted.
        t.fence = FinishFrame(t.kind == FrameKind::Content);
        trace_.Push(t);
        if (repeat && result.hr == S_OK) ++keepAlivePresentCount_;
        if (FAILED(result.hr) || result.hr == DXGI_STATUS_OCCLUDED) poisoned_ = true;
        inTransaction_ = false;
        return result;
    } catch (...) {
        // If a callback failed after submission, still protect its allocator.
        if (frameBegun_ && frameListClosed_) {
            try { t.fence = FinishFrame(t.kind == FrameKind::Content); } catch (...) {}
        }
        // If a callback or Signal failed after the call, retain the DXGI evidence.
        if (result.attempted) trace_.Push(t);
        poisoned_ = true;
        inTransaction_ = false;
        throw;
    }
}

uint64_t Dx12Context::FinishFrame(bool content) {
    const uint64_t value = nextFenceValue_++;
    frameBegun_ = false;
    frameListClosed_ = false;
    Require(commandQueue_->Signal(fence_.Get(), value), "frame Signal");
    fenceValues_[frameIndex_] = value;
    contentInFlight_[frameIndex_] = content;
    return value;
}

void Dx12Context::PublishGpuTicks(const core::LoadTicket& ticket, const core::GpuStageTicks& stages) {
    auto* frame = trace_.Find(ticket.chainEpoch, ticket.presentId);
    if (!frame || ticket.contentId != frame->contentId || ticket.fence != frame->fence ||
        ticket.loadSerial != frame->loadSerial || ticket.generation != frame->loadGeneration) return;
    frame->gpuStages = stages;
    const auto& dispatch = stages[static_cast<uint32_t>(core::GpuStage::Dispatch)];
    frame->gpuBegin = dispatch.begin;
    frame->gpuEnd = dispatch.end;
}

} // namespace vrr::render
