#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "vrr/core/Types.hpp"

namespace vrr::core {

enum class TargetFaction : int { CT = 0, T = 1 };
inline constexpr int kTargetFactionCount = 2;

struct TargetFactionDesc {
    TargetFaction id;
    const char* label;
    const char* shortLabel;
    const char* cliName;
};

inline constexpr TargetFactionDesc kTargetFactions[kTargetFactionCount] = {
    {TargetFaction::CT, "CT（SAS 默认）", "CT (SAS)", "ct"},
    {TargetFaction::T, "T（Phoenix 默认）", "T (Phoenix)", "t"},
};

inline const TargetFactionDesc& GetTargetFactionDesc(TargetFaction id) {
    int idx = static_cast<int>(id);
    if (idx < 0 || idx >= kTargetFactionCount) idx = 0;
    return kTargetFactions[idx];
}

inline constexpr double kCameraEyeY = 1.65;
inline constexpr double kAgentHeadRadiusM = 0.13;
inline constexpr double kDefaultHfovDeg = 106.260205;
inline constexpr double kPi = 3.14159265358979323846;

enum class MovingTargetId : int {
    Near5m = 0,
    Mid15m = 1,
    Far40m = 2,
};

// Far40m sits behind the closed corridor door panels (z = 14.98) and is not selectable.
inline constexpr int kVisibleMovingTargetCount = 2;

struct MovingTargetDesc {
    MovingTargetId id;
    const char* label;
    float baseX;
    float centerY;
    float centerZ;
    float size;
    float amplitudeX;
    float angularSpeed;
    float phase;
    bool visibleInCorridor;
};

inline constexpr MovingTargetDesc kMovingTargets[3] = {
    {MovingTargetId::Near5m, "近距移动靶（5 m）", 1.7f, 1.55f, 4.95f, 0.85f, 1.5f, 2.20f,
     -static_cast<float>(kPi * 0.5), true},
    {MovingTargetId::Mid15m, "中距移动靶（15 m）", 1.7f, 1.60f, 14.55f, 1.00f, 1.5f, 2.70f,
     -static_cast<float>(kPi * 0.5), true},
    {MovingTargetId::Far40m, "远距移动靶（40 m）", 1.7f, 1.65f, 39.95f, 1.75f, 1.5f, 3.20f,
     -static_cast<float>(kPi * 0.5), false},
};

struct TargetPoint3D {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

using Eye = TargetPoint3D;

struct TargetLockAngles {
    double yawDeg = 0.0;
    double pitchDeg = 0.0;
    TargetPoint3D targetPos;
};

inline const MovingTargetDesc& GetMovingTargetDesc(MovingTargetId id) {
    int index = static_cast<int>(id);
    if (index < 0 || index >= 3) {
        index = 0;
    }
    return kMovingTargets[index];
}

inline double ComputeMovingTargetLeftmostTimeSec(MovingTargetId id) {
    const auto& d = GetMovingTargetDesc(id);
    // The animation stores phase as a float, so recognize its exact initial minimum.
    if (d.phase == -static_cast<float>(kPi * 0.5) || d.angularSpeed == 0.0f) return 0.0;
    constexpr double period = 2.0 * kPi;
    const double speed = static_cast<double>(d.angularSpeed);
    const double delta = -kPi * 0.5 - static_cast<double>(d.phase);
    double travel = std::fmod(speed > 0.0 ? delta : -delta, period);
    if (travel < 0.0) travel += period;
    return travel / std::abs(speed);
}

// Compatibility adapter; all dynamic positions come from the CPU trajectory evaluator.
TargetPoint3D EvaluateMovingTargetCenter(MovingTargetId id, double animTimeSec);

struct HeadTrackingSample {
    bool onHead = false;
    double angularErrorDeg = 0.0;
    double headAngularRadiusDeg = 0.0;
    TargetPoint3D headCenter;
};

inline HeadTrackingSample EvaluateHeadTrackingSample(double eyeX, double eyeZ, double yawDeg, double pitchDeg,
                                                     const TargetPoint3D& head, double radius = kAgentHeadRadiusM) {
    HeadTrackingSample sample;
    sample.headCenter = head;
    const double dx = sample.headCenter.x - eyeX;
    const double dy = sample.headCenter.y - kCameraEyeY;
    const double dz = sample.headCenter.z - eyeZ;
    const double dist = std::hypot(dx, dy, dz);
    const double yaw = yawDeg * kPi / 180.0;
    const double pitch = pitchDeg * kPi / 180.0;
    const double cp = std::cos(pitch);
    const double fx = cp * std::sin(yaw);
    const double fy = std::sin(pitch);
    const double fz = cp * std::cos(yaw);
    // At the head center the sight direction is undefined; treat it as centered.
    if (dist > 0.0) {
        const double dot = (fx * dx + fy * dy + fz * dz) / dist;
        sample.angularErrorDeg = std::acos(Clamp(dot, -1.0, 1.0)) * (180.0 / kPi);
    }
    sample.headAngularRadiusDeg = dist > radius
        ? std::asin(radius / dist) * (180.0 / kPi) : 90.0;
    sample.onHead = sample.angularErrorDeg <= sample.headAngularRadiusDeg;
    return sample;
}

inline HeadTrackingSample EvaluateHeadTrackingSample(double eyeX, double eyeZ, double yawDeg, double pitchDeg,
                                                     MovingTargetId id, double animTimeSec) {
    return EvaluateHeadTrackingSample(eyeX, eyeZ, yawDeg, pitchDeg, EvaluateMovingTargetCenter(id, animTimeSec));
}

struct StaticTargetDesc {
    MovingTargetId id;
    const char* label;
    float x;
    float y;
    float z;
    float size;
    bool visibleInCorridor;
};

inline constexpr StaticTargetDesc kStaticTargets[3] = {
    {MovingTargetId::Near5m, "近距固定靶（5 m）", -1.7f, 1.55f, 5.00f, 0.85f, true},
    {MovingTargetId::Mid15m, "中距固定靶（15 m）", -1.7f, 1.60f, 14.60f, 1.00f, true},
    {MovingTargetId::Far40m, "远距固定靶（40 m）", -1.7f, 1.65f, 40.00f, 1.75f, false},
};

inline const StaticTargetDesc& GetStaticTargetDesc(MovingTargetId id) {
    int index = static_cast<int>(id);
    if (index < 0 || index >= 3) {
        index = 0;
    }
    return kStaticTargets[index];
}

inline TargetLockAngles ComputeCameraLookAtPoint(double eyeX, double eyeZ, const TargetPoint3D& tp, double eyeY) {
    const double dx = tp.x - eyeX;
    const double dy = tp.y - eyeY;
    const double dz = tp.z - eyeZ;
    const double horiz = std::hypot(dx, dz);
    const double yawDeg = (horiz > 1e-9) ? std::atan2(dx, dz) * (180.0 / kPi) : 0.0;
    const double pitchDeg = Clamp(std::atan2(dy, std::max(horiz, 1e-9)) * (180.0 / kPi), -85.0, 85.0);
    return {yawDeg, pitchDeg, tp};
}

inline TargetLockAngles ComputeCameraLookAtPoint(double eyeX, double eyeZ, const TargetPoint3D& tp) {
    return ComputeCameraLookAtPoint(eyeX, eyeZ, tp, kCameraEyeY);
}

inline TargetLockAngles ComputeCameraLookAtTarget(double eyeX, double eyeZ, MovingTargetId id, double animTimeSec) {
    return ComputeCameraLookAtPoint(eyeX, eyeZ, EvaluateMovingTargetCenter(id, animTimeSec));
}

inline TargetLockAngles ComputeCameraLookAtStaticTarget(double eyeX, double eyeZ, MovingTargetId id) {
    const auto& d = GetStaticTargetDesc(id);
    return ComputeCameraLookAtPoint(eyeX, eyeZ, TargetPoint3D{d.x, d.y, d.z});
}

struct FlickDemoParams {
    MovingTargetId target = MovingTargetId::Near5m;
    double durationSec = 0.50;
    double accelWeight = 3.0;
    double decelWeight = 1.0;
    double preHoldSec = 0.50;
    double postHoldSec = 1.00;
};

struct FlickKinematicsSummary {
    double targetYawDeg = 0.0;
    double targetPitchDeg = 0.0;
    double totalAngleDeg = 0.0;
    double durationSec = 0.50;
    double accelTimeSec = 0.125;
    double decelTimeSec = 0.375;
    double peakSpeedDegPerSec = 0.0;
    double accelDegPerSec2 = 0.0;
    double decelDegPerSec2 = 0.0;
};

struct FlickSample {
    double yawDeg = 0.0;
    double pitchDeg = 0.0;
    double progress = 0.0;
    double angularSpeedDegPerSec = 0.0;
    double angularAccelDegPerSec2 = 0.0;
    bool moving = false;
    bool finished = false;
};

inline double EvaluateAsymmetricRampProgress(double elapsedSec, double durationSec, double accelWeight,
                                             double decelWeight) {
    const double T = std::isfinite(durationSec) ? Clamp(durationSec, 0.10, 3.00) : 0.50;
    const double ka = std::isfinite(accelWeight) ? Clamp(accelWeight, 0.25, 10.0) : 3.0;
    const double kd = std::isfinite(decelWeight) ? Clamp(decelWeight, 0.25, 10.0) : 1.0;
    const double u = std::isfinite(elapsedSec) ? Clamp(elapsedSec / T, 0.0, 1.0) : 0.0;
    const double u1 = kd / (ka + kd);
    if (u <= 0.0) return 0.0;
    if (u >= 1.0) return 1.0;
    if (u <= u1) return (u * u) / u1;
    const double rem = 1.0 - u;
    return 1.0 - (rem * rem) / (1.0 - u1);
}

inline FlickKinematicsSummary ComputeFlickKinematics(const FlickDemoParams& params, double eyeX = 0.0,
                                                     double eyeZ = 0.0) {
    FlickKinematicsSummary out{};
    const auto lock = ComputeCameraLookAtStaticTarget(eyeX, eyeZ, params.target);
    out.targetYawDeg = std::remainder(lock.yawDeg, 360.0);
    out.targetPitchDeg = lock.pitchDeg;
    const double D = std::hypot(out.targetYawDeg, out.targetPitchDeg);
    out.totalAngleDeg = D;
    const double T = std::isfinite(params.durationSec) ? Clamp(params.durationSec, 0.10, 3.00) : 0.50;
    const double ka = std::isfinite(params.accelWeight) ? Clamp(params.accelWeight, 0.25, 10.0) : 3.0;
    const double kd = std::isfinite(params.decelWeight) ? Clamp(params.decelWeight, 0.25, 10.0) : 1.0;
    const double u1 = kd / (ka + kd);
    const double t1 = u1 * T;
    const double t2 = (1.0 - u1) * T;
    const double vMax = 2.0 * D / T;
    out.durationSec = T;
    out.accelTimeSec = t1;
    out.decelTimeSec = t2;
    out.peakSpeedDegPerSec = vMax;
    out.accelDegPerSec2 = vMax / t1;
    out.decelDegPerSec2 = vMax / t2;
    return out;
}

inline FlickSample EvaluateFlickAtMoveTime(const FlickDemoParams& params, double moveElapsedSec, double eyeX = 0.0,
                                           double eyeZ = 0.0) {
    const FlickKinematicsSummary k = ComputeFlickKinematics(params, eyeX, eyeZ);
    const double t = std::isfinite(moveElapsedSec) ? moveElapsedSec : 0.0;
    const double s = EvaluateAsymmetricRampProgress(t, k.durationSec, params.accelWeight, params.decelWeight);
    FlickSample out{};
    out.yawDeg = s * k.targetYawDeg;
    out.pitchDeg = s * k.targetPitchDeg;
    out.progress = s;
    out.moving = (t > 0.0 && t < k.durationSec);
    out.finished = (t >= k.durationSec);
    if (t <= 0.0 || t >= k.durationSec) {
        out.angularSpeedDegPerSec = 0.0;
    } else if (t <= k.accelTimeSec) {
        out.angularSpeedDegPerSec = k.accelDegPerSec2 * t;
    } else {
        out.angularSpeedDegPerSec = k.decelDegPerSec2 * (k.durationSec - t);
    }
    if (t >= 0.0 && t < k.accelTimeSec) {
        out.angularAccelDegPerSec2 = k.accelDegPerSec2;
    } else if (t >= k.accelTimeSec && t < k.durationSec) {
        out.angularAccelDegPerSec2 = -k.decelDegPerSec2;
    } else {
        out.angularAccelDegPerSec2 = 0.0;
    }
    return out;
}

enum class AspectRatioPreset : int {
    Ratio16_9 = 0,
    Ratio16_10 = 1,
    Ratio3_2 = 2,
    Ratio4_3 = 3,
    Ratio5_4 = 4,
};
inline constexpr int kAspectRatioPresetCount = 5;
inline constexpr double kCs2DefaultFovDeg = 90.0;
inline constexpr double kCs2MinFovDeg = 60.0;
inline constexpr double kCs2MaxFovDeg = 120.0;
inline constexpr double kNativeMonitorAspect = 16.0 / 9.0;

struct AspectRatioDesc {
    AspectRatioPreset id;
    const char* label;
    const char* shortLabel;
    const char* cliName;
    double ratio;
};

inline constexpr AspectRatioDesc kAspectRatios[5] = {
    {AspectRatioPreset::Ratio16_9, "16:9（原生）", "16:9", "16:9", 16.0 / 9.0},
    {AspectRatioPreset::Ratio16_10, "16:10（拉伸）", "16:10", "16:10", 16.0 / 10.0},
    {AspectRatioPreset::Ratio3_2, "3:2（拉伸）", "3:2", "3:2", 3.0 / 2.0},
    {AspectRatioPreset::Ratio4_3, "4:3（拉伸）", "4:3", "4:3", 4.0 / 3.0},
    {AspectRatioPreset::Ratio5_4, "5:4（拉伸）", "5:4", "5:4", 5.0 / 4.0},
};

inline const AspectRatioDesc& GetAspectRatioDesc(AspectRatioPreset id) {
    int index = static_cast<int>(id);
    if (index < 0 || index >= kAspectRatioPresetCount) {
        index = 0;
    }
    return kAspectRatios[index];
}

struct ProjectionFovInfo {
    double cs2FovDeg = 90.0;
    double verticalFovDeg = 0.0;
    double horizontalFovDeg = 0.0;
    double gameAspect = 16.0 / 9.0;
    double horizontalStretch = 1.0;
};

inline ProjectionFovInfo ComputeCs2ProjectionInfo(double cs2FovDeg, AspectRatioPreset aspectPreset,
                                                  double displayAspect = kNativeMonitorAspect) {
    ProjectionFovInfo out{};
    const double fov = std::isfinite(cs2FovDeg) ? Clamp(cs2FovDeg, kCs2MinFovDeg, kCs2MaxFovDeg) : kCs2DefaultFovDeg;
    const double tanHalfV = 0.75 * std::tan(fov * 0.5 * kPi / 180.0);
    const double vFovDeg = 2.0 * std::atan(tanHalfV) * (180.0 / kPi);
    const double gameAspect = GetAspectRatioDesc(aspectPreset).ratio;
    const double hFovDeg = 2.0 * std::atan(gameAspect * tanHalfV) * (180.0 / kPi);
    const double actualDisplayAspect =
        (std::isfinite(displayAspect) && displayAspect > 0.0) ? displayAspect : kNativeMonitorAspect;
    out.cs2FovDeg = fov;
    out.verticalFovDeg = vFovDeg;
    out.horizontalFovDeg = hFovDeg;
    out.gameAspect = gameAspect;
    out.horizontalStretch = actualDisplayAspect / gameAspect;
    return out;
}

// Row-major matrix with row-vector multiplication (mul(float4(p, 1.0), g_ViewProj) in RangeScene.hlsl).
struct Mat4 {
    float m[16]{};
};

inline Mat4 MultiplyMat4(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k) {
                sum += static_cast<double>(a.m[i * 4 + k]) * static_cast<double>(b.m[k * 4 + j]);
            }
            r.m[i * 4 + j] = static_cast<float>(sum);
        }
    }
    return r;
}

