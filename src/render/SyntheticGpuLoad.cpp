#include "vrr/render/SyntheticGpuLoad.hpp"
#include "vrr/render/D3D12Helpers.hpp"

#include <stdexcept>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "SyntheticLoadCS.h"

using Microsoft::WRL::ComPtr;

namespace vrr::render {

namespace {

constexpr UINT kThreadsPerGroup = SyntheticGpuLoad::ThreadsPerGroup;
constexpr UINT kDispatchGroups = SyntheticGpuLoad::DispatchGroups;
constexpr UINT kOutputElements = kThreadsPerGroup * kDispatchGroups;
constexpr UINT kMaxIterations = core::kMaxGpuIterations;
constexpr UINT kQuerySlots = core::kQuerySlots;
constexpr UINT kQueriesPerSlot = 2 * core::kGpuStageCount;

// Must match cbuffer LoadParams in SyntheticLoadCS.hlsl (16 bytes of root 32-bit constants).
struct LoadConstants {
    uint32_t iterations;
    uint32_t seed;
    float constA;
    float constB;
};

std::string HrToString(HRESULT hr) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
    return buf;
}

double Median(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return (n & 1) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

} // namespace

SyntheticGpuLoad::SyntheticGpuLoad() = default;
SyntheticGpuLoad::~SyntheticGpuLoad() { Shutdown(); }

bool SyntheticGpuLoad::CreateResources(Dx12Context& ctx, std::string* outError) {
    ID3D12Device* device = ctx.GetDevice();
    if (FAILED(ctx.GetCommandQueue()->GetTimestampFrequency(&timestampFreq_)) || timestampFreq_ == 0) {
        if (outError) *outError = "GetTimestampFrequency failed";
        return false;
    }

    // A separate output for each thread avoids cross-group UAV write races.
    {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = kOutputElements * sizeof(uint32_t);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                     nullptr, IID_PPV_ARGS(&outputBuffer_));
        if (FAILED(hr)) {
            if (outError) *outError = "Create output buffer failed: " + HrToString(hr);
            return false;
        }
    }

    // Descriptor heap with a single UAV.
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 1;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_));
    if (FAILED(hr)) {
        if (outError) *outError = "Create UAV heap failed: " + HrToString(hr);
        return false;
    }

    D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_UNKNOWN;
    ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = kOutputElements;
    ud.Buffer.StructureByteStride = sizeof(uint32_t);
    device->CreateUnorderedAccessView(outputBuffer_.Get(), nullptr, &ud, heap_->GetCPUDescriptorHandleForHeapStart());


    // Query heap (3 slots x 2 timestamps). Created on the context device; timestamp queries
    // are valid on direct queues.
    D3D12_QUERY_HEAP_DESC qhd{};
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = kQuerySlots * kQueriesPerSlot;
    qhd.NodeMask = 0;
    hr = device->CreateQueryHeap(&qhd, IID_PPV_ARGS(&queryHeap_));
    if (FAILED(hr)) {
        if (outError) *outError = "Create query heap failed: " + HrToString(hr);
        return false;
    }
    D3D12_HEAP_PROPERTIES rhp{};
    rhp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rrd{};
    rrd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rrd.Width = static_cast<UINT64>(kQuerySlots * kQueriesPerSlot * sizeof(UINT64));
    rrd.Height = 1;
    rrd.DepthOrArraySize = 1;
    rrd.MipLevels = 1;
    rrd.Format = DXGI_FORMAT_UNKNOWN;
    rrd.SampleDesc.Count = 1;
    rrd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    hr = device->CreateCommittedResource(&rhp, D3D12_HEAP_FLAG_NONE, &rrd, D3D12_RESOURCE_STATE_COPY_DEST,
                                         nullptr, IID_PPV_ARGS(&queryReadback_));
    if (FAILED(hr)) {
        if (outError) *outError = "Create query readback failed: " + HrToString(hr);
        return false;
    }
    return true;
}

