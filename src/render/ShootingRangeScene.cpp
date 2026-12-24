#include "vrr/render/ShootingRangeScene.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "RangeScenePS.h"
#include "vrr/render/D3D12Helpers.hpp"
#include "RangeSceneVS.h"

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

struct Mat4 {
    float m[16]; // row-major
};

Mat4 Identity() {
    Mat4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += static_cast<double>(a.m[i * 4 + k]) * b.m[k * 4 + j];
            r.m[i * 4 + j] = static_cast<float>(s);
        }
    }
    return r;
}

Mat4 BuildViewProj(double yawDeg, double pitchDeg, double moveX, double moveZ, double aspect) {
    const double yaw = yawDeg * kPi / 180.0;
    const double pitch = pitchDeg * kPi / 180.0;
    const double cy = std::cos(yaw), sy = std::sin(yaw);
    const double cp = std::cos(pitch), sp = std::sin(pitch);

    // Left-handed look-at with +Z forward.
    double fx = cp * sy, fy = sp, fz = cp * cy;
    // right = normalize(cross(up=(0,1,0), f))
    double rx = fz, ry = 0.0, rz = -fx;
    double rl = std::sqrt(rx * rx + rz * rz);
    if (rl < 1e-6) {
        rx = 1.0;
        rz = 0.0;
        rl = 1.0;
    }
    rx /= rl;
    rz /= rl;
    // up = cross(f, right)
    double ux = fy * rz - fz * ry;
    double uy = fz * rx - fx * rz;
    double uz = fx * ry - fy * rx;

    const double ex = moveX;
    const double ey = 1.65;
    const double ez = moveZ;

    Mat4 v = Identity();
    v.m[0] = static_cast<float>(rx);
    v.m[1] = static_cast<float>(ry);
    v.m[2] = static_cast<float>(rz);
    v.m[3] = 0.0f;
    v.m[4] = static_cast<float>(ux);
    v.m[5] = static_cast<float>(uy);
    v.m[6] = static_cast<float>(uz);
    v.m[7] = 0.0f;
    v.m[8] = static_cast<float>(fx);
    v.m[9] = static_cast<float>(fy);
    v.m[10] = static_cast<float>(fz);
    v.m[11] = 0.0f;
    v.m[12] = static_cast<float>(-(ex * rx + ey * ry + ez * rz));
    v.m[13] = static_cast<float>(-(ex * ux + ey * uy + ez * uz));
    v.m[14] = static_cast<float>(-(ex * fx + ey * fy + ez * fz));
    v.m[15] = 1.0f;

    const double hfov = 106.260205 * kPi / 180.0;
    const double t = std::tan(hfov * 0.5);
    const double zn = 0.05;
    const double zf = 200.0;
    Mat4 p{};
    p.m[0] = static_cast<float>(1.0 / (aspect * t));
    p.m[5] = static_cast<float>(1.0 / t);
    p.m[10] = static_cast<float>(zf / (zf - zn));
    p.m[11] = 1.0f;
    p.m[14] = static_cast<float>(-zn * zf / (zf - zn));
    p.m[15] = 0.0f;

    return Multiply(v, p);
}

} // namespace

struct ShootingRangeScene::MsaaResources {
    ComPtr<ID3D12Resource> color;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    uint32_t sampleCount = 1;
    uint32_t width = 0;
    uint32_t height = 0;
};

ShootingRangeScene::ShootingRangeScene() = default;

ShootingRangeScene::~ShootingRangeScene() {
    Shutdown();
}

