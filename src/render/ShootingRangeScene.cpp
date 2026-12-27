#include "vrr/render/ShootingRangeScene.hpp"
#include "vrr/core/StudyReport.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#include <wincodec.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>

#include "RangeSceneLayout.h"

#include "RangeScenePS.h"
#include "RangeSceneIdPS.h"
#include "vrr/core/TargetTracking.hpp"
#include "vrr/render/D3D12Helpers.hpp"
#include "RangeSceneVS.h"

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {

std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

constexpr UINT kSceneRootConstants = 36;
struct Float4 { float x, y, z, w; };
struct alignas(16) SceneCB {
    float m[16];
    Float4 camTime, params, lightDir, instanceOffset, instanceState;
};
static_assert(sizeof(SceneCB) == 144);
static_assert(sizeof(SceneCB) == kSceneRootConstants * sizeof(float));
static_assert(offsetof(SceneCB, m) == 0);
static_assert(offsetof(SceneCB, camTime) == 64);
static_assert(offsetof(SceneCB, params) == 80);
static_assert(offsetof(SceneCB, lightDir) == 96);
static_assert(offsetof(SceneCB, instanceOffset) == 112);
static_assert(offsetof(SceneCB, instanceState) == 128);

bool ReflectSceneAbi() {
    ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(D3DReflect(g_RangeSceneLayout, sizeof(g_RangeSceneLayout), IID_PPV_ARGS(&reflection)))) return false;
    auto* buffer = reflection->GetConstantBufferByName("SceneParams");
    D3D11_SHADER_BUFFER_DESC desc{};
    D3D11_SHADER_INPUT_BIND_DESC binding{};
    if (FAILED(buffer->GetDesc(&desc)) || desc.Size != sizeof(SceneCB) || desc.Variables != 6 ||
        FAILED(reflection->GetResourceBindingDescByName("SceneParams", &binding)) ||
        binding.Type != D3D_SIT_CBUFFER || binding.BindPoint != 0 || binding.BindCount != 1) return false;
    constexpr const char* names[] = {"g_ViewProj", "g_CamTime", "g_Params", "g_LightDir", "g_InstanceOffset", "g_InstanceState"};
    constexpr UINT offsets[] = {0, 64, 80, 96, 112, 128};
    for (UINT i = 0; i < 6; ++i) {
        auto* variable = buffer->GetVariableByName(names[i]);
        D3D11_SHADER_VARIABLE_DESC v{};
        D3D11_SHADER_TYPE_DESC type{};
        if (FAILED(variable->GetDesc(&v)) || v.StartOffset != offsets[i] || v.Size != (i == 0 ? 64u : 16u) ||
            FAILED(variable->GetType()->GetDesc(&type)) || type.Type != D3D_SVT_FLOAT || type.Columns != 4 ||
            type.Rows != (i == 0 ? 4u : 1u) ||
            type.Class != (i == 0 ? D3D_SVC_MATRIX_ROWS : D3D_SVC_VECTOR)) return false;
    }
    if (FAILED(D3DReflect(g_RangeSceneVS, sizeof(g_RangeSceneVS), IID_PPV_ARGS(&reflection)))) return false;
    D3D11_SHADER_DESC shader{};
    if (FAILED(reflection->GetDesc(&shader)) || shader.InputParameters != 4) return false;
    constexpr const char* semantics[] = {"POSITION", "NORMAL", "TEXCOORD", "MATERIAL"};
    constexpr BYTE masks[] = {7, 7, 3, 1};
    for (UINT i = 0; i < 4; ++i) {
        D3D11_SIGNATURE_PARAMETER_DESC input{};
        if (FAILED(reflection->GetInputParameterDesc(i, &input)) || std::strcmp(input.SemanticName, semantics[i]) != 0 ||
            input.SemanticIndex != 0 || input.Mask != masks[i] || input.ComponentType != D3D_REGISTER_COMPONENT_FLOAT32) return false;
    }
    return true;
}
constexpr auto kAgentTextureFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr float kAgentMaterials[] = {9.0f, 10.0f};
constexpr const wchar_t* kAgentAssetNames[] = {L"ct_sas", L"t_phoenix"};
static_assert(std::size(kAgentMaterials) == core::kTargetFactionCount);
static_assert(std::size(kAgentAssetNames) == core::kTargetFactionCount);

struct AgentMeshHeader {
    char magic[8];
    uint32_t vertexCount;
    uint32_t indexCount;
    float headCenterY;
    float totalHeight;
    float boundsMin[3];
    float boundsMax[3];
};

struct AgentMeshVertex {
    float pos[3];
    float normal[3];
    float uv[2];
};