bool SyntheticGpuLoad::CreatePipeline(Dx12Context& ctx, std::string* outError) {
    ID3D12Device* device = ctx.GetDevice();

    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace = 0;
    params[0].Constants.Num32BitValues = 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> serialized, errors;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors);
    if (FAILED(hr)) {
        if (outError) *outError = "SerializeRootSignature(CS) failed: " + HrToString(hr);
        return false;
    }
    hr = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
                                     IID_PPV_ARGS(&rootSignature_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateRootSignature(CS) failed: " + HrToString(hr);
        return false;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = rootSignature_.Get();
    pso.CS = {g_SyntheticLoadCS, sizeof(g_SyntheticLoadCS)};
    hr = device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) {
        if (outError) *outError = "CreateComputePipelineState failed: " + HrToString(hr);
        return false;
    }
    return true;
}

bool SyntheticGpuLoad::Initialize(Dx12Context& ctx, std::string* outError) {
    Shutdown();
    if (!CreateResources(ctx, outError)) return false;
    if (!CreatePipeline(ctx, outError)) return false;
    initialized_ = true;
    return true;
}

void SyntheticGpuLoad::Shutdown() {
    // The caller idles the GPU before releasing these resources.
    queryReadback_.Reset();
    queryHeap_.Reset();
    heap_.Reset();
    outputBuffer_.Reset();
    pso_.Reset();
    rootSignature_.Reset();
    initialized_ = false;
    enabled_ = false;
    fixedIterations_ = false;
    currentIterations_ = 0;
    ring_ = {};
}

uint32_t SyntheticGpuLoad::GetIterationsForTarget(double ms) const {
    if (slopeMsPerIter_ <= 1e-12) return 0;
    double iters = (ms - interceptMs_) / slopeMsPerIter_ / trimScale_;
    if (iters < 0.0) iters = 0.0;
    if (iters > static_cast<double>(kMaxIterations)) iters = static_cast<double>(kMaxIterations);
    return static_cast<uint32_t>(iters + 0.5);
}

void SyntheticGpuLoad::SetFixedIterations(uint32_t n) {
    if (!initialized_ || fixedIterations_ || n < 1 || n > kMaxIterations)
        throw std::invalid_argument("invalid fixed GPU iterations");
    currentIterations_ = n;
    enabled_ = true;
    fixedIterations_ = true;
}

void SyntheticGpuLoad::SetTargetGpuMs(double ms) {
    if (fixedIterations_) return;
    targetMs_ = std::max(0.0, ms);
    currentIterations_ = GetIterationsForTarget(targetMs_);
    if (targetMs_ > 0.0) enabled_ = true;
}

// Records dispatch + timestamps for one slot and signals/waits until the GPU finished it so the
// timestamp readback is valid.
uint32_t SyntheticGpuLoad::MeasureSinglePass(Dx12Context& ctx, uint32_t iterations, uint32_t slot) {
    // Calibration dispatches compute only: no display pacing, Present, or latency markers.
    ctx.BeginComputeFrame();
    ID3D12GraphicsCommandList* cl = ctx.GetCommandList();

    // The output buffer stays in UNORDERED_ACCESS state.
    // Timestamp begin
    cl->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * kQueriesPerSlot);
    cl->SetComputeRootSignature(rootSignature_.Get());
    const LoadConstants params{iterations, 1337u, 1.123456f, 0.987654f};
    cl->SetComputeRoot32BitConstants(0, 4, &params, 0);
    ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cl->SetPipelineState(pso_.Get());
    // Dispatch a large grid so the arithmetic chain dominates.
    cl->Dispatch(kDispatchGroups, 1, 1);
    cl->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * kQueriesPerSlot + 1);
    cl->ResolveQueryData(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * kQueriesPerSlot, 2, queryReadback_.Get(),
                         static_cast<UINT64>(slot * kQueriesPerSlot) * sizeof(UINT64));
    ctx.SubmitComputeFrame();
    ctx.WaitForGpuIdle();

    // Read timestamps from mapped readback.
    void* mapped = nullptr;
    D3D12_RANGE range{static_cast<SIZE_T>(slot * kQueriesPerSlot) * sizeof(UINT64), static_cast<SIZE_T>(slot * kQueriesPerSlot + 2) * sizeof(UINT64)};
    if (FAILED(queryReadback_->Map(0, &range, &mapped))) return 0;
    const auto* ts = static_cast<const uint64_t*>(mapped);
    const uint64_t t0 = ts[slot * kQueriesPerSlot];
    const uint64_t t1 = ts[slot * kQueriesPerSlot + 1];
    queryReadback_->Unmap(0, nullptr);
    if (t1 <= t0) return 0;
    const double ms = static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(timestampFreq_);
    return static_cast<uint32_t>(ms * 1000.0); // microsecond resolution as uint32
}

