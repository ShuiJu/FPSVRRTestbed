#pragma once

#include "vrr/core/Types.hpp"

#include <cstdint>
#include <functional>

namespace vrr::core {

double ComputeTearingKeepAliveIntervalMs(double displayRefreshHz);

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

    // Returning false stops further callbacks for this frame; the frame wait continues.
    // An invalid keep-alive interval or empty callback falls back to WaitFrame.
    double WaitFrameWithKeepAlive(double targetIntervalMs, double keepAliveIntervalMs, double maxGuardMs,
                                 const std::function<bool()>& callback);

    static double QueryTimeMs();
    static int64_t QueryCounter();
    static int64_t QueryFrequency();

private:
    double WaitFrameImpl(double targetIntervalMs, double keepAliveIntervalMs, double maxGuardMs,
                         const std::function<bool()>& callback);

    void* timerHandle_ = nullptr; // HANDLE
    PacingMode mode_ = PacingMode::PhaseLocked;
    double wakeMarginMs_ = 0.6;
    int64_t qpcFreq_ = 0;
    int64_t targetTicks_ = 0;
    int64_t lastReturnTicks_ = 0;
};

} // namespace vrr::core
