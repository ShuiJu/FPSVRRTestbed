package com.vrr.mobile.core

import org.junit.Assert.assertEquals
import org.junit.Test
import kotlin.math.PI
import kotlin.math.atan

class SceneMathTest {
    @Test
    fun verticalFieldOfViewStaysLockedAcrossAspects() {
        for (aspect in listOf(16.0 / 9.0, 20.0 / 9.0, 16.0 / 10.0, 4.0 / 3.0, 9.0 / 20.0)) {
            val projection = SceneMath.projection(aspect)
            assertEquals(73.73979529, 2.0 * atan(1.0 / projection[5]) * 180.0 / PI, 1e-8)
            assertEquals(SceneMath.horizontalFovDeg(aspect), 2.0 * atan(1.0 / projection[0]) * 180.0 / PI, 1e-12)
        }
        assertEquals(90.0, SceneMath.horizontalFovDeg(4.0 / 3.0), 1e-12)
    }

    @Test
    fun glesProjectionMapsNearAndFarToSignedNdc() {
        val p = SceneMath.projection(16.0 / 9.0)
        fun depth(z: Double) = (p[10] * z + p[14]) / (p[11] * z)
        assertEquals(-1.0, depth(0.05), 1e-12)
        assertEquals(1.0, depth(200.0), 1e-12)
    }

    @Test
    fun perfectLockProjectsTheMovingHeadOntoTheCenter() {
        val vp = FloatArray(16)
        for (aspect in listOf(9.0 / 20.0, 4.0 / 3.0, 20.0 / 9.0)) {
            val projection = SceneMath.projection(aspect)
            for (time in listOf(0.0, 0.125, PI / 2.20, 2.75, 12.5, 7200.125)) {
                val head = SceneMath.nearMoving(time)
                val camera = SceneMath.camera(SceneMode.NEAR_TARGET_LOCK, head)
                SceneMath.viewProjection(projection, camera, vp)
                fun clip(row: Int) = vp[row] * head.x + vp[row + 4] * head.y + vp[row + 8] * head.z + vp[row + 12]
                assertEquals(0.0, clip(0) / clip(3), 1e-7)
                assertEquals(0.0, clip(1) / clip(3), 1e-7)
            }
        }
    }

    @Test
    fun centeredCameraKeepsEyeAndAnglesFixed() {
        val camera = SceneMath.camera(SceneMode.CENTER_LOCK, SceneMath.nearMoving(1.35))
        assertEquals(0.0, camera.yawDeg, 0.0)
        assertEquals(0.0, camera.pitchDeg, 0.0)
        assertEquals(-1.65, camera.view[13], 0.0)
        assertEquals(1.0, camera.view[10], 0.0)
    }

    @Test
    fun bothTrajectoriesStartAtLeftmostPointAndReachRightmostPoint() {
        assertEquals(0.2, SceneMath.nearMoving(0.0).x, 1e-12)
        assertEquals(0.2, SceneMath.midMoving(0.0).x, 1e-12)
        assertEquals(3.2, SceneMath.nearMoving(PI / 2.20).x, 1e-12)
        assertEquals(3.2, SceneMath.midMoving(PI / 2.70).x, 1e-12)
        assertEquals(Point3(-1.7, 1.55, 5.0), SceneMath.nearStatic)
        assertEquals(Point3(-1.7, 1.60, 14.60), SceneMath.midStatic)
    }
}
