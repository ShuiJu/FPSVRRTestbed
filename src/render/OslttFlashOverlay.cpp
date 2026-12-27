#include "vrr/render/OslttFlashOverlay.hpp"
#include "vrr/core/CameraGuide.hpp"
#include "vrr/render/D3D12Helpers.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "OverlayQuadPS.h"
#include "OverlayQuadVS.h"

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {
std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}
} // namespace

OslttFlashOverlay::OslttFlashOverlay() = default;
OslttFlashOverlay::~OslttFlashOverlay() { Shutdown(); }

bool OslttFlashOverlay::Initialize(Dx12Context& ctx, std::string* outError) {
    Shutdown();
    ID3D12Device* device = ctx.GetDevice();

    D3D12_ROOT_PARAMETER param{};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants.ShaderRegister = 0;
    param.Constants.RegisterSpace = 0;
    param.Constants.Num32BitValues = 8;
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 1;
    rsd.pParameters = &param;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> serialized, errors;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors);
    if (FAILED(hr)) {
        if (outError) *outError = "SerializeRootSignature(overlay) failed: " + HrToString(hr);
        return false;
    }
    hr = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
                                     IID_PPV_ARGS(&rootSignature_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateRootSignature(overlay) failed: " + HrToString(hr);
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = rootSignature_.Get();
    pso.VS = {g_OverlayQuadVS, sizeof(g_OverlayQuadVS)};
    pso.PS = {g_OverlayQuadPS, sizeof(g_OverlayQuadPS)};
    pso.BlendState = d3dutil::BlendDesc();
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState = d3dutil::RasterizerDesc();
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.DepthStencilState = d3dutil::DepthStencilDesc();
    pso.DepthStencilState.DepthEnable = FALSE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    pso.InputLayout = {nullptr, 0};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
    pso.SampleDesc.Count = 1;
    pso.SampleDesc.Quality = 0;

    hr = device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateGraphicsPipelineState(overlay) failed: " + HrToString(hr);
        return false;
    }
    initialized_ = true;
    return true;
}

void OslttFlashOverlay::Shutdown() {
    cbuffer_.Reset();
    pso_.Reset();
    rootSignature_.Reset();
    initialized_ = false;
}

bool OslttFlashOverlay::Trigger(double nowMs) {
    if (!config_.enabled) return false;
    if (nowMs - lastTriggerMs_ < config_.cooldownMs) return false;
    currentNowMs_ = nowMs;
    lastTriggerMs_ = nowMs;
    flashFramesRemaining_ = 2;
    flashUntilMs_ = nowMs + std::max(0.0, config_.holdMs);
    wasTriggeredThisFrame_ = true;
    return true;
}

void OslttFlashOverlay::ForceFlashForCapture() {
    flashFramesRemaining_ = 2;
    flashUntilMs_ = -1e9;
    wasTriggeredThisFrame_ = true;
    lastTriggerMs_ = 0.0;
}

void OslttFlashOverlay::BeginFrame(double nowMs) {
    currentNowMs_ = nowMs;
    wasTriggeredThisFrame_ = false;
    if (flashFramesRemaining_ > 0) {
        --flashFramesRemaining_;
    }
}

void OslttFlashOverlay::DrawQuad(Dx12Context& ctx, float x0px, float y0px, float x1px, float y1px, const float rgba[4]) {
    ID3D12GraphicsCommandList* cmd = ctx.GetCommandList();
    const float w = static_cast<float>(ctx.GetWidth());
    const float h = static_cast<float>(ctx.GetHeight());
    QuadConstants qc{};
    qc.rect[0] = (x0px / w) * 2.0f - 1.0f;
    qc.rect[2] = (x1px / w) * 2.0f - 1.0f;
    qc.rect[1] = 1.0f - (y0px / h) * 2.0f;
    qc.rect[3] = 1.0f - (y1px / h) * 2.0f;
    qc.color[0] = rgba[0];
    qc.color[1] = rgba[1];
    qc.color[2] = rgba[2];
    qc.color[3] = rgba[3];
    cmd->SetGraphicsRoot32BitConstants(0, 8, &qc, 0);
    cmd->DrawInstanced(6, 1, 0, 0);
}

