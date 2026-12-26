#pragma once

#include "vrr/core/InputScore.hpp"
#include <array>
#include <span>

namespace vrr::core {

enum class PacketKind : uint8_t { Mouse, Keyboard, FocusLost, Gap };
enum PacketFlags : uint32_t { Applied = 1, Repeat = 2, Ambiguous = 4 };
enum InputQuality : uint32_t { PerPacket = 1, FocusLost = 2, Overflow = 4, DeviceChanged = 8,
                               ClockError = 16, Aggregated = 32 };
struct RawPacket {
    int64_t tick = 0;
    uint64_t seq = 0;
    int32_t dx = 0, dy = 0;
    uint32_t device = 0;
    uint16_t buttons = 0;
    uint8_t wasd = 0;
    PacketKind kind = PacketKind::Mouse;
    uint32_t flags = Applied;
};
inline constexpr uint64_t kEmptySequence = UINT64_MAX;
constexpr uint64_t PrefixLength(uint64_t seq) { return seq == kEmptySequence ? 0 : seq + 1; }
struct PacketBatch {
    int64_t cut = 0;
    std::vector<RawPacket> packets;
    uint64_t dropped = 0, generation = 0;
    uint32_t quality = 0;
    bool active = false;
    uint8_t initialWasd = 0, initialButtons = 0;
};
struct InputPose {
    double yaw = 0, pitch = 0, x = 0, z = 0;
    uint8_t wasd = 0, buttons = 0;
};
void IntegrateMovement(InputPose& pose, double seconds);
void ApplyPacket(InputPose& pose, const RawPacket& packet, double sensitivity, double mYaw, double mPitch);
int64_t TickToNs(int64_t tick, uint64_t hz) noexcept;
struct RateEstimate {
    double configuredHz = 0, observedPacketHz = 0, activeReportHz = 0;
    double hardwarePollHz = 0; // 0 = unknown; only external evidence may populate this field
    uint64_t packetCount = 0, movingCount = 0, duplicateTicks = 0, bursts = 0, longGaps = 0, dropped = 0;
    double windowQ1 = 0, windowMedian = 0, windowQ3 = 0, movingSpanHz = 0;
    double intervalP50Us = 0, intervalP95Us = 0;
    std::array<double, 3> intervalModesUs{};
    double histogramMinUs = 0, histogramMaxUs = 0;
    std::array<float,24> intervalHistogram{}; // counts across equally spaced intervals
};
RateEstimate EstimateRate(std::span<const RawPacket> packets, uint64_t hz);

} // namespace vrr::core