static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(AgentMeshHeader) == 48); // Six bounds floats follow the 24-byte prefix in both baked assets.
static_assert(sizeof(AgentMeshVertex) == 32);

struct AgentGeometry {
    std::vector<AgentMeshVertex> vertices;
    std::vector<uint32_t> indices;
    float headCenterY = 0.0f;
};

std::filesystem::path ExecutableDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) return {};
        if (length < path.size()) {
            path.resize(length);
            return std::filesystem::path(path).parent_path();
        }
        path.resize(path.size() * 2);
    }
}

std::filesystem::path FindAgentAsset(std::filesystem::path dir, const std::filesystem::path& filename) {
    const auto relative = std::filesystem::path(L"assets/agents") / filename;
    auto exists = [](const std::filesystem::path& path) {
        std::error_code ec;
        return std::filesystem::is_regular_file(path, ec);
    };
    for (int level = 0; level <= 3 && !dir.empty(); ++level) {
        const auto candidate = dir / relative;
        if (exists(candidate)) return candidate;
        auto parent = dir.parent_path();
        if (parent == dir) break;
        dir = std::move(parent);
    }
    if (exists(relative)) return relative;
#ifdef VRR_ASSETS_DIR
    const auto compiled = std::filesystem::path(u8"" VRR_ASSETS_DIR) / "agents" / filename;
    if (exists(compiled)) return compiled;
#endif
    return {};
}

bool LoadAgentMesh(const std::filesystem::path& path, AgentGeometry& geometry) {
    if (path.empty()) return false;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto fileSize = static_cast<std::streamoff>(file.tellg());
    AgentMeshHeader header{};
    if (fileSize < static_cast<std::streamoff>(sizeof(header)) ||
        !file.seekg(0).read(reinterpret_cast<char*>(&header), sizeof(header))) return false;
    if (std::memcmp(header.magic, "VRRMESH1", sizeof(header.magic)) != 0 ||
        header.vertexCount == 0 || header.vertexCount > 250000 ||
        header.indexCount == 0 || header.indexCount > 750000 || header.indexCount % 3 != 0 ||
        !std::isfinite(header.headCenterY) || header.headCenterY <= 0.5f || header.headCenterY >= 5.0f) return false;

    const auto vertexBytes = static_cast<std::streamsize>(header.vertexCount * sizeof(AgentMeshVertex));
    const auto indexBytes = static_cast<std::streamsize>(header.indexCount * sizeof(uint32_t));
    if (fileSize != static_cast<std::streamoff>(sizeof(header)) + vertexBytes + indexBytes) return false;
    geometry.vertices.resize(header.vertexCount);
    geometry.indices.resize(header.indexCount);
    if (!file.read(reinterpret_cast<char*>(geometry.vertices.data()), vertexBytes) ||
        !file.read(reinterpret_cast<char*>(geometry.indices.data()), indexBytes)) return false;

    const auto finite = [](float value) { return std::isfinite(value); };
    for (const auto& v : geometry.vertices) {
        if (!std::ranges::all_of(v.pos, finite) || !std::ranges::all_of(v.normal, finite) ||
            !std::ranges::all_of(v.uv, finite)) return false;
    }
    if (std::ranges::any_of(geometry.indices, [&](uint32_t index) { return index >= header.vertexCount; })) {
        return false;
    }
    geometry.headCenterY = header.headCenterY;
    return true;
}