void OslttFlashOverlay::Render(Dx12Context& ctx, DrawMode mode) {
    const bool crosshairOnly = mode == DrawMode::CrosshairOnly;
    const bool drawGuide = config_.drawCameraGuide && !cameraGuideSuppressed_;
    const bool white = !crosshairOnly && config_.enabled && IsFlashWhite();
    const bool drawFlash = !crosshairOnly && config_.enabled && (white || mode == DrawMode::IdlePatch);
    const bool drawCrosshair = crosshairOnly || (config_.enabled && config_.drawCrosshair);
    if (!initialized_ || (!drawFlash && !drawCrosshair && !drawGuide)) return;
    ID3D12GraphicsCommandList* cmd = ctx.GetCommandList();
    const uint32_t w = ctx.GetWidth();
    const uint32_t h = ctx.GetHeight();

    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    D3D12_RECT sc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ctx.GetCurrentBackBufferRtv();
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->SetGraphicsRootSignature(rootSignature_.Get());
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (drawGuide) {
        const auto& adapter = ctx.GetAdapterInfo();
        std::array<core::GuideQuad, core::kCameraGuideQuadCount> quads{};
        const auto count = core::BuildCameraGuideQuads(static_cast<double>(w), static_cast<double>(h),
                                                       adapter.displayLandscape, adapter.displayPixelAspect, quads);
        for (std::size_t i = 0; i < count; ++i) {
            DrawQuad(ctx, quads[i].x0, quads[i].y0, quads[i].x1, quads[i].y1, quads[i].color);
        }
    }

    if (drawFlash) {
        const int fy = config_.y < 0 ? static_cast<int>((h - static_cast<uint32_t>(config_.height)) / 2) : config_.y;
        const float level = white ? 1.0f : 0.0f;
        const float color[] = {level, level, level, 1.0f};
        if (white) ++whiteFrameCount_;
        DrawQuad(ctx, static_cast<float>(config_.x), static_cast<float>(fy),
                 static_cast<float>(config_.x + config_.width), static_cast<float>(fy + config_.height), color);
    }

    if (drawCrosshair) {
        const float cx = static_cast<float>(w) * 0.5f;
        const float cy = static_cast<float>(h) * 0.5f;
        const float th = static_cast<float>(config_.crosshairThickness);
        const float gap = static_cast<float>(config_.crosshairGap);
        const float sz = static_cast<float>(config_.crosshairSize);
        const float dark[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        const float green[4] = {0.0f, 1.0f, 96.0f / 255.0f, 1.0f};
        const float gold[4] = {1.0f, 0.84f, 0.12f, 1.0f};
        const auto& bright = crosshairHighlighted_ ? gold : green;

        // Dark 1 px outline then colored core.
        const float o = 1.0f;
        DrawQuad(ctx, cx - sz - o, cy - th * 0.5f - o, cx - gap + o, cy + th * 0.5f + o, dark);
        DrawQuad(ctx, cx + gap - o, cy - th * 0.5f - o, cx + sz + o, cy + th * 0.5f + o, dark);
        DrawQuad(ctx, cx - th * 0.5f - o, cy - sz - o, cx + th * 0.5f + o, cy - gap + o, dark);
        DrawQuad(ctx, cx - th * 0.5f - o, cy + gap - o, cx + th * 0.5f + o, cy + sz + o, dark);

        DrawQuad(ctx, cx - sz, cy - th * 0.5f, cx - gap, cy + th * 0.5f, bright);
        DrawQuad(ctx, cx + gap, cy - th * 0.5f, cx + sz, cy + th * 0.5f, bright);
        DrawQuad(ctx, cx - th * 0.5f, cy - sz, cx + th * 0.5f, cy - gap, bright);
        DrawQuad(ctx, cx - th * 0.5f, cy + gap, cx + th * 0.5f, cy + sz, bright);
    }
}

} // namespace vrr::render
