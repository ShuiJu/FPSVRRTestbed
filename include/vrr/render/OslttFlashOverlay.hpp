#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vrr/render/Dx12Context.hpp"

namespace vrr::render {

struct FlashOverlayConfig {
    bool enabled = true;
    int x = 0;
    int y = -1;            // -1 = vertically centered
    int width = 160;
    int height = 160;
    double cooldownMs = 200.0;
    double holdMs = 30.0;
    bool drawCrosshair = true;
    int crosshairSize = 8;
    int crosshairGap = 3;
    int crosshairThickness = 2;
    bool drawCameraGuide = false;
};

class OslttFlashOverlay {
public:
    OslttFlashOverlay();
    ~OslttFlashOverlay();

    OslttFlashOverlay(const OslttFlashOverlay&) = delete;
    OslttFlashOverlay& operator=(const OslttFlashOverlay&) = delete;

    bool Initialize(Dx12Context& ctx, std::string* outError = nullptr);
    void Shutdown();

    void Configure(const FlashOverlayConfig& cfg) { config_ = cfg; }
    const FlashOverlayConfig& GetConfig() const { return config_; }
    void SetCrosshairHighlight(bool highlighted) { crosshairHighlighted_ = highlighted; }
    bool IsCrosshairHighlighted() const { return crosshairHighlighted_; }
    void SetCameraGuideSuppressed(bool suppressed) { cameraGuideSuppressed_ = suppressed; }
    bool IsCameraGuideSuppressed() const { return cameraGuideSuppressed_; }

    // Attempts to trigger a 2-frame pure white flash. Returns true if accepted.
    bool Trigger(double nowMs);
    // Forces a flash regardless of cooldown (used by deterministic capture mode).
    void ForceFlashForCapture();

    // Call once at the start of each frame to advance the flash countdown.
    void BeginFrame(double nowMs);

    bool IsFlashWhite() const { return flashFramesRemaining_ > 0 || currentNowMs_ < flashUntilMs_; }
    int GetFlashFramesRemaining() const { return flashFramesRemaining_; }
    bool WasTriggeredThisFrame() const { return wasTriggeredThisFrame_; }
    int GetFlashWhiteDrawCount() const { return whiteFrameCount_; }

    // Draws the overlay quads into ctx's current command list on the resolved back buffer.
    // The back buffer must be in RENDER_TARGET state (from ShootingRangeScene::Render).
    enum class DrawMode { CrosshairOnly, FlashOnTrigger, IdlePatch };
    void Render(Dx12Context& ctx, DrawMode mode);

private:
    struct QuadConstants {
        float rect[4];  // x0,y0,x1,y1 in NDC
        float color[4];
    };
    void DrawQuad(Dx12Context& ctx, float x0px, float y0px, float x1px, float y1px, const float rgba[4]);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12Resource> cbuffer_;
    FlashOverlayConfig config_{};
    bool crosshairHighlighted_ = false;
    bool cameraGuideSuppressed_ = false;
    int flashFramesRemaining_ = 0;
    double currentNowMs_ = 0.0;
    double flashUntilMs_ = -1e9;
    bool wasTriggeredThisFrame_ = false;
    double lastTriggerMs_ = -1e9;
    int whiteFrameCount_ = 0;
    bool initialized_ = false;
};

} // namespace vrr::render
