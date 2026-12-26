#include "vrr/core/InputTimeline.hpp"
#include "vrr/core/TargetTracking.hpp"

#include <algorithm>
#include <map>
#include <numbers>

namespace vrr::core {

void IntegrateMovement(InputPose& pose, double seconds) {
    const int forward = !!(pose.wasd & WasdW) - !!(pose.wasd & WasdS);
    const int right = !!(pose.wasd & WasdD) - !!(pose.wasd & WasdA);
    if ((!forward && !right) || !(seconds > 0)) return;
    const double dist = seconds * (forward && right ? std::sqrt(2.0) : 2.0);
    const double a = std::remainder(pose.yaw, 360.0) * (std::numbers::pi / 180.0);
    pose.x = std::clamp(pose.x + dist * (forward * std::sin(a) + right * std::cos(a)), -2.0, 2.0);
    pose.z = std::clamp(pose.z + dist * (forward * std::cos(a) - right * std::sin(a)), -1.0, 3.0);
}

void ApplyPacket(InputPose& pose, const RawPacket& packet, double sensitivity, double mYaw, double mPitch) {
    if (!(packet.flags & Applied)) return;
    pose.wasd = packet.wasd;
    if (packet.kind != PacketKind::Mouse) return;
    pose.yaw += packet.dx * (sensitivity * mYaw);
    pose.pitch = std::clamp(pose.pitch - packet.dy * (sensitivity * mPitch), -85.0, 85.0);
    for (unsigned i = 0; i < 5; ++i) {
        if (packet.buttons & (1u << (2*i))) pose.buttons |= static_cast<uint8_t>(1u << i);
        if (packet.buttons & (2u << (2*i))) pose.buttons &= static_cast<uint8_t>(~(1u << i));
    }
}

int64_t TickToNs(int64_t tick, uint64_t hz) noexcept {
    if (tick <= 0 || !hz) return 0;
    constexpr uint64_t billion = 1000000000;
    const auto t = static_cast<uint64_t>(tick);
    const uint64_t seconds = t / hz, rem = t % hz;
    if (seconds > INT64_MAX / billion) return INT64_MAX;
    uint64_t frac = 0;
    if (rem <= UINT64_MAX / billion) frac = rem * billion / hz;
    else {
        // Binary long multiplication/division, keeping remainder below hz without overflow.
        uint64_t r = 0;
        for (uint64_t bit = 1ull << 29; bit; bit >>= 1) {
            frac *= 2;
            if (r >= hz - r) { r -= hz - r; ++frac; } else r += r;
            if (billion & bit) {
                if (r >= hz - rem) { r -= hz - rem; ++frac; } else r += rem;
            }
        }
    }
    return static_cast<int64_t>(std::min<uint64_t>(INT64_MAX, seconds * billion + frac));
}

RateEstimate EstimateRate(std::span<const RawPacket> packets, uint64_t hz) {
    RateEstimate r;
    if (!hz) return r;
    uint32_t device = 0;
    int64_t first = -1, last = -1, firstMove = -1, lastMove = -1;
    std::vector<int64_t> intervals;
    std::map<int64_t, uint64_t> windows;
    bool discontinuity = false;
    for (const auto& p : packets) {
        if (p.kind == PacketKind::Gap || p.kind == PacketKind::FocusLost) discontinuity = true;
        if (p.kind != PacketKind::Mouse || !(p.flags & Applied) || !p.device) continue;
        if (!device) device = p.device;
        if (p.device != device) continue;
        if (p.tick < 0 || p.tick < last) { discontinuity = true; continue; }
        if (first < 0) first = p.tick;
        ++r.packetCount;
        if (p.tick == last) ++r.duplicateTicks;
        last = p.tick;
        if (!p.dx && !p.dy) continue;
        if (firstMove < 0) firstMove = p.tick;
        ++r.movingCount;
        if (lastMove >= 0 && p.tick > lastMove) intervals.push_back(p.tick - lastMove);
        lastMove = p.tick;
        ++windows[TickToNs(p.tick - firstMove, hz) / 250000000];
    }
    if (!discontinuity && first >= 0 && TickToNs(last-first, hz) >= 2000000000)
        r.observedPacketHz = static_cast<double>(r.packetCount - 1) * static_cast<double>(hz) / static_cast<double>(last-first);
    if (!intervals.empty()) {
        std::sort(intervals.begin(), intervals.end());
        const auto us = [hz](int64_t t) { return static_cast<double>(t) * 1e6 / static_cast<double>(hz); };
        r.intervalP50Us = us(intervals[(intervals.size()-1)/2]);
        r.intervalP95Us = us(intervals[(intervals.size()-1)*95/100]);
        r.histogramMinUs = us(intervals.front());
        r.histogramMaxUs = us(intervals.back());
        if (r.histogramMinUs == r.histogramMaxUs) {
            // A stable input still needs a nonzero axis range and one occupied bin.
            const double padding = std::max(.5, r.histogramMaxUs * .05);
            r.histogramMinUs = std::max(0., r.histogramMinUs - padding);
            r.histogramMaxUs += padding;
        }
        const auto n = r.intervalHistogram.size();
        const double binScale = static_cast<double>(n) / (r.histogramMaxUs - r.histogramMinUs);
        std::map<int64_t, uint64_t> bins;
        for (auto t : intervals) {
            const double gap = us(t);
            const auto ns = static_cast<uint64_t>(TickToNs(t,hz));
            ++bins[static_cast<int64_t>((ns + 500) / 1000)];
            const auto bin = static_cast<size_t>((gap - r.histogramMinUs) * binScale);
            ++r.intervalHistogram[std::min(n - 1,bin)];
            if (gap < r.intervalP50Us * .5) ++r.bursts;
            if (gap > r.intervalP50Us * 3) ++r.longGaps;
        }
        std::vector<std::pair<uint64_t, int64_t>> modes;
        for (auto [bin, count] : bins) modes.emplace_back(count, -bin);
        std::sort(modes.rbegin(), modes.rend());
        for (size_t i = 0; i < std::min(modes.size(), r.intervalModesUs.size()); ++i)
            r.intervalModesUs[i] = static_cast<double>(-modes[i].second);
    }
    if (!discontinuity && firstMove >= 0 && TickToNs(lastMove-firstMove, hz) >= 2000000000) {
        r.movingSpanHz = static_cast<double>(r.movingCount - 1) * static_cast<double>(hz) / static_cast<double>(lastMove-firstMove);
        const auto complete = windows.rbegin()->first;
        std::vector<uint64_t> counts;
        if (complete < static_cast<int64_t>(windows.size())) {
            for (auto [bin, count] : windows) if (bin < complete) counts.push_back(count);
            std::sort(counts.begin(), counts.end());
            r.windowQ1 = 4.0 * static_cast<double>(counts[(counts.size()-1)/4]);
            const auto m = counts.size()/2;
            r.windowMedian = 2.0 * (static_cast<double>(counts[m]) + static_cast<double>(counts[(counts.size()-1)/2]));
            r.windowQ3 = 4.0 * static_cast<double>(counts[(counts.size()-1)*3/4]);
            if (r.windowQ1 >= r.windowQ3 * .95 && r.longGaps * 20 < r.movingCount &&
                (r.duplicateTicks + r.bursts) * 20 < r.packetCount) r.activeReportHz = r.windowMedian;
        }
    }
    if (!r.activeReportHz) r.observedPacketHz = 0;
    return r;
}

} // namespace vrr::core
