#include "vrr/core/FramePacer.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <intrin.h>
#include <limits>
#include <vector>

namespace vrr::core {

FramePacer::FramePacer() {
    qpcFreq_ = QueryFrequency();
    if (qpcFreq_ <= 0) qpcFreq_ = 10000000;
    HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                      TIMER_ALL_ACCESS);
    if (!h) {
        h = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }
    timerHandle_ = h;
    wakeMarginMs_ = 0.6;
}

FramePacer::~FramePacer() {
    if (timerHandle_) {
        CloseHandle(static_cast<HANDLE>(timerHandle_));
        timerHandle_ = nullptr;
    }
}

int64_t FramePacer::QueryFrequency() {
    static const int64_t freq = []() -> int64_t {
        LARGE_INTEGER li{};
        if (!QueryPerformanceFrequency(&li) || li.QuadPart <= 0) return 10000000;
        return static_cast<int64_t>(li.QuadPart);
    }();
    return freq;
}

int64_t FramePacer::QueryCounter() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return static_cast<int64_t>(li.QuadPart);
}

double FramePacer::QueryTimeMs() {
    return static_cast<double>(QueryCounter()) * 1000.0 / static_cast<double>(QueryFrequency());
}

void FramePacer::Calibrate(int iterations) {
    if (iterations < 1) iterations = 1;
    if (!timerHandle_) {
        wakeMarginMs_ = 0.6;
        return;
    }

    std::vector<double> overshoots;
    overshoots.reserve(static_cast<size_t>(iterations));
    for (int i = 0; i < iterations; ++i) {
        const int64_t start = QueryCounter();
        LARGE_INTEGER due{};
        due.QuadPart = -10000; // 1.0 ms relative
        if (!SetWaitableTimer(static_cast<HANDLE>(timerHandle_), &due, 0, nullptr, nullptr, FALSE)) {
            wakeMarginMs_ = 0.6;
            return;
        }
        WaitForSingleObject(static_cast<HANDLE>(timerHandle_), INFINITE);
        const int64_t end = QueryCounter();
        const double elapsedMs = static_cast<double>(end - start) * 1000.0 / static_cast<double>(qpcFreq_);
        const double overshoot = elapsedMs - 1.0;
        if (std::isfinite(overshoot) && overshoot > -5.0 && overshoot < 20.0) {
            overshoots.push_back(overshoot);
        }
    }
    if (overshoots.empty()) {
        wakeMarginMs_ = 0.6;
        return;
    }
    std::sort(overshoots.begin(), overshoots.end());
    const size_t idx = static_cast<size_t>(std::floor(0.90 * static_cast<double>(overshoots.size() - 1)));
    const double p90 = overshoots[idx];
    wakeMarginMs_ = Clamp(p90 + 0.15, 0.25, 1.5);
}

void FramePacer::SetMode(PacingMode mode) { mode_ = mode; }

void FramePacer::SetWakeMarginMs(double marginMs) {
    if (std::isfinite(marginMs)) wakeMarginMs_ = Clamp(marginMs, 0.0, 5.0);
}

void FramePacer::Reset() {
    targetTicks_ = 0;
    lastReturnTicks_ = 0;
}

double ComputeTearingKeepAliveIntervalMs(double displayRefreshHz) {
    const double hz = std::isfinite(displayRefreshHz) && displayRefreshHz > 1.0 ? displayRefreshHz : 60.0;
    return Clamp((1000.0 / hz) / 5.0, 0.20, 2.0);
}

int64_t FramePacer::BeginWait(double intervalMs, int64_t now, int64_t firstAnchor) {
    if (!std::isfinite(intervalMs) || intervalMs <= 0.0) intervalMs = 1.0;
    constexpr int64_t maxTicks = (std::numeric_limits<int64_t>::max)() / 4;
    const auto ticks = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
        std::min(static_cast<double>(maxTicks), intervalMs * static_cast<double>(qpcFreq_) / 1000.0))));
    if (mode_ == PacingMode::RelativeInterval) targetTicks_ = now + ticks;
    else if (!targetTicks_) targetTicks_ = (firstAnchor > 0 ? std::min(firstAnchor, now) : now) + ticks;
    else if (now - targetTicks_ > 2 * ticks) targetTicks_ = now; // long stall: real frame first
    else targetTicks_ += ticks;
    return targetTicks_;
}

