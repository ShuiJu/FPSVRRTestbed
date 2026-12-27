package com.vrr.mobile.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class CameraGuideTest {
    @Test
    fun xperiaPortraitAndLandscapeFollowDisplayLongSide() {
        val portrait = CameraGuide.compute(1080.0, 2520.0, displayLandscape = false)
        assertTrue(portrait.valid)
        assertEquals(1080.0, portrait.frame.width, 1e-6)
        assertEquals(1920.0, portrait.frame.height, 1e-6)
        assertEquals(300.0, portrait.frame.top, 1e-6)
        assertEquals(2220.0, portrait.frame.bottom, 1e-6)
        assertEquals(720.0, portrait.middleRight.left, 1e-6)
        assertEquals(1080.0, portrait.middleRight.right, 1e-6)
        assertEquals(940.0, portrait.middleRight.top, 1e-6)
        assertEquals(1580.0, portrait.middleRight.bottom, 1e-6)
        assertEquals(840.0, portrait.subX[0], 1e-6)
        assertEquals(960.0, portrait.subX[1], 1e-6)
        assertEquals(940.0 + 640.0 / 3.0, portrait.subY[0], 1e-6)
        assertEquals(940.0 + 1280.0 / 3.0, portrait.subY[1], 1e-6)

        val landscape = CameraGuide.compute(2520.0, 1080.0, displayLandscape = true)
        assertTrue(landscape.valid)
        assertEquals(1920.0, landscape.frame.width, 1e-6)
        assertEquals(1080.0, landscape.frame.height, 1e-6)
        assertEquals(300.0, landscape.frame.left, 1e-6)
        assertEquals(2220.0, landscape.frame.right, 1e-6)
        assertEquals(1580.0, landscape.middleRight.left, 1e-6)
        assertEquals(2220.0, landscape.middleRight.right, 1e-6)
        assertEquals(360.0, landscape.middleRight.top, 1e-6)
        assertEquals(720.0, landscape.middleRight.bottom, 1e-6)
        assertEquals(1580.0 + 640.0 / 3.0, landscape.subX[0], 1e-6)
        assertEquals(1580.0 + 1280.0 / 3.0, landscape.subX[1], 1e-6)
        assertEquals(480.0, landscape.subY[0], 1e-6)
        assertEquals(600.0, landscape.subY[1], 1e-6)
    }

    @Test
    fun tablet16By10MaintainsExact16By9Frame() {
        val portrait = CameraGuide.compute(1600.0, 2560.0, displayLandscape = false)
        assertEquals(1440.0, portrait.frame.width, 1e-6)
        assertEquals(2560.0, portrait.frame.height, 1e-6)
        assertEquals(80.0, portrait.frame.left, 1e-6)
        assertEquals(1520.0, portrait.frame.right, 1e-6)

        val landscape = CameraGuide.compute(2560.0, 1600.0, displayLandscape = true)
        assertEquals(2560.0, landscape.frame.width, 1e-6)
        assertEquals(1440.0, landscape.frame.height, 1e-6)
        assertEquals(80.0, landscape.frame.top, 1e-6)
        assertEquals(1520.0, landscape.frame.bottom, 1e-6)
    }

    @Test
    fun stretchedPixelAspectPreservesPhysicalRatio() {
        val par = 4.0 / 3.0
        val layout = CameraGuide.compute(1440.0, 1080.0, displayLandscape = true, pixelAspect = par)
        val outerPhys = (layout.frame.width * par) / layout.frame.height
        val mrPhys = (layout.middleRight.width * par) / layout.middleRight.height
        assertEquals(16.0 / 9.0, outerPhys, 1e-6)
        assertEquals(16.0 / 9.0, mrPhys, 1e-6)
    }

    @Test
    fun buildQuadsOrdersDarkBackingBeforeBrightCoresAndHandlesInvalidSize() {
        val quads = CameraGuide.buildQuads(1920.0, 1080.0, displayLandscape = true)
        assertEquals(24, quads.size)
        for (i in 0 until 12) {
            assertEquals(0f, quads[i].r, 0f)
            assertEquals(0f, quads[i].g, 0f)
            assertEquals(0f, quads[i].b, 0f)
        }
        for (i in 12 until 16) {
            assertEquals(1f, quads[i].r, 0f)
            assertTrue(quads[i].g > 0.8f && quads[i].b < 0.2f)
            assertTrue(quads[i].x0 >= 1280f && quads[i].x1 <= 1920f)
            assertTrue(quads[i].y0 >= 360f && quads[i].y1 <= 720f)
        }
        for (i in 16 until 20) {
            assertTrue(quads[i].r < 0.3f && quads[i].g > 0.9f && quads[i].b == 1f)
        }
        for (i in 20 until 24) {
            assertEquals(1f, quads[i].r, 0f)
            assertEquals(1f, quads[i].g, 0f)
            assertEquals(1f, quads[i].b, 0f)
            assertTrue(quads[i].x0 >= 0f && quads[i].x1 <= 1920f)
            assertTrue(quads[i].y0 >= 0f && quads[i].y1 <= 1080f)
        }
        assertFalse(CameraGuide.compute(0.0, 1080.0, true).valid)
        assertTrue(CameraGuide.buildQuads(-1.0, 1080.0, true).isEmpty())
    }
}
