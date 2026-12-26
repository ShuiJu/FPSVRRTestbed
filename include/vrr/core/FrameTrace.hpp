#pragma once

#include "vrr/core/RepeatSchedule.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace vrr::core {

enum class FrameKind : uint8_t { Content, Repeat, Mask, Calibration, Readback };
const char* FrameKindName(FrameKind kind);
inline constexpr uint32_t kNoLoadSlot = UINT32_MAX;
inline constexpr uint32_t kQuerySlots = 3;

// Each instrumented load slot owns disjoint pairs, resolved under the same fence.
enum class GpuStage : uint32_t { Dispatch, Scene, Resolve, OverlayUi, Cache, Count };
inline constexpr auto kGpuStageCount = static_cast<uint32_t>(GpuStage::Count);
struct GpuTickRange { uint64_t begin = 0, end = 0; };
using GpuStageTicks = std::array<GpuTickRange, kGpuStageCount>;
const char* GpuStageName(GpuStage stage);

struct FrameTrace {
    uint64_t epoch = 0, contentId = 0, presentId = 0, markerId = 0, fence = 0;
    FrameKind kind = FrameKind::Content;
    int64_t epochQpc = 0, wake = 0, fenceReady = 0, slotReady = 0, sleepStart = 0, sleepEnd = 0, cut = 0;
    int64_t simulationStart = 0, simulationEnd = 0, submitStart = 0, submitEnd = 0;
    int64_t fenceWaitTicks = 0, waitableTicks = 0, submit = 0, presentIn = 0, presentOut = 0;
    uint64_t lastInputSeq = UINT64_MAX, chainEpoch = 0, swapChainAddress = 0;
    GpuStageTicks gpuStages{};
    uint32_t gpuStageMask = 0;
    uint64_t gpuBegin = 0, gpuEnd = 0; // GPU clock, never subtract from a CPU tick
    uint64_t loadSerial = 0, loadGeneration = 0;
    uint32_t backbufferIndex = 0, loadRingSlot = kNoLoadSlot, interval = 0, flags = 0;
    uint32_t pid = 0, tid = 0, gpuIterations = 0, inflightContent = 0;
    bool loadTimestampReserved = false, waitedOnWaitable = false;
    int32_t hr = 0;
};

struct PresentTally {
    uint64_t attempts = 0, successes = 0, failures = 0, occluded = 0;
    void Record(int32_t hr);
    PresentTally Since(const PresentTally& baseline) const;
};
struct PresentGapStats {
    uint64_t samples = 0, overRefresh = 0;
    double p99Ms = 0, maxMs = 0;
};
PresentGapStats SummarizePresentGaps(std::span<const FrameTrace> frames, uint64_t qpcHz, double refreshHz);

// Single render thread, fixed capacity, oldest records overwritten and accounted for.
class PresentTraceRing {
public:
    explicit PresentTraceRing(size_t capacity = 32768);
    void Clear();
    void Push(const FrameTrace& frame);
    FrameTrace* Find(uint64_t chainEpoch, uint64_t presentId);
    const FrameTrace* Latest() const;
    std::vector<FrameTrace> Snapshot() const;
    uint64_t Dropped() const;
private:
    std::vector<FrameTrace> records_;
    uint64_t written_ = 0;
};

struct LoadTicket {
    uint32_t slot = kNoLoadSlot;
    uint64_t generation = 0, loadSerial = 0, contentId = 0, fence = 0;
    uint64_t chainEpoch = 0, presentId = 0;
    uint32_t gpuStageMask = 0;
    explicit operator bool() const { return slot != kNoLoadSlot; }
};

class LoadTraceRing {
public:
    // Reservation itself never waits. A slot remains owned until its result is read.
    LoadTicket ReserveLoadSlot(uint64_t loadSerial);
    bool Commit(const LoadTicket& ticket, const FrameTrace& frame);
    std::optional<LoadTicket> Ready(uint32_t slot, uint64_t completedFence) const;
    bool Release(const LoadTicket& ticket, uint64_t completedFence);
    bool Empty() const;
    uint64_t Missing() const { return missing_; }
private:
    std::array<LoadTicket, kQuerySlots> slots_{};
    uint64_t serialFloor_ = 0, missing_ = 0;
};

struct GpuClockSample {
    uint64_t gpu = 0;
    int64_t qpc = 0;
    bool valid = false;
};
struct GpuClockAlignment {
    std::optional<int64_t> qpc; // start sample projection, nominal queue frequency
    std::optional<double> calibrationDriftMs; // disagreement between endpoint projections, not absolute accuracy
};
GpuClockAlignment AlignGpuTick(uint64_t tick, uint64_t gpuHz, uint64_t qpcHz,
                               GpuClockSample before, GpuClockSample after);

} // namespace vrr::core
