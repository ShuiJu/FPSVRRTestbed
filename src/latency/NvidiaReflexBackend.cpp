#include "vrr/latency/NvidiaReflexBackend.hpp"

#include "vrr/core/FrametimeStats.hpp"

#include <algorithm>

#if defined(VRR_HAS_NVAPI)
#include <d3d12.h>
#include <dxgi.h>
#include <nvapi.h>
#endif

namespace vrr::latency {
namespace {

constexpr char kSupported[] = "NVIDIA Reflex is supported.";

#if defined(VRR_HAS_NVAPI)
NvAPI_Status InitializeNvApi() {
    // NVAPI can install driver hooks on the D3D12 device. Keep the library loaded until
    // after the application's devices are destroyed, including an unseen swap chain's device.
    struct Runtime {
        const NvAPI_Status status = NvAPI_Initialize();
        ~Runtime() { if (status == NVAPI_OK) NvAPI_Unload(); }
    };
    static const Runtime runtime;
    return runtime.status;
}

NvAPI_Status ApplySleepMode(ID3D12Device* device, LowLatencyMode mode, uint32_t frameLimitUs) {
    NV_SET_SLEEP_MODE_PARAMS params{};
    params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
    params.bLowLatencyMode = static_cast<NvBool>(mode != LowLatencyMode::Off);
    params.bLowLatencyBoost = static_cast<NvBool>(mode == LowLatencyMode::OnBoost);
    params.minimumIntervalUs = frameLimitUs;
    params.bUseMarkersToOptimize = static_cast<NvBool>(true);
    return NvAPI_D3D_SetSleepMode(device, &params);
}

NV_LATENCY_MARKER_TYPE ToNvMarker(LatencyMarkerType type) {
    switch (type) {
    case LatencyMarkerType::InputSample: return INPUT_SAMPLE;
    case LatencyMarkerType::TriggerFlash: return TRIGGER_FLASH;
    case LatencyMarkerType::SimulationStart: return SIMULATION_START;
    case LatencyMarkerType::SimulationEnd: return SIMULATION_END;
    case LatencyMarkerType::RenderSubmitStart: return RENDERSUBMIT_START;
    case LatencyMarkerType::RenderSubmitEnd: return RENDERSUBMIT_END;
    case LatencyMarkerType::PresentStart: return PRESENT_START;
    case LatencyMarkerType::PresentEnd: return PRESENT_END;
    }
    return SIMULATION_START;
}
#endif

}  // namespace

NvidiaReflexBackend::NvidiaReflexBackend() : statusMessage_("NVIDIA Reflex is not initialized.") {}

NvidiaReflexBackend::~NvidiaReflexBackend() { Shutdown(); }

bool NvidiaReflexBackend::Initialize(ID3D12Device* device, std::string* outError) {
    Shutdown();
    tracker_.Reset();
    calledSleepCount_ = 0;
    flashMarkerCount_ = 0;
    lastFailedOperation_ = nullptr;

#if defined(VRR_HAS_NVAPI)
    if (!device) {
        statusMessage_ = "NVIDIA Reflex requires a D3D12 device.";
    } else if (const NvAPI_Status status = InitializeNvApi(); status != NVAPI_OK) {
        SetDriverError("NvAPI_Initialize", status);
    } else {
        // NVAPI can be installed without Reflex support on this particular D3D12 device.
        const NvAPI_Status sleepStatus = ApplySleepMode(device, LowLatencyMode::Off, 0);
        if (sleepStatus == NVAPI_OK) {
            device_ = device;
            supported_ = true;
            statusMessage_ = kSupported;
            if (outError) outError->clear();
            return true;
        }
        SetDriverError("NvAPI_D3D_SetSleepMode", sleepStatus);
    }
#else
    (void)device;
    statusMessage_ = "NVIDIA Reflex SDK is not built in (enable VRR_ENABLE_REFLEX with NVAPI).";
#endif

    if (outError) *outError = statusMessage_;
    return false;
}

void NvidiaReflexBackend::Shutdown() {
    if (!supported_) return;
    statusMessage_ = "NVIDIA Reflex is shut down.";
    lastFailedOperation_ = nullptr;
#if defined(VRR_HAS_NVAPI)
    if (mode_ != LowLatencyMode::Off || frameLimitUs_ != 0) {
        const auto status = ApplySleepMode(device_, LowLatencyMode::Off, 0);
        if (status != NVAPI_OK) SetDriverError("NvAPI_D3D_SetSleepMode during shutdown", status);
    }
#endif
    supported_ = false;
    device_ = nullptr;
    mode_ = LowLatencyMode::Off;
    frameLimitUs_ = 0;
    lastSimulationFrameId_ = 0;
    simulationOpen_ = false;
    pendingMarkers_.clear();
    sampleCount_ = 0;
}

bool NvidiaReflexBackend::SetMode(LowLatencyMode mode, uint32_t frameLimitUs) {
    if (!supported_) return false;
    if (mode_ == mode && frameLimitUs_ == frameLimitUs) return true;
#if defined(VRR_HAS_NVAPI)
    const auto status = ApplySleepMode(device_, mode, frameLimitUs);
    if (status != NVAPI_OK) {
        SetDriverError("NvAPI_D3D_SetSleepMode", status);
        return false;
    }
#endif
    mode_ = mode;
    frameLimitUs_ = frameLimitUs;
    statusMessage_ = kSupported;
    lastFailedOperation_ = nullptr;
    return true;
}

void NvidiaReflexBackend::SetDriverError(const char* operation, int status) {
    if (lastFailedOperation_ == operation && lastDriverError_ == status) return;
    lastFailedOperation_ = operation;
    lastDriverError_ = status;
    statusMessage_ = std::string("NVIDIA Reflex: ") + operation + " failed (NVAPI status " +
                     std::to_string(status) + ").";
}

void NvidiaReflexBackend::BeginFrameSleep(uint64_t frameId) {
    if (!supported_ || frameId == 0) return;
#if defined(VRR_HAS_NVAPI)
    // NVAPI expects this once per frame, even when both mode and limiter are off.
    ++calledSleepCount_;
    const auto status = NvAPI_D3D_Sleep(device_);
    if (status != NVAPI_OK) SetDriverError("NvAPI_D3D_Sleep", status);
#endif
}

bool NvidiaReflexBackend::SendMarker(uint64_t frameId, LatencyMarkerType type) {
#if defined(VRR_HAS_NVAPI)
    NV_LATENCY_MARKER_PARAMS params{};
    params.version = NV_LATENCY_MARKER_PARAMS_VER;
    params.frameID = frameId;
    params.markerType = ToNvMarker(type);
    if (type == LatencyMarkerType::TriggerFlash) ++flashMarkerCount_;
    const auto status = NvAPI_D3D_SetLatencyMarker(device_, &params);
    if (status == NVAPI_OK) return true;
    SetDriverError("NvAPI_D3D_SetLatencyMarker", status);
#else
    (void)frameId;
    (void)type;
#endif
    return false;
}

void NvidiaReflexBackend::QueueOrSendMarker(uint64_t frameId, LatencyMarkerType type) {
    if (!supported_ || !tracker_.Record(frameId, type)) return;
    if (frameId == lastSimulationFrameId_ && simulationOpen_) {
        SendMarker(frameId, type);
    } else if (frameId > lastSimulationFrameId_) {
        pendingMarkers_.push_back({frameId, type});
    }
}

void NvidiaReflexBackend::RecordAndSendMarker(uint64_t frameId, LatencyMarkerType type) {
    if (supported_ && tracker_.Record(frameId, type) && frameId == lastSimulationFrameId_) {
        SendMarker(frameId, type);
    }
}

void NvidiaReflexBackend::MarkInputSample(uint64_t frameId) {
    // A CPU input cut may precede the SDK SimulationStart marker. Keep it in
    // the application trace; only send the SDK marker once that frame is open.
    QueueOrSendMarker(frameId, LatencyMarkerType::InputSample);
}

void NvidiaReflexBackend::MarkTriggerFlash(uint64_t frameId) {
    QueueOrSendMarker(frameId, LatencyMarkerType::TriggerFlash);
}

void NvidiaReflexBackend::MarkSimulationStart(uint64_t frameId) {
    if (!supported_ || !tracker_.Record(frameId, LatencyMarkerType::SimulationStart)) return;
    simulationOpen_ = SendMarker(frameId, LatencyMarkerType::SimulationStart);
    lastSimulationFrameId_ = simulationOpen_ ? frameId : 0;
    if (simulationOpen_) {
        for (const PendingMarker& marker : pendingMarkers_) {
            if (marker.frameId == frameId) SendMarker(frameId, marker.type);
        }
    }
    // Reflex frame IDs increase. Do not retain orphaned markers for earlier frames.
    std::erase_if(pendingMarkers_, [frameId](const PendingMarker& marker) {
        return marker.frameId <= frameId;
    });
}

void NvidiaReflexBackend::MarkSimulationEnd(uint64_t frameId) {
    RecordAndSendMarker(frameId, LatencyMarkerType::SimulationEnd);
    if (frameId == lastSimulationFrameId_) simulationOpen_ = false;
}

void NvidiaReflexBackend::MarkRenderSubmitStart(uint64_t frameId) {
    RecordAndSendMarker(frameId, LatencyMarkerType::RenderSubmitStart);
}

void NvidiaReflexBackend::MarkRenderSubmitEnd(uint64_t frameId) {
    RecordAndSendMarker(frameId, LatencyMarkerType::RenderSubmitEnd);
}

void NvidiaReflexBackend::MarkEndOfFrameRendering(uint64_t) {}  // Anti-Lag 2 only

void NvidiaReflexBackend::MarkPresentStart(uint64_t frameId) {
    RecordAndSendMarker(frameId, LatencyMarkerType::PresentStart);
}

void NvidiaReflexBackend::MarkPresentEnd(uint64_t frameId) {
    RecordAndSendMarker(frameId, LatencyMarkerType::PresentEnd);
}

void NvidiaReflexBackend::RecordLatencySample(uint64_t frameId, double milliseconds) {
    auto* const first = pcLatencySamples_.data();
    auto* const last = first + sampleCount_;
    const bool full = sampleCount_ == pcLatencySamples_.size();
    if (full && frameId <= first->frameId) return;

    auto* where = std::lower_bound(first, last, frameId,
                                  [](const LatencySample& sample, uint64_t id) {
                                      return sample.frameId < id;
                                  });
    if (where != last && where->frameId == frameId) return;
    if (full) {
        std::move(first + 1, where, first);  // Evict the oldest and make a slot for this ID.
        --where;
    } else {
        std::move_backward(where, last, last + 1);
        ++sampleCount_;
    }
    *where = {frameId, milliseconds};
}

LatencyTelemetrySnapshot NvidiaReflexBackend::PollTelemetry() {
    LatencyTelemetrySnapshot snapshot;
    snapshot.supported = supported_;
    snapshot.vendor = GetVendor();
    snapshot.mode = mode_;
    snapshot.calledSleepCount = calledSleepCount_;
    snapshot.flashMarkerCount = flashMarkerCount_;
    snapshot.completedMarkerFrames = tracker_.GetCompletedFrames();
    snapshot.pairingViolationCount = tracker_.GetViolationCount();
    snapshot.statusMessage = statusMessage_;

#if defined(VRR_HAS_NVAPI)
    if (supported_) {
        NV_LATENCY_RESULT_PARAMS report{};
        report.version = NV_LATENCY_RESULT_PARAMS_VER;
        const auto status = NvAPI_D3D_GetLatency(device_, &report);
        if (status == NVAPI_OK) {
            for (const auto& frame : report.frameReport) {
                if (frame.frameID == 0 || frame.simStartTime == 0 ||
                    frame.gpuRenderEndTime <= frame.simStartTime) continue;
                const auto latencyUs = frame.gpuRenderEndTime - frame.simStartTime;
                RecordLatencySample(frame.frameID, static_cast<double>(latencyUs) / 1000.0);
            }
            if (sampleCount_ == 0) {
                snapshot.statusMessage += " Waiting for completed PC latency samples.";
            }
        } else {
            snapshot.statusMessage += " NvAPI_D3D_GetLatency failed (NVAPI status " +
                                      std::to_string(status) + ").";
        }
    }
#endif

    if (sampleCount_ != 0) {
        snapshot.recentPcLatencyMs.reserve(sampleCount_);
        for (std::size_t i = 0; i < sampleCount_; ++i) {
            snapshot.recentPcLatencyMs.push_back(pcLatencySamples_[i].milliseconds);
        }
        const auto stats = vrr::core::ComputeFrametimeStats(snapshot.recentPcLatencyMs);
        snapshot.pclSamplesAvailable = true;
        snapshot.lastPcLatencyMs = snapshot.recentPcLatencyMs.back();
        snapshot.meanPcLatencyMs = stats.avgMs;
        snapshot.p99PcLatencyMs = stats.p99Ms;
    }
    return snapshot;
}

}  // namespace vrr::latency