bool ShootingRangeScene::CreateRootSignatureAndPso(Dx12Context& ctx, std::string* outError) {
    ID3D12Device* device = ctx.GetDevice();

    D3D12_ROOT_PARAMETER param{};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants.ShaderRegister = 0;
    param.Constants.RegisterSpace = 0;
    param.Constants.Num32BitValues = 32; // mat4 (16) + 4 * float4 (16)
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 1;
    rsd.pParameters = &param;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> serialized, errors;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors);
    if (FAILED(hr)) {
        if (outError) *outError = "SerializeRootSignature failed: " + HrToString(hr);
        return false;
    }
    hr = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
                                     IID_PPV_ARGS(&rootSignature_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateRootSignature failed: " + HrToString(hr);
        return false;
    }

    D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, pos), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"MATERIAL", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(Vertex, mat), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"ANIM", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, anim), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = rootSignature_.Get();
    pso.VS = {g_RangeSceneVS, sizeof(g_RangeSceneVS)};
    pso.PS = {g_RangeScenePS, sizeof(g_RangeScenePS)};
    pso.BlendState = d3dutil::BlendDesc();
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState = d3dutil::RasterizerDesc();
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.DepthStencilState = d3dutil::DepthStencilDesc();
    pso.InputLayout = {layout, _countof(layout)};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleDesc.Count = msaaSampleCount_;
    pso.SampleDesc.Quality = 0;

    hr = device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateGraphicsPipelineState failed: " + HrToString(hr);
        return false;
    }
    return true;
}

bool ShootingRangeScene::CreateMsaaTargets(Dx12Context& ctx, std::string* outError) {
    ID3D12Device* device = ctx.GetDevice();
    const uint32_t w = ctx.GetWidth();
    const uint32_t h = ctx.GetHeight();

    uint32_t samples = 4;
    for (uint32_t tryCount : {4u, 2u, 1u}) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{};
        q.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        q.SampleCount = tryCount;
        q.Flags = D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE;
        if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q))) &&
            q.NumQualityLevels > 0) {
            samples = tryCount;
            break;
        }
    }
    msaaSampleCount_ = samples;

    msaa_ = new MsaaResources();
    msaa_->sampleCount = samples;
    msaa_->width = w;
    msaa_->height = h;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC cdesc{};
    cdesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    cdesc.Width = w;
    cdesc.Height = h;
    cdesc.DepthOrArraySize = 1;
    cdesc.MipLevels = 1;
    cdesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    cdesc.SampleDesc.Count = samples;
    cdesc.SampleDesc.Quality = 0;
    cdesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    cdesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE ccv{};
    ccv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const float clearColor[4] = {0.5f * 0.60f, 0.5f * 0.60f, 0.5f * 0.60f, 1.0f};
    std::memcpy(ccv.Color, clearColor, sizeof(clearColor));
    HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cdesc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                 &ccv, IID_PPV_ARGS(&msaa_->color));
    if (FAILED(hr)) {
        if (outError) *outError = "Create MSAA color failed: " + HrToString(hr);
        return false;
    }

    D3D12_RESOURCE_DESC ddesc = cdesc;
    ddesc.Format = DXGI_FORMAT_D32_FLOAT;
    ddesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = DXGI_FORMAT_D32_FLOAT;
    dcv.DepthStencil.Depth = 1.0f;
    dcv.DepthStencil.Stencil = 0;
    hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ddesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dcv,
                                         IID_PPV_ARGS(&msaa_->depth));
    if (FAILED(hr)) {
        if (outError) *outError = "Create MSAA depth failed: " + HrToString(hr);
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvHd{};
    rtvHd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHd.NumDescriptors = 1;
    hr = device->CreateDescriptorHeap(&rtvHd, IID_PPV_ARGS(&msaa_->rtvHeap));
    if (FAILED(hr)) {
        if (outError) *outError = "Create MSAA RTV heap failed: " + HrToString(hr);
        return false;
    }
    D3D12_RENDER_TARGET_VIEW_DESC rtvd{};
    rtvd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rtvd.ViewDimension = samples > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(msaa_->color.Get(), &rtvd,
                                   msaa_->rtvHeap->GetCPUDescriptorHandleForHeapStart());

    D3D12_DESCRIPTOR_HEAP_DESC dsvHd{};
    dsvHd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHd.NumDescriptors = 1;
    hr = device->CreateDescriptorHeap(&dsvHd, IID_PPV_ARGS(&msaa_->dsvHeap));
    if (FAILED(hr)) {
        if (outError) *outError = "Create MSAA DSV heap failed: " + HrToString(hr);
        return false;
    }
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(msaa_->depth.Get(), &dsvd, msaa_->dsvHeap->GetCPUDescriptorHandleForHeapStart());
    return true;
}

