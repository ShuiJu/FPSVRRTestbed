#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace vrr::core {

struct GuideRect {
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;

    double Width() const { return right - left; }
    double Height() const { return bottom - top; }
};

struct CameraGuideLayout {
    bool valid = false;
    bool displayLandscape = true;
    double pixelAspect = 1.0;
    double scale = 1.0;
    GuideRect frame{};
    std::array<double, 2> primaryX{};
    std::array<double, 2> primaryY{};
    GuideRect middleRight{};
    std::array<double, 2> subX{};
    std::array<double, 2> subY{};
};

struct GuideQuad {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    float color[4]{};
};

inline constexpr std::size_t kCameraGuideQuadCount = 24;

inline CameraGuideLayout ComputeCameraGuideLayout(double viewportW, double viewportH, bool displayLandscape,
                                                  double pixelAspect = 1.0) {
    CameraGuideLayout out{};
    if (!(viewportW > 0.0 && viewportH > 0.0 && std::isfinite(viewportW) && std::isfinite(viewportH))) {
        return out;
    }
    const double par = (pixelAspect > 0.0 && std::isfinite(pixelAspect)) ? pixelAspect : 1.0;
    const double targetAspect = displayLandscape ? (16.0 / 9.0) : (9.0 / 16.0);
    const double viewportPhysAspect = (viewportW * par) / viewportH;

    double frameW = 0.0;
    double frameH = 0.0;
    if (viewportPhysAspect >= targetAspect) {
        frameH = viewportH;
        frameW = (viewportH * targetAspect) / par;
    } else {
        frameW = viewportW;
        frameH = (viewportW * par) / targetAspect;
    }
    frameW = std::min(frameW, viewportW);
    frameH = std::min(frameH, viewportH);

    const double left = (viewportW - frameW) * 0.5;
    const double top = (viewportH - frameH) * 0.5;
    const double right = left + frameW;
    const double bottom = top + frameH;

    out.valid = true;
    out.displayLandscape = displayLandscape;
    out.pixelAspect = par;
    out.scale = std::max(1.0, std::round(std::min(viewportW * par, viewportH) / 1080.0));
    out.frame = {left, top, right, bottom};
    out.primaryX = {left + frameW / 3.0, left + frameW * 2.0 / 3.0};
    out.primaryY = {top + frameH / 3.0, top + frameH * 2.0 / 3.0};
    out.middleRight = {out.primaryX[1], out.primaryY[0], right, out.primaryY[1]};

    const double subW = out.middleRight.Width();
    const double subH = out.middleRight.Height();
    out.subX = {out.middleRight.left + subW / 3.0, out.middleRight.left + subW * 2.0 / 3.0};
    out.subY = {out.middleRight.top + subH / 3.0, out.middleRight.top + subH * 2.0 / 3.0};
    return out;
}

inline std::size_t BuildCameraGuideQuads(double viewportW, double viewportH, bool displayLandscape,
                                         double pixelAspect,
                                         std::array<GuideQuad, kCameraGuideQuadCount>& outQuads) {
    const CameraGuideLayout layout = ComputeCameraGuideLayout(viewportW, viewportH, displayLandscape, pixelAspect);
    if (!layout.valid) return 0;

    const double s = layout.scale;
    const double par = layout.pixelAspect;
    const auto vx = [s, par](double px) { return std::max(1.0, px * s / par); };
    const auto hy = [s](double px) { return std::max(1.0, px * s); };

    std::size_t idx = 0;
    const auto emit = [&](double x0, double y0, double x1, double y1, const float rgba[4]) {
        GuideQuad& q = outQuads[idx++];
        q.x0 = static_cast<float>(x0);
        q.y0 = static_cast<float>(y0);
        q.x1 = static_cast<float>(x1);
        q.y1 = static_cast<float>(y1);
        q.color[0] = rgba[0];
        q.color[1] = rgba[1];
        q.color[2] = rgba[2];
        q.color[3] = rgba[3];
    };

    const auto& f = layout.frame;
    const auto& mr = layout.middleRight;
    constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    constexpr float kGold[4] = {1.0f, 0.84f, 0.14f, 1.0f};
    constexpr float kCyan[4] = {0.20f, 0.94f, 1.0f, 1.0f};
    constexpr float kWhite[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    const double outerBackV = std::min(f.Width() * 0.5, vx(4.0));
    const double outerBackH = std::min(f.Height() * 0.5, hy(4.0));
    const double outerCoreV = std::min(outerBackV, vx(2.0));
    const double outerCoreH = std::min(outerBackH, hy(2.0));
    const double outerInsetV = (outerBackV - outerCoreV) * 0.5;
    const double outerInsetH = (outerBackH - outerCoreH) * 0.5;

    const double primBackV = vx(4.0) * 0.5;
    const double primBackH = hy(4.0) * 0.5;
    const double primCoreV = vx(2.0) * 0.5;
    const double primCoreH = hy(2.0) * 0.5;

    const double subBackV = vx(3.0) * 0.5;
    const double subBackH = hy(3.0) * 0.5;
    const double subCoreV = vx(1.0) * 0.5;
    const double subCoreH = hy(1.0) * 0.5;

    const auto emitV = [&](double cx, double halfW, const GuideRect& bounds, const float rgba[4]) {
        emit(std::max(bounds.left, cx - halfW), bounds.top,
             std::min(bounds.right, cx + halfW), bounds.bottom, rgba);
    };
    const auto emitH = [&](double cy, double halfH, const GuideRect& bounds, const float rgba[4]) {
        emit(bounds.left, std::max(bounds.top, cy - halfH),
             bounds.right, std::min(bounds.bottom, cy + halfH), rgba);
    };

    // 1. All 12 black backing quads first for clean intersections.
    emit(f.left, f.top, f.left + outerBackV, f.bottom, kBlack);
    emit(f.right - outerBackV, f.top, f.right, f.bottom, kBlack);
    emit(f.left, f.top, f.right, f.top + outerBackH, kBlack);
    emit(f.left, f.bottom - outerBackH, f.right, f.bottom, kBlack);

    for (double x : layout.primaryX) emitV(x, primBackV, f, kBlack);
    for (double y : layout.primaryY) emitH(y, primBackH, f, kBlack);

    for (double x : layout.subX) emitV(x, subBackV, mr, kBlack);
    for (double y : layout.subY) emitH(y, subBackH, mr, kBlack);

    // 2. Nested middle-right 3x3 gold cores (4 quads).
    for (double x : layout.subX) emitV(x, subCoreV, mr, kGold);
    for (double y : layout.subY) emitH(y, subCoreH, mr, kGold);

    // 3. Primary 3x3 cyan cores (4 quads).
    for (double x : layout.primaryX) emitV(x, primCoreV, f, kCyan);
    for (double y : layout.primaryY) emitH(y, primCoreH, f, kCyan);

    // 4. Outer 16:9 white border cores (4 quads, inset inside exact frame bounds).
    emit(f.left + outerInsetV, f.top + outerInsetH,
         f.left + outerInsetV + outerCoreV, f.bottom - outerInsetH, kWhite);
    emit(f.right - outerInsetV - outerCoreV, f.top + outerInsetH,
         f.right - outerInsetV, f.bottom - outerInsetH, kWhite);
    emit(f.left + outerInsetV, f.top + outerInsetH,
         f.right - outerInsetV, f.top + outerInsetH + outerCoreH, kWhite);
    emit(f.left + outerInsetV, f.bottom - outerInsetH - outerCoreH,
         f.right - outerInsetV, f.bottom - outerInsetH, kWhite);

    return idx;
}

} // namespace vrr::core
