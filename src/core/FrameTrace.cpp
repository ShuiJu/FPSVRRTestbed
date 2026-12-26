#include "vrr/core/FrameTrace.hpp"

#include <algorithm>
#include <cmath>

namespace vrr::core {

void PresentTally::Record(int32_t hr) {
    ++attempts;
    if (hr == 0) ++successes;
    else {
        ++failures; // any non-S_OK result is not a successful presentation
        if (hr == 0x087A0001) ++occluded; // DXGI_STATUS_OCCLUDED
    }
}

PresentTally PresentTally::Since(const PresentTally& b) const {
    return {attempts - b.attempts, successes - b.successes, failures - b.failures, occluded - b.occluded};
}

PresentGapStats SummarizePresentGaps(std::span<const FrameTrace> frames, uint64_t qpcHz, double refreshHz) {
    PresentGapStats stats;
    if (!qpcHz || !std::isfinite(refreshHz) || refreshHz <= 0) return stats;
    std::vector<int64_t> gaps;
    const FrameTrace* previous = nullptr;
    for (const auto& f : frames) {
        if (f.kind != FrameKind::Content && f.kind != FrameKind::Repeat) {
            previous = nullptr; // never bridge mask, calibration, or readback
            continue;
        }
        if (f.hr != 0) continue; // measure consecutive successful entries
        if (previous && f.chainEpoch == previous->chainEpoch && f.epoch == previous->epoch &&
            f.flags == previous->flags && f.interval == previous->interval && f.presentIn >= previous->presentIn) {
            const auto dt = f.presentIn - previous->presentIn;
            gaps.push_back(dt);
            if (static_cast<double>(dt) * refreshHz > static_cast<double>(qpcHz)) ++stats.overRefresh;
        }
        previous = &f;
    }
    stats.samples = gaps.size();
    if (!gaps.empty()) {
        std::sort(gaps.begin(), gaps.end());
        const double msPerTick = 1000.0 / static_cast<double>(qpcHz);
        stats.p99Ms = static_cast<double>(gaps[(99 * gaps.size() + 99) / 100 - 1]) * msPerTick;
        stats.maxMs = static_cast<double>(gaps.back()) * msPerTick;
    }
    return stats;
}

const char* FrameKindName(FrameKind kind) {
    switch (kind) {
    case FrameKind::Content: return "Content";
    case FrameKind::Repeat: return "Repeat";
    case FrameKind::Mask: return "Mask";
    case FrameKind::Calibration: return "Calibration";
    case FrameKind::Readback: return "Readback";
    }
    return "Unknown";
}

const char* GpuStageName(GpuStage stage) {
    switch (stage) {
    case GpuStage::Dispatch: return "dispatch";
    case GpuStage::Scene: return "scene";
    case GpuStage::Resolve: return "resolve";
    case GpuStage::OverlayUi: return "overlay_ui";
    case GpuStage::Cache: return "cache";
    case GpuStage::Count: break;
    }
    return "unknown";
}

PresentTraceRing::PresentTraceRing(size_t capacity) : records_(std::max(size_t{1}, capacity)) {}
void PresentTraceRing::Clear() { written_ = 0; }
void PresentTraceRing::Push(const FrameTrace& frame) { records_[written_++ % records_.size()] = frame; }
uint64_t PresentTraceRing::Dropped() const { return written_ - std::min<uint64_t>(written_, records_.size()); }
FrameTrace* PresentTraceRing::Find(uint64_t chainEpoch, uint64_t presentId) {
    const auto oldest = Dropped();
    if (oldest == written_) return nullptr;
    const auto matches = [&](const auto& frame) {
        return frame.chainEpoch == chainEpoch && frame.presentId == presentId;
    };
    const auto baseId = records_[oldest % records_.size()].presentId;
    // Normal case: consecutive IDs, not necessarily starting at 1 after a clear.
    if (presentId >= baseId && presentId - baseId < written_ - oldest) {
        auto& frame = records_[(oldest + (presentId - baseId)) % records_.size()];
        if (matches(frame)) return &frame;
    }
    // Accept sparse IDs without considering stale records outside the retained range.
    for (auto i = written_; i > oldest; --i) {
        auto& frame = records_[(i - 1) % records_.size()];
        if (matches(frame)) return &frame;
    }
    return nullptr;
}
const FrameTrace* PresentTraceRing::Latest() const {
    return written_ ? &records_[(written_ - 1) % records_.size()] : nullptr;
}
std::vector<FrameTrace> PresentTraceRing::Snapshot() const {
    std::vector<FrameTrace> out;
    out.reserve(static_cast<size_t>(written_ - Dropped()));
    for (auto i = Dropped(); i < written_; ++i) out.push_back(records_[i % records_.size()]);
    return out;
}

LoadTicket LoadTraceRing::ReserveLoadSlot(uint64_t serial) {
    if (serial < serialFloor_) return {};
    serialFloor_ = serial + 1;
    const auto slot = static_cast<uint32_t>(serial % kQuerySlots);
    if (slots_[slot]) { ++missing_; return {}; }
    return slots_[slot] = {slot, serial / kQuerySlots + 1, serial};
}

bool LoadTraceRing::Commit(const LoadTicket& ticket, const FrameTrace& frame) {
    if (!ticket || ticket.slot >= slots_.size()) return false;
    auto& slot = slots_[ticket.slot];
    if (!slot || slot.loadSerial != ticket.loadSerial || slot.generation != ticket.generation ||
        slot.fence || !frame.fence || frame.loadRingSlot != slot.slot ||
        frame.loadSerial != slot.loadSerial || frame.loadGeneration != slot.generation) return false;
    slot.fence = frame.fence;
    slot.contentId = frame.contentId;
    slot.presentId = frame.presentId;
    slot.chainEpoch = frame.chainEpoch;
    slot.gpuStageMask = frame.gpuStageMask;
    return true;
}

std::optional<LoadTicket> LoadTraceRing::Ready(uint32_t slot, uint64_t completedFence) const {
    if (slot >= slots_.size()) return std::nullopt;
    const auto& t = slots_[slot];
    if (t && t.fence && t.fence <= completedFence) return t;
    return std::nullopt;
}

bool LoadTraceRing::Release(const LoadTicket& ticket, uint64_t completedFence) {
    const auto ready = Ready(ticket.slot, completedFence);
    if (!ready || ready->generation != ticket.generation || ready->loadSerial != ticket.loadSerial ||
        ready->fence != ticket.fence || ready->chainEpoch != ticket.chainEpoch ||
        ready->presentId != ticket.presentId || ready->contentId != ticket.contentId ||
        ready->gpuStageMask != ticket.gpuStageMask) return false;
    slots_[ticket.slot] = {};
    return true;
}

bool LoadTraceRing::Empty() const {
    return std::none_of(slots_.begin(), slots_.end(), [](const auto& t) { return static_cast<bool>(t); });
}

GpuClockAlignment AlignGpuTick(uint64_t tick, uint64_t gpuHz, uint64_t qpcHz,
                               GpuClockSample before, GpuClockSample after) {
    if (!before.valid || !after.valid || !gpuHz || !qpcHz || after.gpu < before.gpu ||
        after.qpc < before.qpc || tick < before.gpu || tick > after.gpu) return {};
    const double ratio = static_cast<double>(qpcHz) / static_cast<double>(gpuHz);
    const double delta = static_cast<double>(tick - before.gpu) * ratio;
    const double residual = static_cast<double>(after.qpc - before.qpc) -
                            static_cast<double>(after.gpu - before.gpu) * ratio;
    return {before.qpc + std::llround(delta), std::abs(residual) * 1000.0 / static_cast<double>(qpcHz)};
}

} // namespace vrr::core
