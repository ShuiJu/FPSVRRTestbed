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

double FramePacer::WaitFrame(double targetIntervalMs) {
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

    // Sleep loop with waitable timer; final sub-margin aligned by pause spinning.
    for (;;) {
        const int64_t cur = QueryCounter();
        const double remainingMs = static_cast<double>(targetTicks_ - cur) * 1000.0 / freq;
        if (remainingMs <= 0.0) break;
        if (remainingMs > wakeMarginMs_ + 0.05) {
            const double sleepMs = remainingMs - wakeMarginMs_;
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