bool SyntheticGpuLoad::Calibrate(Dx12Context& ctx, double targetMs, const std::function<double()>& measureFrameMs,
                                 std::string* outError) {
    if (!initialized_) {
        if (outError) *outError = "not initialized";
        return false;
    }
    if (fixedIterations_ || !ring_.Empty()) {
        if (outError) *outError = "GPU load calibration requires a drained, non-fixed load";
        return false;
    }
    report_ = GpuLoadCalibrationReport{};
    targetMs_ = targetMs;

    auto measureUs = [&](uint32_t iters) -> double {
        // Warm-up + robust median of 3.
        std::vector<double> samples;
        samples.reserve(3);
        for (int rep = 0; rep < 3; ++rep) {
            const uint32_t us = MeasureSinglePass(ctx, iters, 0);
            if (us > 0) samples.push_back(static_cast<double>(us));
        }
        return Median(samples) * 0.001; // ms
    };

    // Warm-up 8 dispatches at moderate iterations to raise GPU clocks.
    for (int i = 0; i < 8; ++i) MeasureSinglePass(ctx, 2000, 0);

    // Coarse scan: find iterations giving roughly 0.5..10 ms.
    const uint32_t probeIterations[] = {1000, 4000, 16000, 64000, 200000};
    std::vector<std::pair<uint32_t, double>> coarse;
    for (uint32_t it : probeIterations) {
        const double ms = measureUs(it);
        coarse.emplace_back(it, ms);
        if (ms > 12.0) break;
    }

    // Bracket [iterLo, iterHi] around [0.5 ms, 8 ms] range.
    double loMs = coarse.front().second;
    uint32_t iterLo = coarse.front().first;
    uint32_t iterHi = coarse.back().first;
    for (const auto& p : coarse) {
        if (p.second <= 1.2 && p.second >= loMs) {
            loMs = p.second;
            iterLo = p.first;
        }
        if (p.second >= 6.0) {
            iterHi = p.first;
            break;
        }
    }
    if (loMs <= 0.0) {
        // Fallback: try larger.
        iterLo = 1000;
        iterHi = 200000;
    }
    if (iterHi <= iterLo) iterHi = iterLo * 4 + 1;

    // Sample 8 points in [iterLo, iterHi] with 4 repeats each (median).
    const int kPoints = 8;
    std::vector<double> xs, ys;
    xs.reserve(kPoints);
    ys.reserve(kPoints);
    for (int k = 0; k < kPoints; ++k) {
        const double frac = static_cast<double>(k) / static_cast<double>(kPoints - 1);
        const uint32_t it = static_cast<uint32_t>(
            static_cast<double>(iterLo) + frac * (static_cast<double>(iterHi) - static_cast<double>(iterLo)));
        std::vector<double> reps;
        reps.reserve(4);
        for (int r = 0; r < 4; ++r) {
            const uint32_t us = MeasureSinglePass(ctx, it, 0);
            if (us > 0) reps.push_back(static_cast<double>(us) * 0.001);
        }
        const double med = Median(reps);
        xs.push_back(static_cast<double>(it));
        ys.push_back(med);
    }

    // OLS fit.
    const double n = static_cast<double>(xs.size());
    double sumX = 0, sumY = 0, sumXX = 0, sumXY = 0, sumYY = 0;
    for (size_t i = 0; i < xs.size(); ++i) {
        sumX += xs[i];
        sumY += ys[i];
        sumXX += xs[i] * xs[i];
        sumXY += xs[i] * ys[i];
        sumYY += ys[i] * ys[i];
    }
    const double denom = n * sumXX - sumX * sumX;
    if (std::abs(denom) < 1e-12) {
        if (outError) *outError = "calibration OLS degenerate";
        return false;
    }
    slopeMsPerIter_ = (n * sumXY - sumX * sumY) / denom;
    interceptMs_ = (sumY - slopeMsPerIter_ * sumX) / n;
    if (slopeMsPerIter_ < 0.0) slopeMsPerIter_ = 0.0;

    // R^2
    const double meanY = sumY / n;
    double ssTot = 0, ssRes = 0;
    for (size_t i = 0; i < xs.size(); ++i) {
        const double pred = interceptMs_ + slopeMsPerIter_ * xs[i];
        ssTot += (ys[i] - meanY) * (ys[i] - meanY);
        ssRes += (ys[i] - pred) * (ys[i] - pred);
    }
    const double r2 = ssTot > 1e-15 ? 1.0 - ssRes / ssTot : 0.0;

    // Fit against averages in the actual frame pipeline. A median of consecutive
    // windows retains normal GPU variation without chasing a single disturbed window.
    trimScale_ = 1.0;
    enabled_ = true;
    double meanMeasured = 0.0;
    double bestScale = trimScale_;
    double bestResidual = (std::numeric_limits<double>::max)();
    constexpr int trimPasses = 7;
    for (int pass = 0; pass < trimPasses; ++pass) {
        currentIterations_ = GetIterationsForTarget(targetMs_);
        for (int warm = 0; warm < 8; ++warm) measureFrameMs();
        std::array<double, 3> windowMeans;
        auto end = windowMeans.begin();
        for (size_t window = 0; window < windowMeans.size(); ++window) {
            double sum = 0.0;
            int count = 0;
            for (int sample = 0; sample < 20; ++sample) {
                const double ms = measureFrameMs();
                if (ms > 0.0) {
                    sum += ms;
                    ++count;
                }
            }
            if (count > 0) *end++ = sum / count;
        }
        if (end == windowMeans.begin()) {
            enabled_ = false;
            if (outError) *outError = "calibration found no valid GPU timestamps in rendered frames";
            return false;
        }
        std::sort(windowMeans.begin(), end);
        const double measured = windowMeans[(end - windowMeans.begin()) / 2];
        const double err = measured - targetMs_;
        if (std::abs(err) < bestResidual) {
            bestResidual = std::abs(err);
            meanMeasured = measured;
            bestScale = trimScale_;
        }
        if (bestResidual <= 0.02 || slopeMsPerIter_ <= 1e-12) break;
        const double curIters = static_cast<double>(currentIterations_);
        const double newIters = std::max(1.0, curIters - 0.65 * err / slopeMsPerIter_);
        trimScale_ = std::clamp(trimScale_ * curIters / newIters, 0.2, 5.0);
    }
    trimScale_ = bestScale;
    currentIterations_ = GetIterationsForTarget(targetMs_);

    report_.calibrated = true;
    report_.converged = std::abs(meanMeasured - targetMs_) <= 0.10;
    report_.interceptMs = interceptMs_;
    report_.slopeMsPerIter = slopeMsPerIter_;
    report_.trimScale = trimScale_;
    report_.iterationsAt4Ms = currentIterations_;
    report_.measuredAt4Ms = meanMeasured;
    report_.slopeRSquared = r2;
    if (!report_.converged) report_.notes = "residual above 0.10 ms at the requested target";
    return true;
}