AgentGeometry BuildProceduralHumanoid() {
    constexpr float totalHeight = 1.80f;
    AgentGeometry mesh;
    mesh.headCenterY = 1.60f;
    auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        const float corners[8][3] = {{x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
                                     {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}};
        constexpr int faces[6][4] = {{1, 0, 3, 2}, {4, 5, 6, 7}, {0, 4, 7, 3}, {5, 1, 2, 6},
                                     {3, 7, 6, 2}, {4, 0, 1, 5}};
        constexpr float normals[6][3] = {{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0},
                                          {0, 1, 0}, {0, -1, 0}};
        constexpr uint32_t triangles[] = {0, 1, 2, 0, 2, 3};
        for (size_t face = 0; face < std::size(faces); ++face) {
            const auto first = static_cast<uint32_t>(mesh.vertices.size());
            const auto& n = normals[face];
            for (int i = 0; i < 4; ++i) {
                const auto& p = corners[faces[face][i]];
                mesh.vertices.push_back({{p[0], p[1], p[2]}, {n[0], n[1], n[2]},
                                         {i == 1 || i == 2 ? 1.0f : 0.0f, p[1] / totalHeight}});
            }
            for (uint32_t index : triangles) mesh.indices.push_back(first + index);
        }
    };
    auto paired = [&](float inner, float outer, float y0, float y1, float z0, float z1) {
        box(inner, y0, z0, outer, y1, z1);
        box(-outer, y0, z0, -inner, y1, z1);
    };
    paired(0.035f, 0.185f, 0.0f, 0.17f, -0.15f, 0.09f);  // Boots
    paired(0.05f, 0.175f, 0.15f, 0.51f, -0.07f, 0.085f);  // Shins
    paired(0.025f, 0.19f, 0.49f, 0.93f, -0.095f, 0.105f); // Thighs
    box(-0.19f, 0.83f, -0.10f, 0.19f, 1.02f, 0.115f);     // Pelvis
    box(-0.215f, 0.98f, -0.12f, 0.215f, 1.43f, 0.13f);    // Torso
    box(-0.18f, 1.03f, -0.155f, 0.18f, 1.38f, -0.11f);   // Vest
    paired(0.195f, 0.29f, 1.29f, 1.43f, -0.085f, 0.095f); // Shoulders
    paired(0.22f, 0.32f, 1.10f, 1.34f, -0.09f, 0.075f);   // Upper arms
    paired(0.23f, 0.315f, 0.88f, 1.12f, -0.13f, 0.015f); // Forearms and gloves
    box(-0.055f, 1.42f, -0.045f, 0.055f, 1.53f, 0.055f); // Neck
    box(-0.09f, 1.49f, -0.09f, 0.09f, 1.75f, 0.095f);    // Head
    box(-0.11f, 1.67f, -0.102f, 0.11f, totalHeight, 0.11f); // Helmet
    return mesh;
}

class ComApartment {
public:
    ComApartment() = default;
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
    ~ComApartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
    bool IsAvailable() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

private:
    const HRESULT result_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
};

ComPtr<IWICFormatConverter> DecodeAgentPng(IWICImagingFactory* factory, const std::filesystem::path& path) {
    if (!factory || path.empty()) return {};
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), &GUID_VendorMicrosoft, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) return {};
    return converter;
}

HRESULT CreateBuffer(ID3D12Device* device, UINT64 bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state,
                     ComPtr<ID3D12Resource>& buffer) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&buffer));
}

struct TextureUpload {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D12Resource> staging;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
};

HRESULT PrepareAgentTexture(ID3D12Device* device, IWICBitmapSource* source, TextureUpload& output) {
    UINT width = 1;
    UINT height = 1;
    if (source) {
        const HRESULT hr = source->GetSize(&width, &height);
        if (FAILED(hr)) return hr;
        if (width == 0 || height == 0 || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) return E_INVALIDARG;
    }

    TextureUpload upload;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = width;
    rd.Height = height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = kAgentTextureFormat;
    rd.SampleDesc.Count = 1;
    HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&upload.texture));
    if (FAILED(hr)) return hr;
    // The copyable footprint supplies the required 256-byte-aligned row pitch.
    device->GetCopyableFootprints(&rd, 0, 1, 0, &upload.footprint, nullptr, nullptr, nullptr);
    const UINT stride = upload.footprint.Footprint.RowPitch;
    const UINT bytes = stride * height; // WIC needs the full stride, including the last row's padding.
    hr = CreateBuffer(device, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, upload.staging);
    if (FAILED(hr)) return hr;
    void* mapped = nullptr;
    const D3D12_RANGE empty{0, 0};
    hr = upload.staging->Map(0, &empty, &mapped);
    if (FAILED(hr)) return hr;
    if (source) {
        hr = source->CopyPixels(nullptr, stride, bytes, static_cast<BYTE*>(mapped));
    } else {
        std::memset(mapped, 0xff, 4); // Opaque white SRV for procedural geometry.
    }
    upload.staging->Unmap(0, nullptr);
    if (FAILED(hr)) return hr;
    output = std::move(upload);
    return S_OK;
}

} // namespace

struct ShootingRangeScene::SceneTargets {
    ComPtr<ID3D12Resource> color;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
};

ShootingRangeScene::ShootingRangeScene() = default;

ShootingRangeScene::~ShootingRangeScene() {
    Shutdown();
}

