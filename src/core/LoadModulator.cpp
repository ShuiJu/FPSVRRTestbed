#include "vrr/core/LoadModulator.hpp"
#include "vrr/core/HumanLock.hpp"

#include <algorithm>
#include <cmath>

namespace vrr::core {

namespace {

double WrapAngle180(double deg) {
    double a = std::fmod(deg + 180.0, 360.0);
    if (a < 0.0) a += 360.0;
    return a - 180.0;
}

} // namespace

std::vector<HitchEvent> StudyHitchEvents(uint64_t armSeed, double segmentSeconds, std::optional<uint64_t> onsetSeed) {
    if (!std::isfinite(segmentSeconds) || segmentSeconds <= 0.6) return {};
    const auto arm = SplitMix64(armSeed) & 3;
    if (arm == 0) return {}; // randomized no-event control
    const double u = static_cast<double>(SplitMix64(onsetSeed.value_or(armSeed) ^ 0x94D72u) >> 11) * 0x1p-53;
    const double onset = 0.3 + (segmentSeconds - 0.6) * u;
    return {{HitchTriggerType::Timestamp, onset, 0, arm == 1 ? 24.0 : arm == 2 ? 8.0 : 50.0,
        arm == 2 ? 3 : 1, 1.0}};
}

void LoadModulator::SetHitches(std::vector<HitchEvent> hitches) {
    config_.hitches = std::move(hitches);
    Reset();
}

void LoadModulator::Configure(const LoadModulatorConfig& cfg) {
    config_ = cfg;
    Reset();
}

void LoadModulator::SetAlphaPattern(std::vector<double> alphaPattern) {
    alphaPattern_ = std::move(alphaPattern);
}

void LoadModulator::Reset() {
    frameIndex_ = 0;
    hasPrevYaw_ = false;
    prevYawDeg_ = 0.0;
    lastHitchMs_ = 0.0;
    lastBaseFps_ = config_.baseFps;
    lastAlpha_ = 1.0;
    for (auto& h : config_.hitches) {
        h.fired = false;
        h.remainingBurstFrames = 0;
        h.firedBurstIndex = 0;
    }
}

double LoadModulator::EvaluateBaseFps(double yawDeg, double pitchDeg, double timeSec) const {
    (void)pitchDeg;
    double fps = config_.baseFps;

    double totalDrop = 0.0;
    for (const auto& sector : config_.yawSectors) {
        if (sector.sigmaYawDeg <= 0.0) continue;
        const double d = WrapAngle180(yawDeg - sector.centerYawDeg);
        const double w = sector.fpsDropRatio *
                         std::exp(-(d * d) / (2.0 * sector.sigmaYawDeg * sector.sigmaYawDeg));
        totalDrop += w;
    }
    totalDrop = Clamp(totalDrop, 0.0, 0.90);
    fps *= (1.0 - totalDrop);

    const auto& tm = config_.timeMod;
    if (tm.type == TimeModulationType::Sine) {
        fps += tm.amplitudeFps *
               std::sin(6.283185307179586476925286766559 * tm.frequencyHz * timeSec);
    } else if (tm.type == TimeModulationType::Step) {
        double frac = std::fmod(timeSec * tm.frequencyHz, 1.0);
        if (frac < 0.0) frac += 1.0;
        if (frac < tm.dutyCycle) fps -= tm.amplitudeFps;
    }

    const double minFps = config_.maxFrametimeMs > 0.0 ? 1000.0 / config_.maxFrametimeMs : 1.0;
    if (fps < minFps) fps = minFps;
    if (fps <= 0.0 || !std::isfinite(fps)) fps = 1.0;
    return fps;
}

double LoadModulator::NextTargetFrametimeMs(double yawDeg, double pitchDeg, double timeSec) {
    const double baseFps = EvaluateBaseFps(yawDeg, pitchDeg, timeSec);
    double alpha = 1.0;
    if (!alphaPattern_.empty()) alpha = alphaPattern_[frameIndex_ % alphaPattern_.size()];
    if (!std::isfinite(alpha) || alpha <= 0.0) alpha = 1.0;
    ++frameIndex_;

    // Process hitch events: continue active bursts and detect new triggers.
    double hitchMs = 0.0;
    for (auto& h : config_.hitches) {
        // Continue an in-flight burst.
        if (h.remainingBurstFrames > 0) {
            const double factor = std::pow(h.burstDecay, static_cast<double>(h.firedBurstIndex));
            hitchMs += h.durationMs * factor;
            ++h.firedBurstIndex;
            --h.remainingBurstFrames;
            continue;
        }
        if (h.fired) continue;

        bool trigger = false;
        if (h.trigger == HitchTriggerType::Timestamp) {
            if (timeSec >= h.triggerTimeSec) trigger = true;
        } else { // YawCrossing
            if (hasPrevYaw_) {
                const double span = std::abs(yawDeg - prevYawDeg_);
                if (span < 90.0) {
                    const bool up = (prevYawDeg_ < h.triggerYawDeg) && (yawDeg >= h.triggerYawDeg);
                    const bool down = (prevYawDeg_ > h.triggerYawDeg) && (yawDeg <= h.triggerYawDeg);
                    trigger = up || down;
                }
            }
        }
        if (trigger) {
            h.fired = true;
            const int burst = std::max(1, h.burstFrames);
            hitchMs += h.durationMs;
            h.firedBurstIndex = 1;
            h.remainingBurstFrames = burst - 1;
        }
    }

    lastBaseFps_ = baseFps;
    lastAlpha_ = alpha;
    lastHitchMs_ = hitchMs;

    const double baseMs = baseFps > 0.0 ? 1000.0 / baseFps : config_.maxFrametimeMs;
    double targetMs = baseMs * alpha + hitchMs;
    targetMs = Clamp(targetMs, config_.minFrametimeMs, config_.maxFrametimeMs);

    prevYawDeg_ = yawDeg;
    hasPrevYaw_ = true;
    return targetMs;
}

} // namespace vrr::core