void ShootingRangeScene::AddQuad(const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                                 const float n[3], float mat, float animX, float animSpeed, float animPhase) {
    auto make = [&](const float p[3], float u, float v) {
        Vertex vx{};
        vx.pos[0] = p[0];
        vx.pos[1] = p[1];
        vx.pos[2] = p[2];
        vx.normal[0] = n[0];
        vx.normal[1] = n[1];
        vx.normal[2] = n[2];
        vx.uv[0] = u;
        vx.uv[1] = v;
        vx.mat = mat;
        vx.anim[0] = animX;
        vx.anim[1] = animSpeed;
        vx.anim[2] = animPhase;
        vx.anim[3] = 0.0f;
        return vx;
    };
    // p0 = bottom-left, p1 = bottom-right, p2 = top-right, p3 = top-left
    vertices_.push_back(make(p0, 0.0f, 0.0f));
    vertices_.push_back(make(p1, 1.0f, 0.0f));
    vertices_.push_back(make(p2, 1.0f, 1.0f));
    vertices_.push_back(make(p0, 0.0f, 0.0f));
    vertices_.push_back(make(p2, 1.0f, 1.0f));
    vertices_.push_back(make(p3, 0.0f, 1.0f));
}

void ShootingRangeScene::AddBox(const float lo[3], const float hi[3], float mat, bool skipBack) {
    const float x0 = lo[0], y0 = lo[1], z0 = lo[2];
    const float x1 = hi[0], y1 = hi[1], z1 = hi[2];
    // Front (-Z) face; p0..p3 in world.
    if (!skipBack) {
        const float nBack[3] = {0, 0, 1};
        const float a0[3] = {x1, y0, z1}, a1[3] = {x0, y0, z1}, a2[3] = {x0, y1, z1}, a3[3] = {x1, y1, z1};
        AddQuad(a0, a1, a2, a3, nBack, mat);
    }
    const float nFront[3] = {0, 0, -1};
    const float f0[3] = {x0, y0, z0}, f1[3] = {x1, y0, z0}, f2[3] = {x1, y1, z0}, f3[3] = {x0, y1, z0};
    AddQuad(f0, f1, f2, f3, nFront, mat);

    const float nLeft[3] = {-1, 0, 0};
    const float l0[3] = {x0, y0, z1}, l1[3] = {x0, y0, z0}, l2[3] = {x0, y1, z0}, l3[3] = {x0, y1, z1};
    AddQuad(l0, l1, l2, l3, nLeft, mat);

    const float nRight[3] = {1, 0, 0};
    const float r0[3] = {x1, y0, z0}, r1[3] = {x1, y0, z1}, r2[3] = {x1, y1, z1}, r3[3] = {x1, y1, z0};
    AddQuad(r0, r1, r2, r3, nRight, mat);

    const float nTop[3] = {0, 1, 0};
    const float t0[3] = {x0, y1, z1}, t1[3] = {x1, y1, z1}, t2[3] = {x1, y1, z0}, t3[3] = {x0, y1, z0};
    AddQuad(t0, t1, t2, t3, nTop, mat);

    const float nBottom[3] = {0, -1, 0};
    const float b0[3] = {x0, y0, z0}, b1[3] = {x1, y0, z0}, b2[3] = {x1, y0, z1}, b3[3] = {x0, y0, z1};
    AddQuad(b0, b1, b2, b3, nBottom, mat);
}

void ShootingRangeScene::AddTargetQuad(float cx, float cy, float cz, float w, float h, float animX,
                                       float animSpeed, float animPhase) {
    const float n[3] = {0, 0, -1};
    const float x0 = cx - w * 0.5f, x1 = cx + w * 0.5f;
    const float y0 = cy - h * 0.5f, y1 = cy + h * 0.5f;
    const float p0[3] = {x0, y0, cz};
    const float p1[3] = {x1, y0, cz};
    const float p2[3] = {x1, y1, cz};
    const float p3[3] = {x0, y1, cz};
    AddQuad(p0, p1, p2, p3, n, 4.0f, animX, animSpeed, animPhase);
}