// View matrix stores basis vectors r, u, f in COLUMNS so that p * V yields
// (dot(p - eye, r), dot(p - eye, u), dot(p - eye, f)).
inline Mat4 BuildViewMatrix(double yawDeg, double pitchDeg, double moveX, double moveZ, double eyeY) {
    const double yaw = yawDeg * kPi / 180.0;
    const double pitch = pitchDeg * kPi / 180.0;
    const double cy = std::cos(yaw);
    const double sy = std::sin(yaw);
    const double cp = std::cos(pitch);
    const double sp = std::sin(pitch);

    const double fx = cp * sy;
    const double fy = sp;
    const double fz = cp * cy;

    double rx = fz;
    double ry = 0.0;
    double rz = -fx;
    double rl = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rl < 1e-12) {
        rx = 1.0;
        ry = 0.0;
        rz = 0.0;
        rl = 1.0;
    }
    rx /= rl;
    ry /= rl;
    rz /= rl;

    const double ux = fy * rz - fz * ry;
    const double uy = fz * rx - fx * rz;
    const double uz = fx * ry - fy * rx;

    const double ex = moveX;
    const double ey = eyeY;
    const double ez = moveZ;

    Mat4 v{};
    v.m[0] = static_cast<float>(rx);
    v.m[1] = static_cast<float>(ux);
    v.m[2] = static_cast<float>(fx);
    v.m[3] = 0.0f;
    v.m[4] = static_cast<float>(ry);
    v.m[5] = static_cast<float>(uy);
    v.m[6] = static_cast<float>(fy);
    v.m[7] = 0.0f;
    v.m[8] = static_cast<float>(rz);
    v.m[9] = static_cast<float>(uz);
    v.m[10] = static_cast<float>(fz);
    v.m[11] = 0.0f;
    v.m[12] = static_cast<float>(-(ex * rx + ey * ry + ez * rz));
    v.m[13] = static_cast<float>(-(ex * ux + ey * uy + ez * uz));
    v.m[14] = static_cast<float>(-(ex * fx + ey * fy + ez * fz));
    v.m[15] = 1.0f;
    return v;
}

