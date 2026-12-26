#pragma once

#include "vrr/core/Trajectory.hpp"

#include <cstdint>
#include <functional>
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
    double eyeY = core::kCameraEyeY;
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
    void SetTargetFaction(core::TargetFaction faction) { targetFaction_ = faction; }
    core::TargetFaction GetTargetFaction() const { return targetFaction_; }
    bool HasLoadedAgentAssets() const;
    void SetProjection(double cs2FovDeg, core::AspectRatioPreset aspect) {
        cs2FovDeg_ = core::Clamp(cs2FovDeg, core::kCs2MinFovDeg, core::kCs2MaxFovDeg);
        aspectPreset_ = aspect;
    }
    double GetCs2FovDeg() const { return cs2FovDeg_; }
    core::AspectRatioPreset GetAspectRatioPreset() const { return aspectPreset_; }
    double GetMeshHeadCenterY() const;
    std::string GetLastError() const { return lastError_; }

    // Records the whole visible pass into ctx's current command list. The back buffer is
    // transitioned PRESENT -> RENDER_TARGET, rendered via 4x MSAA, resolved into the back
    // buffer, and left in RENDER_TARGET state for overlay composition and presentation.
    void Render(Dx12Context& ctx, const SceneCameraInput& cam, double timeSec, const core::SceneSample& sample,
                const std::function<void()>& beforeResolve = {});

private:
    struct Vertex {
        float pos[3];
        float normal[3];
        float uv[2];
        float mat;
    };
    static_assert(sizeof(Vertex) == 36);
    static_assert(offsetof(Vertex, pos) == 0 && offsetof(Vertex, normal) == 12 &&
                  offsetof(Vertex, uv) == 24 && offsetof(Vertex, mat) == 32);
    struct MsaaResources;
    struct AgentMesh {
        Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer;
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
        D3D12_VERTEX_BUFFER_VIEW vbv{};
        D3D12_INDEX_BUFFER_VIEW ibv{};
        uint32_t indexCount = 0;
        float headCenterY = 0.0f;
        bool textured = false;
        bool assetLoaded = false;
    };

    bool CreateRootSignatureAndPso(Dx12Context& ctx, std::string* outError);
    bool CreateMsaaTargets(Dx12Context& ctx, std::string* outError);
    bool CreateGeometry(Dx12Context& ctx, std::string* outError);
    bool CreateAgents(Dx12Context& ctx, std::string* outError);

    void AddQuad(const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                 const float n[3], float mat);
    void AddBox(const float lo[3], const float hi[3], float mat, bool skipBack = true);
    static void AddAgentVertex(Vertex& vertex, const float pos[3], const float normal[3], const float uv[2], float mat);
    void BuildCorridor();

    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_;
    D3D12_VERTEX_BUFFER_VIEW vbv_{};
    uint32_t vertexCount_ = 0;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap_;
    AgentMesh agents_[core::kTargetFactionCount];

    MsaaResources* msaa_ = nullptr;
    uint32_t msaaSampleCount_ = 4;
    LightingPreset lightingPreset_ = LightingPreset::BrightNeutral;
    core::TargetFaction targetFaction_ = core::TargetFaction::CT;
    double cs2FovDeg_ = core::kCs2DefaultFovDeg;
    core::AspectRatioPreset aspectPreset_ = core::AspectRatioPreset::Ratio16_9;
    std::vector<Vertex> vertices_;
    std::string lastError_;
    bool initialized_ = false;
};

} // namespace vrr::render
