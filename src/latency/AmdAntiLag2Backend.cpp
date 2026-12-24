#include "vrr/latency/AmdAntiLag2Backend.hpp"

#include <utility>

#if defined(VRR_HAS_ANTILAG2)
#include <d3d12.h>
#include <ffx_antilag2_dx12.h>
#endif

namespace vrr::latency {
namespace {

constexpr char kSupported[] =
    "AMD Anti-Lag 2 is supported; the SDK does not expose PC latency samples.";
constexpr char kBoostUnavailable[] =
    "AMD Anti-Lag 2 is enabled; the SDK does not expose a boost mode or PC latency samples.";

AntiLag2ApiOps MakeRealApiOps() {
#if defined(VRR_HAS_ANTILAG2)
    using namespace AMD::AntiLag2DX12;
    return {
        [](void** context, ID3D12Device* device) -> long {
            if (!device) return E_INVALIDARG;
            auto sdkContext = std::make_unique<Context>();
            const HRESULT result = Initialize(sdkContext.get(), device);
            if (result == S_OK) *context = sdkContext.release();
            return result;
        },
        [](void* context, bool enabled, uint32_t maxFps) -> long {
            return Update(static_cast<Context*>(context), enabled, maxFps);
        },
        [](void* context) -> long {
            return MarkEndOfFrameRendering(static_cast<Context*>(context));
        },
        [](void* context) -> long {
            std::unique_ptr<Context> sdkContext(static_cast<Context*>(context));
            const ULONG referenceCount = DeInitialize(sdkContext.get());
            return static_cast<long>(referenceCount);
        },
    };
#else
    return {};
#endif
}

std::string HResultError(const char* operation, long result) {
    return std::string("AMD Anti-Lag 2 ") + operation + " failed (HRESULT " +
           std::to_string(result) + ").";
}

}  // namespace

AmdAntiLag2Backend::AmdAntiLag2Backend() : AmdAntiLag2Backend(MakeRealApiOps()) {}

AmdAntiLag2Backend::AmdAntiLag2Backend(AntiLag2ApiOps ops)
    : ops_(std::move(ops)), statusMessage_("AMD Anti-Lag 2 is not initialized.") {}

AmdAntiLag2Backend::~AmdAntiLag2Backend() { Shutdown(); }

bool AmdAntiLag2Backend::Initialize(ID3D12Device* device, std::string* outError) {
    Shutdown();
    tracker_.Reset();
    calledSleepCount_ = 0;
    flashMarkerCount_ = 0;

    if (!ops_.initialize || !ops_.update || !ops_.markEndOfFrame || !ops_.deInitialize) {
        statusMessage_ = "AMD Anti-Lag 2 SDK is not built in or its API table is incomplete.";
    } else {
        void* context = nullptr;
        const long result = ops_.initialize(&context, device);
        if (result == 0) {  // S_OK exactly; S_FALSE does not establish support.
            context_ = context;
            supported_ = true;
            statusMessage_ = kSupported;
            if (outError) outError->clear();
            return true;
        }
        statusMessage_ = "AMD Anti-Lag 2 unavailable on non-AMD GPU (safe bypass)";
    }

    if (outError) *outError = statusMessage_;
    return false;
}

void AmdAntiLag2Backend::Shutdown() {
    if (!supported_) return;
    supported_ = false;
    mode_ = LowLatencyMode::Off;
    frameLimitUs_ = 0;
    const long referenceCount = ops_.deInitialize(std::exchange(context_, nullptr));
    if (referenceCount == 0) {
        statusMessage_ = "AMD Anti-Lag 2 is shut down.";
    } else {
        statusMessage_ = "AMD Anti-Lag 2 shutdown left a driver reference count of " +
                         std::to_string(static_cast<uint32_t>(referenceCount)) + ".";
    }
}

bool AmdAntiLag2Backend::SetMode(LowLatencyMode mode, uint32_t frameLimitUs) {
    if (!supported_) return false;
    mode_ = mode;
    frameLimitUs_ = frameLimitUs;
    statusMessage_ = mode == LowLatencyMode::OnBoost ? kBoostUnavailable : kSupported;
    return true;
}

uint32_t AmdAntiLag2Backend::ComputeMaxFps() const {
    return frameLimitUs_ == 0 ? 0 : 1'000'000u / frameLimitUs_;
}

void AmdAntiLag2Backend::BeginFrameSleep(uint64_t frameId) {
    if (!supported_ || frameId == 0) return;
    ++calledSleepCount_;
    const long result = ops_.update(context_, mode_ != LowLatencyMode::Off, ComputeMaxFps());
    if (result < 0) statusMessage_ = HResultError("Update", result);
}

void AmdAntiLag2Backend::MarkInputSample(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::InputSample);
}

void AmdAntiLag2Backend::MarkTriggerFlash(uint64_t frameId) {
    // Anti-Lag 2 has no driver flash endpoint; keep the local testbed marker count.
    if (supported_ && tracker_.Record(frameId, LatencyMarkerType::TriggerFlash)) ++flashMarkerCount_;
}

void AmdAntiLag2Backend::MarkSimulationStart(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::SimulationStart);
}

void AmdAntiLag2Backend::MarkSimulationEnd(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::SimulationEnd);
}

void AmdAntiLag2Backend::MarkRenderSubmitStart(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::RenderSubmitStart);
}

void AmdAntiLag2Backend::MarkRenderSubmitEnd(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::RenderSubmitEnd);
}

void AmdAntiLag2Backend::MarkEndOfFrameRendering(uint64_t frameId) {
    if (!supported_ || frameId == 0) return;
    const long result = ops_.markEndOfFrame(context_);
    if (result < 0) statusMessage_ = HResultError("MarkEndOfFrameRendering", result);
}

void AmdAntiLag2Backend::MarkPresentStart(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::PresentStart);
}

void AmdAntiLag2Backend::MarkPresentEnd(uint64_t frameId) {
    if (supported_) tracker_.Record(frameId, LatencyMarkerType::PresentEnd);
}

LatencyTelemetrySnapshot AmdAntiLag2Backend::PollTelemetry() {
    LatencyTelemetrySnapshot snapshot;
    snapshot.supported = supported_;
    snapshot.vendor = GetVendor();
    snapshot.mode = mode_;
    snapshot.calledSleepCount = calledSleepCount_;
    snapshot.flashMarkerCount = flashMarkerCount_;
    snapshot.completedMarkerFrames = tracker_.GetCompletedFrames();
    snapshot.pairingViolationCount = tracker_.GetViolationCount();
    snapshot.statusMessage = statusMessage_;
    return snapshot;
}

}  // namespace vrr::latency