void FramePacer::WaitUntil(int64_t deadline) {
    for (;;) {
        const auto ticks = deadline - QueryCounter();
        if (ticks <= 0) return;
        const double ms = static_cast<double>(ticks) * 1000.0 / static_cast<double>(qpcFreq_);
        if (ms > wakeMarginMs_ + 0.05) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>((ms - wakeMarginMs_) * 10000.0);
            if (timerHandle_ && SetWaitableTimer(static_cast<HANDLE>(timerHandle_), &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(static_cast<HANDLE>(timerHandle_), INFINITE);
            else Sleep(0);
        } else _mm_pause();
    }
}

double FramePacer::EndWait(int64_t now) {
    const auto end = QueryCounter();
    const auto prev = lastReturnTicks_ ? lastReturnTicks_ : now;
    lastReturnTicks_ = end;
    return static_cast<double>(std::max<int64_t>(0, end - prev)) * 1000.0 / static_cast<double>(qpcFreq_);
}

double FramePacer::WaitFrame(double targetIntervalMs) {
    const auto now = QueryCounter();
    WaitUntil(BeginWait(targetIntervalMs, now));
    return EndWait(now);
}

double FramePacer::WaitFrameWithRepeats(double intervalMs, TimeNs lastRealCut, RepeatBudget b,
                                       const RepeatCallback& repeat, const SkipCallback& skip) {
    if (!repeat || b.mode == KeepAlive::Off) return WaitFrame(intervalMs);
    const auto start = QueryCounter();
    const auto cut = BeginWait(intervalMs, start, lastRealCut);
    // Legacy waits one old cadence after entering this wait (or after the last callback).
    if (b.mode == KeepAlive::Legacy5x) b.consumedThrough = std::max(b.consumedThrough, start);
    for (;;) {
        const auto now = QueryCounter();
        const auto d = PlanRepeat(b, now, cut);
        if (skip && d.missed) skip(RepeatResult::Missed, d.missed);
        if (d.stalled && skip) skip(RepeatResult::LongStall, 1);
        if (!d.candidate || now >= cut) break;
        if (*d.candidate > now) {
            if (d.missed) b.consumedThrough = now;
            WaitUntil(*d.candidate);
            continue;
        }
        const auto result = repeat({*d.candidate, cut, 0, std::max(b.lastContent, b.lastProgress), b.longStall});
        if (result == RepeatResult::PresentFailed || result == RepeatResult::Occluded ||
            result == RepeatResult::WaitFailed) return EndWait(start);
        const auto after = QueryCounter();
        if (result == RepeatResult::Presented) b.lastProgress = after;
        b.consumedThrough = *d.candidate;
        if (b.mode == KeepAlive::Budgeted) {
            // A blocking callback can cross additional candidate times. Account for them, never replay them.
            const auto crossed = PlanRepeat(b, after, cut);
            const uint64_t missed = crossed.missed + (crossed.candidate && *crossed.candidate <= after ? 1u : 0u);
            if (missed && skip) skip(RepeatResult::Missed, missed);
        }
        b.consumedThrough = after;
        if (result == RepeatResult::Guard || result == RepeatResult::LongStall || result == RepeatResult::NoCache ||
            result == RepeatResult::Mask || result == RepeatResult::Unsupported || result == RepeatResult::Off) break;
    }
    WaitUntil(cut);
    return EndWait(start);
}

double FramePacer::WaitFrameWithKeepAlive(double targetIntervalMs, double keepAliveIntervalMs,
                                         double maxGuardMs, const std::function<bool()>& callback) {
    if (!callback || !std::isfinite(keepAliveIntervalMs) || keepAliveIntervalMs <= 0.0) {
        return WaitFrame(targetIntervalMs);
    }
    return WaitFrameImpl(targetIntervalMs, keepAliveIntervalMs, maxGuardMs, callback);
}

double FramePacer::WaitFrameImpl(double targetIntervalMs, double keepAliveIntervalMs, double maxGuardMs,
                                 const std::function<bool()>& callback) {
    if (!(targetIntervalMs > 0.0) || !std::isfinite(targetIntervalMs)) {
        targetIntervalMs = 1.0;
    }
    const double freq = static_cast<double>(qpcFreq_);
    const int64_t intervalTicks = static_cast<int64_t>(std::llround(targetIntervalMs * freq / 1000.0));
    const double callStartMs = static_cast<double>(QueryCounter()) * 1000.0 / freq;

    const int64_t now = QueryCounter();
    if (mode_ == PacingMode::RelativeInterval) {
        targetTicks_ = now + intervalTicks;
    } else {
        if (targetTicks_ == 0) {
            targetTicks_ = now + intervalTicks;
        } else if (now > targetTicks_ + 2 * intervalTicks) {
            // Severely behind: reset anchor to avoid catch-up burst.
            targetTicks_ = now + intervalTicks;
        } else {
            targetTicks_ += intervalTicks;
        }
    }

    // Schedule from the start of this wait and never issue catch-up callbacks.
    bool keepAliveActive = static_cast<bool>(callback);
    const double safeMaxGuardMs = std::isfinite(maxGuardMs) ? std::max(0.15, maxGuardMs) : 0.25;
    double guardMs = Clamp(0.25, 0.15, safeMaxGuardMs);
    double ema = 0.0;
    // Saturate very large intervals so the conversion and tick addition remain safe.
    const double maxTicks = static_cast<double>((std::numeric_limits<int64_t>::max)() / 4);
    const int64_t keepAliveTicks = static_cast<int64_t>(std::min(maxTicks, keepAliveIntervalMs * freq / 1000.0));
    int64_t nextKeepAliveTicks = now + std::max<int64_t>(1, keepAliveTicks);

    for (;;) {
        const int64_t cur = QueryCounter();
        const double remainingMs = static_cast<double>(targetTicks_ - cur) * 1000.0 / freq;
        if (remainingMs <= 0.0) break;
        if (cur >= nextKeepAliveTicks && remainingMs > guardMs && keepAliveActive) {
            const bool shouldContinue = callback();
            const int64_t after = QueryCounter();
            if (!shouldContinue) {
                keepAliveActive = false;
            } else {
                const double pumpMs = static_cast<double>(after - cur) * 1000.0 / freq;
                ema = 0.7 * ema + 0.3 * pumpMs;
                guardMs = Clamp(ema * 1.35 + 0.10, 0.15, safeMaxGuardMs);
                nextKeepAliveTicks = after + std::max<int64_t>(1, keepAliveTicks);
            }
            continue;
        }
        const int64_t nextWakeTicks = keepAliveActive && remainingMs > guardMs
            ? std::min(targetTicks_, nextKeepAliveTicks) : targetTicks_;
        const double waitMs = static_cast<double>(nextWakeTicks - cur) * 1000.0 / freq;
        if (waitMs > wakeMarginMs_ + 0.05) {
            const double sleepMs = waitMs - wakeMarginMs_;
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(sleepMs * 10000.0);
            if (due.QuadPart == 0) due.QuadPart = -1;
            if (timerHandle_ && SetWaitableTimer(static_cast<HANDLE>(timerHandle_), &due, 0, nullptr, nullptr,
                                                 FALSE)) {
                WaitForSingleObject(static_cast<HANDLE>(timerHandle_), INFINITE);
            } else {
                Sleep(0);
            }
        } else {
            _mm_pause();
        }
    }

    const int64_t endTicks = QueryCounter();
    const double prevEndMs =
        lastReturnTicks_ != 0 ? static_cast<double>(lastReturnTicks_) * 1000.0 / freq : callStartMs;
    const double elapsedMs = static_cast<double>(endTicks) * 1000.0 / freq - prevEndMs;
    lastReturnTicks_ = endTicks;
    return elapsedMs > 0.0 ? elapsedMs : 0.0;
}

} // namespace vrr::core