inline Mat4 BuildViewMatrix(double yawDeg, double pitchDeg, double moveX, double moveZ) {
    return BuildViewMatrix(yawDeg, pitchDeg, moveX, moveZ, kCameraEyeY);
}

inline Mat4 BuildViewProj(double yawDeg, double pitchDeg, double moveX, double moveZ, double cs2FovDeg,
                          AspectRatioPreset aspectPreset, double eyeY) {
    const Mat4 v = BuildViewMatrix(yawDeg, pitchDeg, moveX, moveZ, eyeY);
    const double fov = std::isfinite(cs2FovDeg) ? Clamp(cs2FovDeg, kCs2MinFovDeg, kCs2MaxFovDeg) : kCs2DefaultFovDeg;
    const double tanHalfV = 0.75 * std::tan(fov * 0.5 * kPi / 180.0);
    const double gameAspect = GetAspectRatioDesc(aspectPreset).ratio;
    const double zn = 0.05;
    const double zf = 200.0;
    Mat4 p{};
    p.m[0] = static_cast<float>(1.0 / (gameAspect * tanHalfV));
    p.m[5] = static_cast<float>(1.0 / tanHalfV);
    p.m[10] = static_cast<float>(zf / (zf - zn));
    p.m[11] = 1.0f;
    p.m[14] = static_cast<float>(-zn * zf / (zf - zn));
    p.m[15] = 0.0f;
    return MultiplyMat4(v, p);
}

