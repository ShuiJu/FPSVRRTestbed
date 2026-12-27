package com.vrr.mobile.core

import kotlin.math.PI
import kotlin.math.atan
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.sin
import kotlin.math.sqrt

data class Point3(val x: Double, val y: Double, val z: Double) {
    operator fun minus(other: Point3) = Point3(x - other.x, y - other.y, z - other.z)
    fun dot(other: Point3): Double = x * other.x + y * other.y + z * other.z
    fun cross(other: Point3) = Point3(
        y * other.z - z * other.y,
        z * other.x - x * other.z,
        x * other.y - y * other.x,
    )
    fun normalized(): Point3 {
        val length = sqrt(dot(this))
        require(length > 0.0)
        return Point3(x / length, y / length, z / length)
    }
}

object SceneMath {
    const val EYE_Y = 1.65
    const val TAN_HALF_V = 0.75
    const val NEAR_Z = 0.05
    const val FAR_Z = 200.0
    val VERTICAL_FOV_DEG = 2.0 * atan(TAN_HALF_V) * 180.0 / PI

    val eye = Point3(0.0, EYE_Y, 0.0)
    val nearStatic = Point3(-1.7, 1.55, 5.00)
    val midStatic = Point3(-1.7, 1.60, 14.60)
    private val centerCamera = computeCameraLookAt(eye, Point3(0.0, EYE_Y, 1.0))

    data class Camera(val yawDeg: Double, val pitchDeg: Double, val view: DoubleArray)

    fun nearMoving(t: Double) = Point3(1.7 + 1.5 * sin(2.20 * t - PI / 2.0), 1.55, 4.95)
    fun midMoving(t: Double) = Point3(1.7 + 1.5 * sin(2.70 * t - PI / 2.0), 1.60, 14.55)
    fun agentScale(head: Point3, meshHeadCenterY: Double): Double = head.y / meshHeadCenterY
    fun horizontalFovDeg(aspect: Double): Double = 2.0 * atan(aspect * TAN_HALF_V) * 180.0 / PI

    fun camera(mode: SceneMode, nearHead: Point3): Camera = when (mode) {
        SceneMode.CENTER_LOCK -> centerCamera
        SceneMode.NEAR_TARGET_LOCK -> computeCameraLookAt(eye, nearHead)
    }

    fun computeCameraLookAt(eye: Point3, target: Point3): Camera {
        val f = (target - eye).normalized()
        val horizontal = hypot(f.x, f.z)
        val r = if (horizontal > 0.0) {
            Point3(f.z / horizontal, 0.0, -f.x / horizontal)
        } else {
            Point3(1.0, 0.0, 0.0)
        }
        val u = f.cross(r)
        return Camera(
            atan2(f.x, f.z) * 180.0 / PI,
            atan2(f.y, horizontal) * 180.0 / PI,
            doubleArrayOf(
                r.x, u.x, f.x, 0.0,
                r.y, u.y, f.y, 0.0,
                r.z, u.z, f.z, 0.0,
                -eye.dot(r), -eye.dot(u), -eye.dot(f), 1.0,
            ),
        )
    }

    fun projection(aspect: Double) = DoubleArray(16).apply {
        this[0] = 1.0 / (aspect * TAN_HALF_V)
        this[5] = 1.0 / TAN_HALF_V
        this[10] = (FAR_Z + NEAR_Z) / (FAR_Z - NEAR_Z)
        this[11] = 1.0
        this[14] = -2.0 * NEAR_Z * FAR_Z / (FAR_Z - NEAR_Z)
    }

    fun viewProjection(projection: DoubleArray, camera: Camera, out: FloatArray) {
        val view = camera.view
        for (column in 0..3) {
            for (row in 0..3) {
                var sum = 0.0
                for (k in 0..3) {
                    sum += projection[k * 4 + row] * view[column * 4 + k]
                }
                out[column * 4 + row] = sum.toFloat()
            }
        }
    }
}
