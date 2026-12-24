#pragma once

#include "vrr/core/Types.hpp"

#include <cstdint>

namespace vrr::core {

class FramePacer {
public:
    FramePacer();
    ~FramePacer();

    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;

    void Calibrate(int iterations = 16);
    void SetMode(PacingMode mode);
    PacingMode GetMode() const { return mode_; }
    void SetWakeMarginMs(double marginMs);
    double GetWakeMarginMs() const { return wakeMarginMs_; }
    bool IsHighResTimerAvailable() const { return timerHandle_ != nullptr; }

    void Reset();

    double WaitFrame(double targetIntervalMs);

    static double QueryTimeMs();
    static int64_t QueryCounter();
    static int64_t QueryFrequency();

private:
    void* timerHandle_ = nullptr; // HANDLE
    PacingMode mode_ = PacingMode::PhaseLocked;
    double wakeMarginMs_ = 0.6;
    int64_t qpcFreq_ = 0;
    int64_t targetTicks_ = 0;
    int64_t lastReturnTicks_ = 0;
    bool initialized_ = false;
};

} // namespace vrr::core
