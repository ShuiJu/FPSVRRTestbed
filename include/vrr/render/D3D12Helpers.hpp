#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>

#include <cstdint>

// Minimal helpers replacing the optional d3dx12.h (not shipped in the Windows SDK).
namespace vrr::render::d3dutil {

inline D3D12_BLEND_DESC BlendDesc() {
    D3D12_BLEND_DESC d{};
    d.AlphaToCoverageEnable = FALSE;
    d.IndependentBlendEnable = FALSE;
    d.RenderTarget[0].BlendEnable = FALSE;
    d.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    d.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    d.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    d.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    d.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    d.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    d.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    return d;
}

inline D3D12_RASTERIZER_DESC RasterizerDesc() {
    D3D12_RASTERIZER_DESC d{};
    d.FillMode = D3D12_FILL_MODE_SOLID;
    d.CullMode = D3D12_CULL_MODE_BACK;
    d.FrontCounterClockwise = FALSE;
    d.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    d.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    d.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    d.DepthClipEnable = TRUE;
    d.MultisampleEnable = FALSE;
    d.AntialiasedLineEnable = FALSE;
    d.ForcedSampleCount = 0;
    d.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    return d;
}

inline D3D12_DEPTH_STENCIL_DESC DepthStencilDesc() {
    D3D12_DEPTH_STENCIL_DESC d{};
    d.DepthEnable = TRUE;
    d.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    d.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    d.StencilEnable = FALSE;
    d.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
    d.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
    return d;
}

inline D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* res, D3D12_RESOURCE_STATES before,
                                        D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return b;
}

} // namespace vrr::render::d3dutil