bool ShootingRangeScene::CreateRootSignatureAndPso(Dx12Context& ctx, std::string* outError) {
    if (!ReflectSceneAbi()) {
        if (outError) *outError = "FXC scene constant/vertex ABI mismatch";
        return false;
    }
    ID3D12Device* device = ctx.GetDevice();

    D3D12_DESCRIPTOR_RANGE textures{};
    textures.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    textures.NumDescriptors = core::kTargetFactionCount;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = kSceneRootConstants;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &textures};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_ANISOTROPIC;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 8;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = _countof(params);
    rsd.pParameters = params;
    rsd.NumStaticSamplers = 1;
    rsd.pStaticSamplers = &sampler;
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
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = rootSignature_.Get();
    pso.VS = {g_RangeSceneVS, sizeof(g_RangeSceneVS)};
    pso.PS = {g_RangeScenePS, sizeof(g_RangeScenePS)};
    pso.BlendState = d3dutil::BlendDesc();
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState = d3dutil::RasterizerDesc();
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.FrontCounterClockwise = FALSE;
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
    if (!CreateAgentPso(device, pso, D3D12_CULL_MODE_NONE, agentPso_[0].ReleaseAndGetAddressOf(), outError) ||
        !CreateAgentPso(device, pso, D3D12_CULL_MODE_BACK, agentPso_[1].ReleaseAndGetAddressOf(), outError)) return false;

    pso.PS = {g_RangeSceneIdPS, sizeof(g_RangeSceneIdPS)};
    hr = device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&idWorldPso_));
    if (FAILED(hr)) {
        if (outError) *outError = "Create ID world PSO failed: " + HrToString(hr);
        return false;
    }
    return CreateAgentPso(device, pso, D3D12_CULL_MODE_NONE, idAgentPso_[0].ReleaseAndGetAddressOf(), outError) &&
           CreateAgentPso(device, pso, D3D12_CULL_MODE_BACK, idAgentPso_[1].ReleaseAndGetAddressOf(), outError);
}

bool ShootingRangeScene::CreateAgentPso(ID3D12Device* device, D3D12_GRAPHICS_PIPELINE_STATE_DESC desc,
                                        D3D12_CULL_MODE cull, ID3D12PipelineState** out, std::string* error) {
    desc.RasterizerState.CullMode = cull;
    desc.RasterizerState.FrontCounterClockwise = FALSE;
    const auto hr = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(out));
    if (FAILED(hr) && error) *error = "CreateAgentPso failed: " + HrToString(hr);
    return SUCCEEDED(hr);
}

bool ShootingRangeScene::CreateTargets(Dx12Context& ctx, std::string* outError) {
    auto* device = ctx.GetDevice();
    const auto samples = msaaSampleCount_;
    targets_ = new SceneTargets();

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC cdesc{};
    cdesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    cdesc.Width = ctx.GetWidth();
    cdesc.Height = ctx.GetHeight();
    cdesc.DepthOrArraySize = 1;
    cdesc.MipLevels = 1;
    cdesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    cdesc.SampleDesc.Count = samples;
    cdesc.SampleDesc.Quality = 0;
    cdesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    cdesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    HRESULT hr = S_OK;
    if (samples > 1) {
        D3D12_CLEAR_VALUE ccv{};
        ccv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        const float clearColor[4] = {0.30f, 0.30f, 0.30f, 1.0f};
        std::memcpy(ccv.Color, clearColor, sizeof(clearColor));
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cdesc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                             &ccv, IID_PPV_ARGS(&targets_->color));
        if (FAILED(hr)) {
            if (outError) *outError = "Create MSAA color failed: " + HrToString(hr);
            return false;
        }
        D3D12_DESCRIPTOR_HEAP_DESC rtvHd{};
        rtvHd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvHd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&rtvHd, IID_PPV_ARGS(&targets_->rtvHeap));
        if (FAILED(hr)) {
            if (outError) *outError = "Create MSAA RTV heap failed: " + HrToString(hr);
            return false;
        }
        device->CreateRenderTargetView(targets_->color.Get(), nullptr,
                                       targets_->rtvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    D3D12_RESOURCE_DESC ddesc = cdesc;
    ddesc.Format = DXGI_FORMAT_D32_FLOAT;
    ddesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE dcv{};
    dcv.Format = DXGI_FORMAT_D32_FLOAT;
    dcv.DepthStencil.Depth = 1.0f;
    dcv.DepthStencil.Stencil = 0;
    hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ddesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dcv,
                                         IID_PPV_ARGS(&targets_->depth));
    if (FAILED(hr)) {
        if (outError) *outError = "Create scene D32 depth failed: " + HrToString(hr);
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC dsvHd{};
    dsvHd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHd.NumDescriptors = 1;
    hr = device->CreateDescriptorHeap(&dsvHd, IID_PPV_ARGS(&targets_->dsvHeap));
    if (FAILED(hr)) {
        if (outError) *outError = "Create scene DSV heap failed: " + HrToString(hr);
        return false;
    }
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(targets_->depth.Get(), &dsvd, targets_->dsvHeap->GetCPUDescriptorHandleForHeapStart());
    return true;
}