void SyntheticGpuLoad::StampStage(Dx12Context& ctx, core::FrameTrace& frame, const core::LoadTicket& ticket,
                                  core::GpuStage stage, bool begin) {
    if (!ticket) return;
    const auto index = static_cast<uint32_t>(stage);
    ctx.GetCommandList()->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                                   ticket.slot * kQueriesPerSlot + 2 * index + (begin ? 0u : 1u));
    if (!begin) frame.gpuStageMask |= 1u << index;
}

void SyntheticGpuLoad::ResolveStages(Dx12Context& ctx, const core::FrameTrace& frame, const core::LoadTicket& ticket) {
    if (!ticket) return;
    // Stages form a prefix (cache is optional; calibration can measure dispatch only).
    UINT stages = 0;
    while (stages < core::kGpuStageCount && (frame.gpuStageMask & (1u << stages))) ++stages;
    const UINT base = ticket.slot * kQueriesPerSlot;
    if (stages) ctx.GetCommandList()->ResolveQueryData(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
        base, 2 * stages, queryReadback_.Get(), static_cast<UINT64>(base) * sizeof(UINT64));
}

void SyntheticGpuLoad::RecordLoadPass(Dx12Context& ctx, core::FrameTrace& frame,
                                      const core::LoadTicket& ticket) {
    frame.gpuIterations = currentIterations_;
    frame.loadTimestampReserved = static_cast<bool>(ticket);
    ID3D12GraphicsCommandList* cl = ctx.GetCommandList();
    D3D12_RESOURCE_BARRIER uav{};
    uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    uav.UAV.pResource = outputBuffer_.Get();
    cl->ResourceBarrier(1, &uav);
    StampStage(ctx, frame, ticket, core::GpuStage::Dispatch, true);
    cl->SetComputeRootSignature(rootSignature_.Get());
    const LoadConstants params{currentIterations_, 1337u, 1.123456f, 0.987654f};
    cl->SetComputeRoot32BitConstants(0, 4, &params, 0);
    ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetComputeRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cl->SetPipelineState(pso_.Get());
    cl->Dispatch(kDispatchGroups, 1, 1);
    StampStage(ctx, frame, ticket, core::GpuStage::Dispatch, false);
}

