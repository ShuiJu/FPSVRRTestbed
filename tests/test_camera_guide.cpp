#include "TestHarness.hpp"
#include "vrr/core/CameraGuide.hpp"

#include <cmath>

using namespace vrr::core;

namespace {
bool Near(double a, double b, double tol = 1e-6) {
    return std::abs(a - b) <= tol;
}
} // namespace

VRR_TEST(camera_guide, NativeAndUltrawideAspectLayouts) {
    // 16:9 native 1920x1080
    const auto g169 = ComputeCameraGuideLayout(1920.0, 1080.0, true, 1.0);
    VRR_CHECK(g169.valid);
    VRR_CHECK(Near(g169.frame.left, 0.0) && Near(g169.frame.top, 0.0));
    VRR_CHECK(Near(g169.frame.right, 1920.0) && Near(g169.frame.bottom, 1080.0));
    VRR_CHECK(Near(g169.primaryX[0], 640.0) && Near(g169.primaryX[1], 1280.0));
    VRR_CHECK(Near(g169.primaryY[0], 360.0) && Near(g169.primaryY[1], 720.0));
    VRR_CHECK(Near(g169.middleRight.left, 1280.0) && Near(g169.middleRight.right, 1920.0));
    VRR_CHECK(Near(g169.middleRight.top, 360.0) && Near(g169.middleRight.bottom, 720.0));
    VRR_CHECK(Near(g169.subX[0], 1920.0 * 7.0 / 9.0) && Near(g169.subX[1], 1920.0 * 8.0 / 9.0));
    VRR_CHECK(Near(g169.subY[0], 1080.0 * 4.0 / 9.0) && Near(g169.subY[1], 1080.0 * 5.0 / 9.0));

    // 16:10 2560x1600 landscape -> full width, letterboxed 2560x1440
    const auto g1610 = ComputeCameraGuideLayout(2560.0, 1600.0, true, 1.0);
    VRR_CHECK(Near(g1610.frame.Width(), 2560.0) && Near(g1610.frame.Height(), 1440.0));
    VRR_CHECK(Near(g1610.frame.top, 80.0) && Near(g1610.frame.bottom, 1520.0));

    // 21:9 3440x1440 landscape -> full height, pillarboxed 2560x1440
    const auto g219 = ComputeCameraGuideLayout(3440.0, 1440.0, true, 1.0);
    VRR_CHECK(Near(g219.frame.Width(), 2560.0) && Near(g219.frame.Height(), 1440.0));
    VRR_CHECK(Near(g219.frame.left, 440.0) && Near(g219.frame.right, 3000.0));

    // Portrait 9:21 (1080x2520) -> vertical 9:16 frame 1080x1920
    const auto p921 = ComputeCameraGuideLayout(1080.0, 2520.0, false, 1.0);
    VRR_CHECK(Near(p921.frame.Width(), 1080.0) && Near(p921.frame.Height(), 1920.0));
    VRR_CHECK(Near(p921.frame.top, 300.0) && Near(p921.frame.bottom, 2220.0));
    VRR_CHECK(Near(p921.middleRight.left, 720.0) && Near(p921.middleRight.right, 1080.0));
    VRR_CHECK(Near(p921.middleRight.top, 940.0) && Near(p921.middleRight.bottom, 1580.0));

    // Portrait 10:16 (1600x2560) -> full height 2560, pillarboxed 1440x2560
    const auto p1016 = ComputeCameraGuideLayout(1600.0, 2560.0, false, 1.0);
    VRR_CHECK(Near(p1016.frame.Width(), 1440.0) && Near(p1016.frame.Height(), 2560.0));
    VRR_CHECK(Near(p1016.frame.left, 80.0) && Near(p1016.frame.right, 1520.0));
}

VRR_TEST(camera_guide, ImmuneToNonNativeGpuStretch) {
    // 1440x1080 stretched to 16:9 monitor => pixelAspect = 4/3 => full frame physically 16:9
    const double par43 = 4.0 / 3.0;
    const auto stretched43 = ComputeCameraGuideLayout(1440.0, 1080.0, true, par43);
    VRR_CHECK(stretched43.valid);
    const double outerPhysAspect = (stretched43.frame.Width() * par43) / stretched43.frame.Height();
    const double mrPhysAspect = (stretched43.middleRight.Width() * par43) / stretched43.middleRight.Height();
    VRR_CHECK(Near(outerPhysAspect, 16.0 / 9.0));
    VRR_CHECK(Near(mrPhysAspect, 16.0 / 9.0));
    VRR_CHECK(Near(stretched43.frame.left, 0.0) && Near(stretched43.frame.right, 1440.0));

    // 1920x1080 stretched onto 3440x1440 monitor => physical width = 2560/3440 of viewport
    const double parUltrawide = (3440.0 / 1440.0) / (1920.0 / 1080.0);
    const auto stretchedUw = ComputeCameraGuideLayout(1920.0, 1080.0, true, parUltrawide);
    const double uwPhysAspect = (stretchedUw.frame.Width() * parUltrawide) / stretchedUw.frame.Height();
    VRR_CHECK(Near(uwPhysAspect, 16.0 / 9.0));
    VRR_CHECK(Near(stretchedUw.frame.Width() / 1920.0, 2560.0 / 3440.0));

    // Non-stretched 4:3 window on landscape 16:9 monitor => letterboxed 1440x810
    const auto win43 = ComputeCameraGuideLayout(1440.0, 1080.0, true, 1.0);
    VRR_CHECK(Near(win43.frame.Width(), 1440.0) && Near(win43.frame.Height(), 810.0));
    VRR_CHECK(Near(win43.frame.top, 135.0) && Near(win43.frame.bottom, 945.0));
}

VRR_TEST(camera_guide, QuadOrderAndBoundsAreExact) {
    std::array<GuideQuad, kCameraGuideQuadCount> quads{};
    const auto count = BuildCameraGuideQuads(1920.0, 1080.0, true, 1.0, quads);
    VRR_CHECK(count == 24);
    for (std::size_t i = 0; i < 12; ++i) {
        VRR_CHECK(quads[i].color[0] == 0.0f && quads[i].color[1] == 0.0f && quads[i].color[2] == 0.0f);
    }
    for (std::size_t i = 12; i < 16; ++i) {
        VRR_CHECK(quads[i].color[0] == 1.0f && quads[i].color[1] > 0.8f && quads[i].color[2] < 0.2f);
        VRR_CHECK(quads[i].x0 >= 1280.0f && quads[i].x1 <= 1920.0f);
        VRR_CHECK(quads[i].y0 >= 360.0f && quads[i].y1 <= 720.0f);
    }
    for (std::size_t i = 16; i < 20; ++i) {
        VRR_CHECK(quads[i].color[0] < 0.3f && quads[i].color[1] > 0.9f && quads[i].color[2] == 1.0f);
    }
    for (std::size_t i = 20; i < 24; ++i) {
        VRR_CHECK(quads[i].color[0] == 1.0f && quads[i].color[1] == 1.0f && quads[i].color[2] == 1.0f);
        VRR_CHECK(quads[i].x0 >= 0.0f && quads[i].x1 <= 1920.0f);
        VRR_CHECK(quads[i].y0 >= 0.0f && quads[i].y1 <= 1080.0f);
    }
    VRR_CHECK(BuildCameraGuideQuads(0.0, 1080.0, true, 1.0, quads) == 0);
}
