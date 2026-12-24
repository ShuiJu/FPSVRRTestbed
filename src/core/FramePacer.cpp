#include "vrr/core/FramePacer.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <intrin.h>
#include <vector>

namespace vrr::core {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

} // namespace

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
    initialized_ = false;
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
    initialized_ = true;
    return elapsedMs > 0.0 ? elapsedMs : 0.0;
}

} // namespace vrr::core