void SyntheticGpuLoad::CommitLoad(const core::LoadTicket& ticket, const core::FrameTrace& frame) {
    if (ticket && !ring_.Commit(ticket, frame)) throw std::logic_error("invalid GPU load ticket");
}

double SyntheticGpuLoad::CollectCompleted(Dx12Context& ctx, uint64_t measurePresent) {
    if (ring_.Empty()) return 0.0;
    const uint64_t completed = ctx.GetCompletedFence();
    double measured = 0.0;
    for (uint32_t q = 0; q < kQuerySlots; ++q) {
        const auto ticket = ring_.Ready(q, completed);
        if (!ticket) continue;
        void* mapped = nullptr;
        const D3D12_RANGE read{q * kQueriesPerSlot * sizeof(UINT64), (q + 1) * kQueriesPerSlot * sizeof(UINT64)};
        // If mapping fails, don't release the slot as if its result had been read.
        if (FAILED(queryReadback_->Map(0, &read, &mapped))) continue;
        const auto* ts = static_cast<const uint64_t*>(mapped) + q * kQueriesPerSlot;
        core::GpuStageTicks stages{};
        for (size_t i = 0; i < stages.size(); ++i) {
            if (ticket->gpuStageMask & (1u << i)) stages[i] = {ts[2 * i], ts[2 * i + 1]};
        }
        const auto [begin, end] = stages[static_cast<uint32_t>(core::GpuStage::Dispatch)];
        const D3D12_RANGE noWrites{0, 0};
        queryReadback_->Unmap(0, &noWrites);
        if (begin == 0 || end <= begin)
            stages[static_cast<uint32_t>(core::GpuStage::Dispatch)] = {};
        ctx.PublishGpuTicks(*ticket, stages);
        if (timestampFreq_ && begin != 0 && end > begin && ticket->presentId == measurePresent)
            measured = static_cast<double>(end - begin) * 1000.0 / static_cast<double>(timestampFreq_);
        if (!ring_.Release(*ticket, completed)) throw std::logic_error("invalid completed GPU load ticket");
    }
    return measured;
}

core::GpuClockSample SyntheticGpuLoad::SampleClock(Dx12Context& ctx) const {
    UINT64 gpu = 0, cpu = 0;
    const bool valid = SUCCEEDED(ctx.GetCommandQueue()->GetClockCalibration(&gpu, &cpu));
    return {gpu, static_cast<int64_t>(cpu), valid};
}

} // namespace vrr::render
