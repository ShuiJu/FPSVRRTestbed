#include "vrr/latency/ILowLatencyBackend.hpp"

#include "vrr/latency/AmdAntiLag2Backend.hpp"
#include "vrr/latency/NvidiaReflexBackend.hpp"

#include <iterator>
#include <utility>

namespace vrr::latency {
namespace {

constexpr uint8_t kSimulationStart = 1u << 0;
constexpr uint8_t kSimulationEnd = 1u << 1;
constexpr uint8_t kRenderStart = 1u << 2;
constexpr uint8_t kRenderEnd = 1u << 3;
constexpr uint8_t kPresentStart = 1u << 4;
constexpr uint8_t kPresentEnd = 1u << 5;
constexpr uint8_t kViolated = 1u << 6;
constexpr uint8_t kAllPairedMarkers =
    kSimulationStart | kSimulationEnd | kRenderStart | kRenderEnd | kPresentStart | kPresentEnd;

constexpr char kNoBackend[] = "No low-latency backend for this adapter vendor.";

class InertLowLatencyBackend final : public ILowLatencyBackend {
public:
    LowLatencyVendor GetVendor() const override { return LowLatencyVendor::None; }
    const char* GetName() const override { return "None"; }
    bool Initialize(ID3D12Device*, std::string* outError) override {
        if (outError) *outError = kNoBackend;
        return false;
    }
    void Shutdown() override {}
    bool IsSupported() const override { return false; }
    bool SetMode(LowLatencyMode, uint32_t) override { return false; }
    LowLatencyMode GetMode() const override { return LowLatencyMode::Off; }

    void BeginFrameSleep(uint64_t) override {}
    void MarkInputSample(uint64_t) override {}
    void MarkTriggerFlash(uint64_t) override {}
    void MarkSimulationStart(uint64_t) override {}
    void MarkSimulationEnd(uint64_t) override {}
    void MarkRenderSubmitStart(uint64_t) override {}
    void MarkRenderSubmitEnd(uint64_t) override {}
    void MarkEndOfFrameRendering(uint64_t) override {}
    void MarkPresentStart(uint64_t) override {}
    void MarkPresentEnd(uint64_t) override {}

    LatencyTelemetrySnapshot PollTelemetry() override {
        LatencyTelemetrySnapshot snapshot;
        snapshot.statusMessage = kNoBackend;
        return snapshot;
    }
};

}  // namespace

bool FrameMarkerPairTracker::Record(uint64_t frameId, LatencyMarkerType type) {
    if (frameId == 0) {
        ++violations_;
        return false;
    }

    uint8_t marker = 0;
    uint8_t required = 0;
    switch (type) {
    case LatencyMarkerType::InputSample:
    case LatencyMarkerType::TriggerFlash: return true;
    case LatencyMarkerType::SimulationStart: marker = kSimulationStart; break;
    case LatencyMarkerType::SimulationEnd: marker = kSimulationEnd; required = kSimulationStart; break;
    case LatencyMarkerType::RenderSubmitStart: marker = kRenderStart; break;
    case LatencyMarkerType::RenderSubmitEnd: marker = kRenderEnd; required = kRenderStart; break;
    case LatencyMarkerType::PresentStart: marker = kPresentStart; break;
    case LatencyMarkerType::PresentEnd: marker = kPresentEnd; required = kPresentStart; break;
    }

    if (hotFrameId_ != frameId) {
        if (IsClosed(frameId)) {
            ++violations_;
            return false;
        }
        if (hotFrameId_ != 0) interleavedFrames_.emplace(hotFrameId_, hotMarkers_);
        hotFrameId_ = frameId;
        hotMarkers_ = 0;
        if (auto state = interleavedFrames_.find(frameId); state != interleavedFrames_.end()) {
            hotMarkers_ = state->second;
            interleavedFrames_.erase(state);
        }
    }

    const bool valid = (hotMarkers_ & marker) == 0 && (hotMarkers_ & required) == required;
    hotMarkers_ |= marker;
    if (!valid) {
        hotMarkers_ |= kViolated;
        ++violations_;
    }
    if ((hotMarkers_ & kAllPairedMarkers) == kAllPairedMarkers) {
        if (marker == kPresentEnd && (hotMarkers_ & kViolated) == 0) ++completedFrames_;
        CloseFrame(frameId);
        hotFrameId_ = 0;
    }
    return valid;
}

bool FrameMarkerPairTracker::IsClosed(uint64_t frameId) const {
    if (closedFrames_.empty() || frameId > closedFrames_.rbegin()->second) return false;
    auto next = closedFrames_.upper_bound(frameId);
    return next != closedFrames_.begin() && frameId <= std::prev(next)->second;
}

void FrameMarkerPairTracker::CloseFrame(uint64_t frameId) {
    // The usual monotonic frame stream stays in a single range and allocates only once.
    if (closedFrames_.empty() || frameId > closedFrames_.rbegin()->second) {
        if (!closedFrames_.empty() && closedFrames_.rbegin()->second == frameId - 1) {
            closedFrames_.rbegin()->second = frameId;
        } else {
            closedFrames_.emplace_hint(closedFrames_.end(), frameId, frameId);
        }
        return;
    }

    auto next = closedFrames_.lower_bound(frameId);
    const bool joinsNext = next->first - 1 == frameId;
    if (next != closedFrames_.begin()) {
        auto previous = std::prev(next);
        if (previous->second == frameId - 1) {
            previous->second = joinsNext ? next->second : frameId;
            if (joinsNext) closedFrames_.erase(next);
            return;
        }
    }
    if (joinsNext) {
        // Re-key the next interval in place rather than allocating a replacement node.
        auto hint = std::next(next);
        auto range = closedFrames_.extract(next);
        range.key() = frameId;
        closedFrames_.insert(hint, std::move(range));
    } else {
        closedFrames_.emplace_hint(next, frameId, frameId);
    }
}

void FrameMarkerPairTracker::Reset() {
    hotFrameId_ = 0;
    hotMarkers_ = 0;
    interleavedFrames_.clear();
    closedFrames_.clear();
    violations_ = 0;
    completedFrames_ = 0;
}

std::unique_ptr<ILowLatencyBackend> CreateLowLatencyBackendForVendor(uint32_t pciVendorId) {
    switch (pciVendorId) {
    case 0x10DE: return std::make_unique<NvidiaReflexBackend>();
    case 0x1002: return std::make_unique<AmdAntiLag2Backend>();
    default: return std::make_unique<InertLowLatencyBackend>();
    }
}

}  // namespace vrr::latency