void ShootingRangeScene::BuildCorridor() {
    vertices_.clear();
    // Floor and ceiling.
    const float floorN[3] = {0, 1, 0};
    const float fl0[3] = {-6, 0, 50}, fl1[3] = {6, 0, 50}, fl2[3] = {6, 0, 0}, fl3[3] = {-6, 0, 0};
    AddQuad(fl0, fl1, fl2, fl3, floorN, 0.0f);

    const float ceilN[3] = {0, -1, 0};
    const float ce0[3] = {-6, 7, 0}, ce1[3] = {6, 7, 0}, ce2[3] = {6, 7, 50}, ce3[3] = {-6, 7, 50};
    AddQuad(ce0, ce1, ce2, ce3, ceilN, 5.0f);

    // Side walls.
    const float lwN[3] = {1, 0, 0};
    const float lw0[3] = {-6, 0, 50}, lw1[3] = {-6, 0, 0}, lw2[3] = {-6, 7, 0}, lw3[3] = {-6, 7, 50};
    AddQuad(lw0, lw1, lw2, lw3, lwN, 1.0f);

    const float rwN[3] = {-1, 0, 0};
    const float rw0[3] = {6, 0, 0}, rw1[3] = {6, 0, 50}, rw2[3] = {6, 7, 50}, rw3[3] = {6, 7, 0};
    AddQuad(rw0, rw1, rw2, rw3, rwN, 1.0f);

    // Back wall at z = 50.
    const float bwN[3] = {0, 0, -1};
    const float bw0[3] = {-6, 0, 50}, bw1[3] = {6, 0, 50}, bw2[3] = {6, 7, 50}, bw3[3] = {-6, 7, 50};
    AddQuad(bw0, bw1, bw2, bw3, bwN, 6.0f);

    // Cross wall with door opening at z = 15: opening x in [-2.5, 2.5], y in [0, 3.0].
    const float wN[3] = {0, 0, -1};
    // Left block x[-6,-2.5]
    {
        const float p0[3] = {-6, 0, 15}, p1[3] = {-2.5f, 0, 15}, p2[3] = {-2.5f, 7, 15}, p3[3] = {-6, 7, 15};
        AddQuad(p0, p1, p2, p3, wN, 1.0f);
    }
    // Right block x[2.5,6]
    {
        const float p0[3] = {2.5f, 0, 15}, p1[3] = {6, 0, 15}, p2[3] = {6, 7, 15}, p3[3] = {2.5f, 7, 15};
        AddQuad(p0, p1, p2, p3, wN, 1.0f);
    }
    // Top block x[-2.5,2.5], y[3.0,7]
    {
        const float p0[3] = {-2.5f, 3.0f, 15}, p1[3] = {2.5f, 3.0f, 15}, p2[3] = {2.5f, 7, 15}, p3[3] = {-2.5f, 7, 15};
        AddQuad(p0, p1, p2, p3, wN, 1.0f);
    }

    // Door panels (2 panels with narrow 0.10 m gap).
    {
        const float p0[3] = {-2.5f, 0.0f, 14.98f}, p1[3] = {-0.05f, 0.0f, 14.98f}, p2[3] = {-0.05f, 3.0f, 14.98f},
                    p3[3] = {-2.5f, 3.0f, 14.98f};
        AddQuad(p0, p1, p2, p3, wN, 2.0f);
        const float q0[3] = {0.05f, 0.0f, 14.98f}, q1[3] = {2.5f, 0.0f, 14.98f}, q2[3] = {2.5f, 3.0f, 14.98f},
                    q3[3] = {0.05f, 3.0f, 14.98f};
        AddQuad(q0, q1, q2, q3, wN, 2.0f);
    }
    // Door frame: orange top lintel and side posts.
    {
        const float loT[3] = {-2.7f, 3.0f, 14.9f};
        const float hiT[3] = {2.7f, 3.35f, 15.05f};
        AddBox(loT, hiT, 8.0f, true);
        const float loL[3] = {-2.7f, 0.0f, 14.9f};
        const float hiL[3] = {-2.5f, 3.0f, 15.05f};
        AddBox(loL, hiL, 8.0f, true);
        const float loR[3] = {2.5f, 0.0f, 14.9f};
        const float hiR[3] = {2.7f, 3.0f, 15.05f};
        AddBox(loR, hiR, 8.0f, true);
    }

    // Ceiling beams every 5 m.
    for (int k = 1; k <= 9; ++k) {
        const float z = static_cast<float>(k * 5);
        const float lo[3] = {-6.0f, 6.62f, z - 0.16f};
        const float hi[3] = {6.0f, 7.0f, z + 0.16f};
        AddBox(lo, hi, 7.0f, true);
    }

    // Ruler pillars at z = 5, 10, 15, 25, 35, 40 on both sides.
    for (int z : {5, 10, 15, 25, 35, 40}) {
        const float zf = static_cast<float>(z);
        const float loL[3] = {-5.85f, 0.0f, zf - 0.20f};
        const float hiL[3] = {-5.45f, 3.8f, zf + 0.20f};
        AddBox(loL, hiL, 3.0f, true);
        const float loR[3] = {5.45f, 0.0f, zf - 0.20f};
        const float hiR[3] = {5.85f, 3.8f, zf + 0.20f};
        AddBox(loR, hiR, 3.0f, true);
    }

    // Targets at 5 m, 15 m, 40 m: static + horizontally moving.
    struct TargetSpec {
        float z;
        float cy;
        float size;
        float moveCz; // z used for moving target (slightly in front of static)
    };
    const TargetSpec specs[3] = {{5.0f, 1.55f, 0.85f, 4.95f}, {14.6f, 1.60f, 1.00f, 14.55f}, {40.0f, 1.65f, 1.75f, 39.95f}};
    for (int i = 0; i < 3; ++i) {
        const TargetSpec& s = specs[i];
        AddTargetQuad(-1.7f, s.cy, s.z, s.size, s.size, 0.0f, 0.0f, 0.0f);
        AddTargetQuad(1.7f, s.cy, s.moveCz, s.size, s.size, 1.5f, 1.1f + 0.25f * static_cast<float>(i),
                      static_cast<float>(i) * 1.7f);
    }
}