void ShootingRangeScene::AddQuad(const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                                 const float n[3], float mat) {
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

void ShootingRangeScene::AddAgentVertex(Vertex& vertex, const float pos[3], const float normal[3],
                                        const float uv[2], float mat) {
    vertex = {{pos[0], pos[1], pos[2]}, {normal[0], normal[1], normal[2]}, {uv[0], uv[1]}, mat};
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

    doorBegin_ = static_cast<uint32_t>(vertices_.size());
    // Cross wall and door panels (0.10 m gap); identical to the CPU visibility boxes.
    const float wN[3] = {0, 0, -1};
    for (const auto& wall : core::kCorridorOccluders) {
        const float p0[3] = {wall.x0, wall.y0, wall.z}, p1[3] = {wall.x1, wall.y0, wall.z};
        const float p2[3] = {wall.x1, wall.y1, wall.z}, p3[3] = {wall.x0, wall.y1, wall.z};
        AddQuad(p0, p1, p2, p3, wN, wall.material);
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

    doorEnd_ = static_cast<uint32_t>(vertices_.size());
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
    wallBegin_ = static_cast<uint32_t>(vertices_.size());
    const float lo[3]{0,0,0}, hi[3]{1,1,1};
    AddBox(lo,hi,11.0f,true);
    wallEnd_ = static_cast<uint32_t>(vertices_.size());
}

bool ShootingRangeScene::CreateAgents(Dx12Context& ctx, std::string* outError) {
    auto* device = ctx.GetDevice();
    auto fail = [&](const char* step, HRESULT hr) {
        if (outError) *outError = std::string(step) + " failed: " + HrToString(hr);
        return false;
    };
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap.NumDescriptors = core::kTargetFactionCount;
    heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    HRESULT hr = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&srvHeap_));
    if (FAILED(hr)) return fail("Create agent SRV heap", hr);

    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) return fail("Create agent upload allocator", hr);
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list));
    if (FAILED(hr)) return fail("Create agent upload command list", hr);

    BuildCorridor();
    vertexCount_ = static_cast<uint32_t>(vertices_.size());
    const auto corridorBytes = static_cast<UINT>(vertices_.size() * sizeof(Vertex));
    hr = CreateBuffer(device, corridorBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, vertexBuffer_);
    if (FAILED(hr)) return fail("Create corridor VB", hr);
    ComPtr<ID3D12Resource> corridorStaging;
    hr = CreateBuffer(device, corridorBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, corridorStaging);
    if (FAILED(hr)) return fail("Create corridor VB staging", hr);
    {
        void* mapped = nullptr;
        const D3D12_RANGE empty{0, 0};
        hr = corridorStaging->Map(0, &empty, &mapped);
        if (FAILED(hr)) return fail("Map corridor VB staging", hr);
        std::memcpy(mapped, vertices_.data(), corridorBytes);
        corridorStaging->Unmap(0, nullptr);
        std::vector<Vertex>().swap(vertices_);
    }
    list->CopyBufferRegion(vertexBuffer_.Get(), 0, corridorStaging.Get(), 0, corridorBytes);
    const auto corridorReady = d3dutil::Transition(vertexBuffer_.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                                  D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    list->ResourceBarrier(1, &corridorReady);
    vbv_ = {vertexBuffer_->GetGPUVirtualAddress(), corridorBytes, sizeof(Vertex)};

    ComApartment apartment;
    ComPtr<IWICImagingFactory> factory;
    if (apartment.IsAvailable()) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    }
    const auto exeDir = ExecutableDirectory();
    ComPtr<ID3D12Resource> geometryStaging[core::kTargetFactionCount];
    TextureUpload textures[core::kTargetFactionCount];
    auto descriptor = srvHeap_->GetCPUDescriptorHandleForHeapStart();
    const UINT descriptorStride = device->GetDescriptorHandleIncrementSize(heap.Type);
    for (int i = 0; i < core::kTargetFactionCount; ++i) {
        auto& mesh = agents_[i];
        auto& texture = textures[i];
        const std::wstring stem = kAgentAssetNames[i];
        AgentGeometry geometry;
        if (LoadAgentMesh(FindAgentAsset(exeDir, stem + L".vrrmesh"), geometry)) {
            const auto png = DecodeAgentPng(factory.Get(), FindAgentAsset(exeDir, stem + L".png"));
            mesh.assetLoaded = png && SUCCEEDED(PrepareAgentTexture(device, png.Get(), texture));
        }
        mesh.textured = mesh.assetLoaded;
        if (!mesh.assetLoaded) {
            geometry = BuildProceduralHumanoid();
            hr = PrepareAgentTexture(device, nullptr, texture);
            if (FAILED(hr)) return fail("Prepare fallback agent texture", hr);
        }

        const auto vertexBytes = static_cast<UINT>(geometry.vertices.size() * sizeof(Vertex));
        const auto indexBytes = static_cast<UINT>(geometry.indices.size() * sizeof(uint32_t));
        hr = CreateBuffer(device, vertexBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, mesh.vertexBuffer);
        if (FAILED(hr)) return fail("Create agent vertex buffer", hr);
        hr = CreateBuffer(device, indexBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, mesh.indexBuffer);
        if (FAILED(hr)) return fail("Create agent index buffer", hr);
        auto& staging = geometryStaging[i];
        hr = CreateBuffer(device, vertexBytes + indexBytes, D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ, staging);
        if (FAILED(hr)) return fail("Create agent geometry staging buffer", hr);
        void* mapped = nullptr;
        const D3D12_RANGE empty{0, 0};
        hr = staging->Map(0, &empty, &mapped);
        if (FAILED(hr)) return fail("Map agent geometry staging buffer", hr);
        auto* vertices = static_cast<Vertex*>(mapped);
        for (const auto& vertex : geometry.vertices) {
            AddAgentVertex(*vertices++, vertex.pos, vertex.normal, vertex.uv, kAgentMaterials[i]);
        }
        std::memcpy(static_cast<BYTE*>(mapped) + vertexBytes, geometry.indices.data(), indexBytes);
        staging->Unmap(0, nullptr);

        list->CopyBufferRegion(mesh.vertexBuffer.Get(), 0, staging.Get(), 0, vertexBytes);
        list->CopyBufferRegion(mesh.indexBuffer.Get(), 0, staging.Get(), vertexBytes, indexBytes);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = texture.texture.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = texture.staging.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = texture.footprint;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        const D3D12_RESOURCE_BARRIER barriers[] = {
            d3dutil::Transition(mesh.vertexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER),
            d3dutil::Transition(mesh.indexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDEX_BUFFER),
            d3dutil::Transition(texture.texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        };
        list->ResourceBarrier(_countof(barriers), barriers);

        mesh.vbv = {mesh.vertexBuffer->GetGPUVirtualAddress(), vertexBytes, sizeof(Vertex)};
        mesh.ibv = {mesh.indexBuffer->GetGPUVirtualAddress(), indexBytes, DXGI_FORMAT_R32_UINT};
        mesh.indexCount = static_cast<uint32_t>(geometry.indices.size());
        mesh.headCenterY = geometry.headCenterY;
        const double practiceScale = geometry.headCenterY > 0.0f ? 1.60 / static_cast<double>(geometry.headCenterY) : 1.0;
        for (size_t di = 0; di < core::kPracticeDepths.size(); ++di) {
            const auto wall = core::CoverWall(core::kPracticeDepths[di]);
            const double m = wall.bounds[3] / wall.bounds[2];
            double leftClear = 0.0, rightClear = 0.0;
            for (const auto& v : geometry.vertices) {
                const double wx = static_cast<double>(v.pos[0]) * practiceScale;
                const double wz = static_cast<double>(v.pos[2]) * practiceScale;
                rightClear = std::max(rightClear, wx - m * wz);
                leftClear = std::max(leftClear, -wx - m * wz);
            }
            mesh.coverClearance[di] = {leftClear, rightClear};
        }
        mesh.texture = std::move(texture.texture);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = kAgentTextureFormat;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(mesh.texture.Get(), &srv, descriptor);
        descriptor.ptr += descriptorStride;
    }
    hr = list->Close();
    if (FAILED(hr)) return fail("Close agent upload command list", hr);
    ID3D12CommandList* lists[] = {list.Get()};
    ctx.GetCommandQueue()->ExecuteCommandLists(_countof(lists), lists);
    ctx.WaitForGpuIdle();
    return true;
}

