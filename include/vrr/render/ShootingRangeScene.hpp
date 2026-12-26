#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "vrr/core/InputScore.hpp"
#include "vrr/core/TargetTracking.hpp"
#include "vrr/render/Dx12Context.hpp"

namespace vrr::render {

enum class LightingPreset { BrightNeutral, DarkStress };

struct SceneCameraInput {
    double yawDeg = 0.0;
    double pitchDeg = 0.0;
    double moveOffsetX = 0.0; // meters, clamped small
    double moveOffsetZ = 0.0; // meters
};

class ShootingRangeScene {
public:
    ShootingRangeScene();
    ~ShootingRangeScene();

    ShootingRangeScene(const ShootingRangeScene&) = delete;
    ShootingRangeScene& operator=(const ShootingRangeScene&) = delete;

    bool Initialize(Dx12Context& ctx, std::string* outError = nullptr);
    void Shutdown();

    uint32_t GetMsaaSampleCount() const { return msaaSampleCount_; }
    LightingPreset GetLightingPreset() const { return lightingPreset_; }
    void SetLightingPreset(LightingPreset p) { lightingPreset_ = p; }
    void SetProjection(double cs2FovDeg, core::AspectRatioPreset aspect) {
        cs2FovDeg_ = core::Clamp(cs2FovDeg, core::kCs2MinFovDeg, core::kCs2MaxFovDeg);
        aspectPreset_ = aspect;
    }
    double GetCs2FovDeg() const { return cs2FovDeg_; }
    core::AspectRatioPreset GetAspectRatioPreset() const { return aspectPreset_; }
    std::string GetLastError() const { return lastError_; }

    // Records the whole visible pass into ctx's current command list. The back buffer is
    // transitioned PRESENT -> RENDER_TARGET, rendered via 4x MSAA, resolved into the back
    // buffer, and left in RENDER_TARGET state for overlay composition and presentation.
    void Render(Dx12Context& ctx, const SceneCameraInput& cam, double timeSec);

private:
    struct Vertex {
        float pos[3];
        float normal[3];
        float uv[2];
        float mat;
        float anim[4];
    };
    struct MsaaResources;

    bool CreateRootSignatureAndPso(Dx12Context& ctx, std::string* outError);
    bool CreateMsaaTargets(Dx12Context& ctx, std::string* outError);
    bool CreateGeometry(Dx12Context& ctx, std::string* outError);

    void AddQuad(const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                 const float n[3], float mat, float animX = 0.0f, float animSpeed = 0.0f,
                 float animPhase = 0.0f);
    void AddBox(const float lo[3], const float hi[3], float mat, bool skipBack = true);
    void AddTargetQuad(float cx, float cy, float cz, float w, float h, float animX, float animSpeed,
                       float animPhase);
    void BuildCorridor();

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    D3D12_VERTEX_BUFFER_VIEW vbv_{};
    uint32_t vertexCount_ = 0;

    MsaaResources* msaa_ = nullptr;
    uint32_t msaaSampleCount_ = 4;
    LightingPreset lightingPreset_ = LightingPreset::BrightNeutral;
    double cs2FovDeg_ = core::kCs2DefaultFovDeg;
    core::AspectRatioPreset aspectPreset_ = core::AspectRatioPreset::Ratio16_9;
    std::vector<Vertex> vertices_;
    std::string lastError_;
    bool initialized_ = false;
};

} // namespace vrr::render