inline Mat4 BuildViewProj(double yawDeg, double pitchDeg, double moveX, double moveZ, double cs2FovDeg,
                          AspectRatioPreset aspectPreset) {
    return BuildViewProj(yawDeg, pitchDeg, moveX, moveZ, cs2FovDeg, aspectPreset, kCameraEyeY);
}

// True CS2 90-degree base FOV (vertical FOV 73.739795 deg locked on the 4:3 base).
inline Mat4 BuildViewProj(double yawDeg, double pitchDeg, double moveX, double moveZ, double aspect) {
    const Mat4 v = BuildViewMatrix(yawDeg, pitchDeg, moveX, moveZ);
    const double tanHalfV = 0.75;
    const double zn = 0.05;
    const double zf = 200.0;
    Mat4 p{};
    p.m[0] = static_cast<float>(1.0 / (aspect * tanHalfV));
    p.m[5] = static_cast<float>(1.0 / tanHalfV);
    p.m[10] = static_cast<float>(zf / (zf - zn));
    p.m[11] = 1.0f;
    p.m[14] = static_cast<float>(-zn * zf / (zf - zn));
    p.m[15] = 0.0f;
    return MultiplyMat4(v, p);
}

struct ProjectedPoint {
    double ndcX = 0.0;
    double ndcY = 0.0;
    double ndcZ = 0.0;
    double clipW = 0.0;
};