bool ShootingRangeScene::HasLoadedAgentAssets() const {
    return initialized_ && std::ranges::all_of(agents_, [](const AgentMesh& mesh) { return mesh.assetLoaded; });
}

bool ShootingRangeScene::Initialize(Dx12Context& ctx, std::string* outError, uint32_t requestedSamples) {
    Shutdown();
    lastError_.clear();
    const auto supported = [&](DXGI_FORMAT format, D3D12_FORMAT_SUPPORT1 required) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        auto* device = ctx.GetDevice();
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
            (support.Support1 & required) != required) return 0u;
        uint32_t mask = 1;
        constexpr auto msaaColor = D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET |
                                   D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE;
        if (format == DXGI_FORMAT_R8G8B8A8_UNORM && (support.Support1 & msaaColor) != msaaColor) return mask;
        for (const uint32_t n : {2u, 4u}) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{format, n, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q))) &&
                q.NumQualityLevels > 0) mask |= n;
        }
        return mask;
    };
    msaaSampleCount_ = core::SelectSampleCount(requestedSamples,
        supported(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_FORMAT_SUPPORT1_RENDER_TARGET),
        supported(DXGI_FORMAT_D32_FLOAT, D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL));
    if (!msaaSampleCount_) {
        if (outError) *outError = (requestedSamples ? "--msaa " + std::to_string(requestedSamples) : "Automatic MSAA") +
            " unsupported: both RGBA8 and D32 must support the sample count";
        return false;
    }
    if (!CreateRootSignatureAndPso(ctx, outError) || !CreateTargets(ctx, outError)) return false;
    if (!CreateAgents(ctx, outError)) return false;
    initialized_ = true;
    return true;
}

