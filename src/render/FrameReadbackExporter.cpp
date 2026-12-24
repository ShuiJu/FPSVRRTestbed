#include "vrr/render/FrameReadbackExporter.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {

std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

UINT AlignUp(UINT v, UINT a) { return (v + a - 1) & ~(a - 1); }

class CoInitGuard {
public:
    CoInitGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized_ = (hr == S_OK || hr == S_FALSE);
        // RPC_E_CHANGED_MODE => already initialized by another thread model; treat as okay.
    }
    ~CoInitGuard() {
        if (initialized_) CoUninitialize();
    }
    CoInitGuard(const CoInitGuard&) = delete;
    CoInitGuard& operator=(const CoInitGuard&) = delete;
    bool Ok() const { return true; }

private:
    bool initialized_ = false;
};

} // namespace

bool FrameReadbackExporter::ExportBackBufferToPng(Dx12Context& ctx, const std::string& outputPath,
                                                  std::string* outError) {
    ID3D12Device* device = ctx.GetDevice();
    ID3D12Resource* backBuffer = ctx.GetCurrentBackBuffer();
    if (!device || !backBuffer) {
        if (outError) *outError = "no device or back buffer";
        return false;
    }
    const uint32_t w = ctx.GetWidth();
    const uint32_t h = ctx.GetHeight();
    const uint32_t rowPitch = AlignUp(w * 4u, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const uint64_t totalBytes = static_cast<uint64_t>(rowPitch) * h;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = totalBytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) {
        if (outError) *outError = "Create readback failed: " + HrToString(hr);
        return false;
    }

    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cl;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateCommandAllocator(copy) failed: " + HrToString(hr);
        return false;
    }
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cl));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateCommandList(copy) failed: " + HrToString(hr);
        return false;
    }

    // NOTE: The caller has submitted the frame command list with the scene and overlay, and we
    // rely on the back buffer already being in RENDER_TARGET state. This copy list transitions
    // RENDER_TARGET -> COPY_SOURCE, copies, and restores RENDER_TARGET.
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = backBuffer;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cl->ResourceBarrier(1, &b);

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = backBuffer;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = readback.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    dst.PlacedFootprint.Footprint.Width = w;
    dst.PlacedFootprint.Footprint.Height = h;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = rowPitch;
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cl->ResourceBarrier(1, &b);
    hr = cl->Close();
    if (FAILED(hr)) {
        if (outError) *outError = "Close copy list failed: " + HrToString(hr);
        return false;
    }
    ID3D12CommandList* lists[] = {cl.Get()};
    ctx.GetCommandQueue()->ExecuteCommandLists(1, lists);
    ctx.WaitForGpuIdle();

    // Map readback, strip pitch padding, convert RGBA -> BGRA.
    void* mapped = nullptr;
    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) {
        if (outError) *outError = "Map readback failed: " + HrToString(hr);
        return false;
    }
    std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4u);
    const uint8_t* srcBase = static_cast<const uint8_t*>(mapped);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srcRow = srcBase + static_cast<size_t>(y) * rowPitch;
        uint8_t* dstRow = bgra.data() + static_cast<size_t>(y) * w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            dstRow[x * 4 + 0] = srcRow[x * 4 + 2]; // B
            dstRow[x * 4 + 1] = srcRow[x * 4 + 1]; // G
            dstRow[x * 4 + 2] = srcRow[x * 4 + 0]; // R
            dstRow[x * 4 + 3] = srcRow[x * 4 + 3]; // A
        }
    }
    readback->Unmap(0, nullptr);

    // Write PNG with WIC.
    CoInitGuard co;
    (void)co.Ok();
    ComPtr<IWICImagingFactory> factory;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        if (outError) *outError = "CoCreateInstance(WIC) failed: " + HrToString(hr);
        return false;
    }

    const std::filesystem::path outP(std::u8string(outputPath.begin(), outputPath.end()));
    if (outP.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(outP.parent_path(), ec);
    }
    const std::wstring wpath = outP.wstring();
    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) {
        if (outError) *outError = "WIC stream init failed: " + HrToString(hr);
        return false;
    }
    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props.Get());
    if (SUCCEEDED(hr)) hr = frame->SetSize(w, h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);
    if (SUCCEEDED(hr)) hr = frame->WritePixels(h, w * 4u, static_cast<UINT>(bgra.size()), bgra.data());
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        if (outError) *outError = "WIC PNG encode failed: " + HrToString(hr);
        return false;
    }
    return true;
}

} // namespace vrr::render