bool ShootingRangeScene::CreateGeometry(Dx12Context& ctx, std::string* outError) {
    BuildCorridor();
    vertexCount_ = static_cast<uint32_t>(vertices_.size());
    const UINT64 bytes = static_cast<UINT64>(vertices_.size() * sizeof(Vertex));

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    HRESULT hr = ctx.GetDevice()->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                            nullptr, IID_PPV_ARGS(&vertexBuffer_));
    if (FAILED(hr)) {
        if (outError) *outError = "Create vertex buffer failed: " + HrToString(hr);
        return false;
    }
    void* mapped = nullptr;
    D3D12_RANGE empty{0, 0};
    hr = vertexBuffer_->Map(0, &empty, &mapped);
    if (FAILED(hr)) {
        if (outError) *outError = "Map vertex buffer failed: " + HrToString(hr);
        return false;
    }
    std::memcpy(mapped, vertices_.data(), static_cast<size_t>(bytes));
    vertexBuffer_->Unmap(0, nullptr);

    vbv_.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
    vbv_.StrideInBytes = sizeof(Vertex);
    vbv_.SizeInBytes = static_cast<UINT>(bytes);
    return true;
}

bool ShootingRangeScene::Initialize(Dx12Context& ctx, std::string* outError) {
    Shutdown();
    lastError_.clear();
    if (!CreateRootSignatureAndPso(ctx, outError)) return false;
    if (!CreateMsaaTargets(ctx, outError)) return false;
    if (!CreateGeometry(ctx, outError)) return false;
    initialized_ = true;
    return true;
}