void ShootingRangeScene::Shutdown() {
    delete targets_;
    targets_ = nullptr;
    vertexBuffer_.Reset();
    srvHeap_.Reset();
    for (auto& agent : agents_) agent = {};
    pso_.Reset();
    idWorldPso_.Reset();
    for (auto& pso : agentPso_) pso.Reset();
    for (auto& pso : idAgentPso_) pso.Reset();
    rootSignature_.Reset();
    vertexCount_ = 0;
    initialized_ = false;
}

double ShootingRangeScene::GetMeshHeadCenterY() const {
    return agents_[targetFaction_ == core::TargetFaction::T ? 1 : 0].headCenterY;
}

std::array<core::CoverClearance, 3> ShootingRangeScene::GetAgentCoverClearances() const {
    return agents_[targetFaction_ == core::TargetFaction::T ? 1 : 0].coverClearance;
}

void ShootingRangeScene::RenderSdrGrayField(Dx12Context& ctx, double relativeLuminance) {
    // The target is RGBA8 UNORM, not sRGB. Quantize once and bypass all scene
    // draws, the resolve path, and overlays; this is a code, not measured Y.
    ctx.ClearBackBufferGray(static_cast<double>(core::QuantizeSrgb(relativeLuminance)) / 255.0);
}

void ShootingRangeScene::Render(Dx12Context& ctx, const SceneCameraInput& cam, double timeSec, const core::SceneSample& sample,
                                const std::function<void()>& sceneRecorded, Fixture fixture,
                                const AgentPassHooks* agentPass) {
    if (!initialized_ || !targets_) return;
    ID3D12GraphicsCommandList* cmd = ctx.GetCommandList();
    ID3D12Resource* backBuffer = ctx.GetCurrentBackBuffer();
    const uint32_t w = ctx.GetWidth();
    const uint32_t h = ctx.GetHeight();

    const bool idPass = fixture == Fixture::IdNone || fixture == Fixture::IdBack;
    const float clear = idPass ? 0.0f : 0.30f;
    const float clearCol[4] = {clear, clear, clear, 1.0f};

    SceneCB cb{};
    const vrr::core::Mat4 vp = vrr::core::BuildViewProj(cam.yawDeg, cam.pitchDeg, cam.moveOffsetX, cam.moveOffsetZ,
                                                       cs2FovDeg_, aspectPreset_, cam.eyeY);
    std::memcpy(cb.m, vp.m, sizeof(cb.m));
    cb.camTime = {static_cast<float>(cam.moveOffsetX), static_cast<float>(cam.eyeY),
                  static_cast<float>(cam.moveOffsetZ), static_cast<float>(timeSec)};
    cb.params.x = lightingPreset_ == LightingPreset::DarkStress ? 1.0f : 0.0f;
    cb.lightDir = {0.35f, 0.85f, -0.40f, 0.0f};
    cb.instanceOffset.w = 1.0f;

    D3D12_VIEWPORT vpDx{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    D3D12_RECT scRect{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
    cmd->RSSetViewports(1, &vpDx);
    cmd->RSSetScissorRects(1, &scRect);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    if (msaaSampleCount_ == 1) {
        const auto toRtv = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT,
                                               D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->ResourceBarrier(1, &toRtv);
        rtv = ctx.GetCurrentBackBufferRtv();
    } else rtv = targets_->rtvHeap->GetCPUDescriptorHandleForHeapStart();
    const auto dsv = targets_->dsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    cmd->ClearRenderTargetView(rtv, clearCol, 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    cmd->SetGraphicsRootSignature(rootSignature_.Get());
    ID3D12DescriptorHeap* heaps[] = {srvHeap_.Get()};
    cmd->SetDescriptorHeaps(_countof(heaps), heaps);
    cmd->SetGraphicsRootDescriptorTable(1, srvHeap_->GetGPUDescriptorHandleForHeapStart());
    cmd->SetGraphicsRoot32BitConstants(0, kSceneRootConstants, &cb, 0);
    cmd->SetPipelineState(idPass ? idWorldPso_.Get() : pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    if (sample.wall) {
        cmd->DrawInstanced(doorBegin_,1,0,0);
        cmd->DrawInstanced(wallBegin_-doorEnd_,1,doorEnd_,0);
        const auto& bounds = sample.wall->bounds;
        cb.params.w = 0;
        cb.instanceOffset = {static_cast<float>(bounds[0]),static_cast<float>(bounds[1]),static_cast<float>(bounds[2]),1};
        cb.instanceState = {0,static_cast<float>(bounds[3]-bounds[0]), static_cast<float>(bounds[4]-bounds[1]), static_cast<float>(bounds[5]-bounds[2])};
        cmd->SetGraphicsRoot32BitConstants(0,kSceneRootConstants,&cb,0);
        cmd->DrawInstanced(wallEnd_-wallBegin_,1,wallBegin_,0);
    } else cmd->DrawInstanced(wallBegin_,1,0,0);

    if (agentPass) agentPass->begin();
    const int factionIndex = targetFaction_ == core::TargetFaction::T ? 1 : 0;
    const auto& mesh = agents_[factionIndex];
    // CT loses silhouette coverage; T exceeds the color tolerance. Keep NONE independently.
    constexpr bool reviewedBack[core::kTargetFactionCount] = {false, false};
    const bool back = fixture == Fixture::ColorBack || fixture == Fixture::IdBack ||
        (fixture == Fixture::None && mesh.assetLoaded && reviewedBack[factionIndex]);
    cmd->SetPipelineState(idPass ? idAgentPso_[back].Get() : agentPso_[back].Get());
    cmd->IASetVertexBuffers(0, 1, &mesh.vbv);
    cmd->IASetIndexBuffer(&mesh.ibv);
    cb.params.y = static_cast<float>(factionIndex);
    cb.params.z = mesh.textured ? 1.0f : 0.0f;
    const auto drawAgent = [&](const core::TargetState& target, bool practiceTarget = false) {
        if (!target.enabled) return;
        const auto& head = target.head;
        const double scale = practiceTarget
            ? (mesh.headCenterY > 0.0f ? head.y / static_cast<double>(mesh.headCenterY) : 1.0)
            : target.scale;
        cb.params.w = idPass ? ((practiceTarget || head.z > 30.0) ? 12.0f : 11.0f) : kAgentMaterials[factionIndex];
        cb.instanceOffset = {static_cast<float>(head.x), 0.0f, static_cast<float>(head.z),
                             static_cast<float>(scale)};
        cb.instanceState = {static_cast<float>(target.hitMix), 0, 0, 0};
        cmd->SetGraphicsRoot32BitConstants(0, kSceneRootConstants, &cb, 0);
        cmd->DrawIndexedInstanced(mesh.indexCount, 1, 0, 0, 0);
    };
    for (const auto& target : sample.fixed) drawAgent(target);
    for (const auto& target : sample.moving) drawAgent(target);
    if (sample.practice) drawAgent(sample.practiceTarget, true);
    if (agentPass) agentPass->end();

    if (sceneRecorded) sceneRecorded();
    if (msaaSampleCount_ == 1) return;
    // Resolve MSAA into the back buffer.
    D3D12_RESOURCE_BARRIER barriers[3];
    uint32_t nb = 0;
    // msaa color RENDER_TARGET -> RESOLVE_SOURCE
    barriers[nb++] = d3dutil::Transition(targets_->color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                         D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
    // back buffer PRESENT -> RESOLVE_DEST
    barriers[nb++] = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT,
                                         D3D12_RESOURCE_STATE_RESOLVE_DEST);
    cmd->ResourceBarrier(nb, barriers);
    cmd->ResolveSubresource(backBuffer, 0, targets_->color.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);

    barriers[0] = d3dutil::Transition(targets_->color.Get(), D3D12_RESOURCE_STATE_RESOLVE_SOURCE,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET);
    barriers[1] = d3dutil::Transition(backBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->ResourceBarrier(2, barriers);
}

} // namespace vrr::render