inline ProjectedPoint ProjectWorldToNdc(const Mat4& vp, const TargetPoint3D& pt) {
    const double clipX = pt.x * static_cast<double>(vp.m[0]) + pt.y * static_cast<double>(vp.m[4]) +
                         pt.z * static_cast<double>(vp.m[8]) + static_cast<double>(vp.m[12]);
    const double clipY = pt.x * static_cast<double>(vp.m[1]) + pt.y * static_cast<double>(vp.m[5]) +
                         pt.z * static_cast<double>(vp.m[9]) + static_cast<double>(vp.m[13]);
    const double clipZ = pt.x * static_cast<double>(vp.m[2]) + pt.y * static_cast<double>(vp.m[6]) +
                         pt.z * static_cast<double>(vp.m[10]) + static_cast<double>(vp.m[14]);
    const double clipW = pt.x * static_cast<double>(vp.m[3]) + pt.y * static_cast<double>(vp.m[7]) +
                         pt.z * static_cast<double>(vp.m[11]) + static_cast<double>(vp.m[15]);
    ProjectedPoint out{};
    out.clipW = clipW;
    if (std::abs(clipW) > 1e-12) {
        out.ndcX = clipX / clipW;
        out.ndcY = clipY / clipW;
        out.ndcZ = clipZ / clipW;
    }
    return out;
}

} // namespace vrr::core