void ShootingRangeScene::Shutdown() {
    delete msaa_;
    msaa_ = nullptr;
    vertexBuffer_.Reset();
    pso_.Reset();
    rootSignature_.Reset();
    vertexCount_ = 0;
    initialized_ = false;
}

void ShootingRangeScene::Render(Dx12Context& ctx, const SceneCameraInput& cam, double timeSec) {
    if (!initialized_ || !msaa_) return;
    ID3D12GraphicsCommandList* cmd = ctx.GetCommandList();
    ID3D12Resource* backBuffer = ctx.GetCurrentBackBuffer();
    const uint32_t w = ctx.GetWidth();
    const uint32_t h = ctx.GetHeight();

    const float clearCol[4] = {0.50f * 0.60f, 0.50f * 0.60f, 0.50f * 0.60f, 1.0f};

    // Layout in constant buffer: mat4 (16 floats), then 4 float4 blocks.
    struct SceneCB {
        float m[16];
        float camTime[4];
        float params[4];
        float lightDir[4];
        float reserved[4];
    } cb{};

    const Mat4 vp = BuildViewProj(cam.yawDeg, cam.pitchDeg, cam.moveOffsetX, cam.moveOffsetZ,
                                  static_cast<double>(w) / static_cast<double>(h));
    std::memcpy(cb.m, vp.m, sizeof(cb.m));
    cb.camTime[0] = static_cast<float>(cam.moveOffsetX);
    cb.camTime[1] = 1.65f;
    cb.camTime[2] = static_cast<float>(cam.moveOffsetZ);
    cb.camTime[3] = static_cast<float>(timeSec);
    cb.params[0] = lightingPreset_ == LightingPreset::DarkStress ? 1.0f : 0.0f;
    cb.params[1] = 0.0f;
    cb.params[2] = 0.0f;
    cb.params[3] = 0.0f;
    cb.lightDir[0] = 0.35f;
    cb.lightDir[1] = 0.85f;
    cb.lightDir[2] = -0.40f;
    cb.lightDir[3] = 0.0f;

    D3D12_VIEWPORT vpDx{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    D3D12_RECT scRect{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
    cmd->RSSetViewports(1, &vpDx);
    cmd->RSSetScissorRects(1, &scRect);

    // Begin rendering into the offscreen MSAA color + depth targets.
    D3D12_CPU_DESCRIPTOR_HANDLE msaaRtv = msaa_->rtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = msaa_->dsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmd->OMSetRenderTargets(1, &msaaRtv, FALSE, &dsv);
    cmd->ClearRenderTargetView(msaaRtv, clearCol, 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    cmd->SetGraphicsRootSignature(rootSignature_.Get());
    cmd->SetGraphicsRoot32BitConstants(0, 32, &cb, 0);
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->DrawInstanced(vertexCount_, 1, 0, 0);

    // Resolve MSAA into the back buffer.
    D3D12_RESOURCE_BARRIER barriers[3];
    uint32_t nb = 0;
    // msaa color RENDER_TARGET -> RESOLVE_SOURCE
    barriers[nb++] = d3dutil::Transition(msaa_->color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                         D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
    // back buffer PRESENT -> RESOLVE_DEST
    barriers[nb++] = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT,
                                         D3D12_RESOURCE_STATE_RESOLVE_DEST);
    cmd->ResourceBarrier(nb, barriers);
    cmd->ResolveSubresource(backBuffer, 0, msaa_->color.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);

    barriers[0] = d3dutil::Transition(msaa_->color.Get(), D3D12_RESOURCE_STATE_RESOLVE_SOURCE,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET);
    barriers[1] = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->ResourceBarrier(2, barriers);

    // Transition back buffer to PRESENT for the caller? The overlay draws into it as RENDER_TARGET;
    // the app/caller transitions back to PRESENT before EndFrameAndPresent via MarkBackBufferPresent.
}

} // namespace vrr::render
