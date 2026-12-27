package com.vrr.mobile.core

import kotlin.math.max
import kotlin.math.min
import kotlin.math.round

data class GuideRect(val left: Double, val top: Double, val right: Double, val bottom: Double) {
    val width: Double get() = right - left
    val height: Double get() = bottom - top
}

data class CameraGuideLayout(
    val valid: Boolean,
    val displayLandscape: Boolean,
    val pixelAspect: Double,
    val scale: Double,
    val frame: GuideRect,
    val primaryX: DoubleArray,
    val primaryY: DoubleArray,
    val middleRight: GuideRect,
    val subX: DoubleArray,
    val subY: DoubleArray,
)

data class GuideQuad(
    val x0: Float,
    val y0: Float,
    val x1: Float,
    val y1: Float,
    val r: Float,
    val g: Float,
    val b: Float,
    val a: Float,
)

object CameraGuide {
    const val QUAD_COUNT = 24

    fun compute(
        viewportW: Double,
        viewportH: Double,
        displayLandscape: Boolean,
        pixelAspect: Double = 1.0,
    ): CameraGuideLayout {
        if (!(viewportW > 0.0 && viewportH > 0.0 && viewportW.isFinite() && viewportH.isFinite())) {
            val empty = GuideRect(0.0, 0.0, 0.0, 0.0)
            return CameraGuideLayout(
                valid = false,
                displayLandscape = displayLandscape,
                pixelAspect = 1.0,
                scale = 1.0,
                frame = empty,
                primaryX = DoubleArray(0),
                primaryY = DoubleArray(0),
                middleRight = empty,
                subX = DoubleArray(0),
                subY = DoubleArray(0),
            )
        }
        val par = if (pixelAspect > 0.0 && pixelAspect.isFinite()) pixelAspect else 1.0
        val targetAspect = if (displayLandscape) 16.0 / 9.0 else 9.0 / 16.0
        val viewportPhysAspect = (viewportW * par) / viewportH

        val rawW: Double
        val rawH: Double
        if (viewportPhysAspect >= targetAspect) {
            rawH = viewportH
            rawW = (viewportH * targetAspect) / par
        } else {
            rawW = viewportW
            rawH = (viewportW * par) / targetAspect
        }
        val frameW = min(rawW, viewportW)
        val frameH = min(rawH, viewportH)
        val left = (viewportW - frameW) * 0.5
        val top = (viewportH - frameH) * 0.5
        val right = left + frameW
        val bottom = top + frameH
        val primaryX = doubleArrayOf(left + frameW / 3.0, left + frameW * 2.0 / 3.0)
        val primaryY = doubleArrayOf(top + frameH / 3.0, top + frameH * 2.0 / 3.0)
        val middleRight = GuideRect(primaryX[1], primaryY[0], right, primaryY[1])
        val subW = middleRight.width
        val subH = middleRight.height
        val subX = doubleArrayOf(middleRight.left + subW / 3.0, middleRight.left + subW * 2.0 / 3.0)
        val subY = doubleArrayOf(middleRight.top + subH / 3.0, middleRight.top + subH * 2.0 / 3.0)
        val scale = max(1.0, round(min(viewportW * par, viewportH) / 1080.0))

        return CameraGuideLayout(
            valid = true,
            displayLandscape = displayLandscape,
            pixelAspect = par,
            scale = scale,
            frame = GuideRect(left, top, right, bottom),
            primaryX = primaryX,
            primaryY = primaryY,
            middleRight = middleRight,
            subX = subX,
            subY = subY,
        )
    }

    fun buildQuads(
        viewportW: Double,
        viewportH: Double,
        displayLandscape: Boolean,
        pixelAspect: Double = 1.0,
    ): List<GuideQuad> {
        val layout = compute(viewportW, viewportH, displayLandscape, pixelAspect)
        if (!layout.valid) return emptyList()

        val s = layout.scale
        val par = layout.pixelAspect
        fun vx(px: Double) = max(1.0, px * s / par)
        fun hy(px: Double) = max(1.0, px * s)

        val quads = ArrayList<GuideQuad>(QUAD_COUNT)
        fun emit(x0: Double, y0: Double, x1: Double, y1: Double, r: Float, g: Float, b: Float) {
            quads += GuideQuad(x0.toFloat(), y0.toFloat(), x1.toFloat(), y1.toFloat(), r, g, b, 1f)
        }
        fun emitV(cx: Double, halfW: Double, bounds: GuideRect, r: Float, g: Float, b: Float) {
            emit(max(bounds.left, cx - halfW), bounds.top, min(bounds.right, cx + halfW), bounds.bottom, r, g, b)
        }
        fun emitH(cy: Double, halfH: Double, bounds: GuideRect, r: Float, g: Float, b: Float) {
            emit(bounds.left, max(bounds.top, cy - halfH), bounds.right, min(bounds.bottom, cy + halfH), r, g, b)
        }

        val f = layout.frame
        val mr = layout.middleRight
        val outerBackV = min(f.width * 0.5, vx(4.0))
        val outerBackH = min(f.height * 0.5, hy(4.0))
        val outerCoreV = min(outerBackV, vx(2.0))
        val outerCoreH = min(outerBackH, hy(2.0))
        val outerInsetV = (outerBackV - outerCoreV) * 0.5
        val outerInsetH = (outerBackH - outerCoreH) * 0.5

        val primBackV = vx(4.0) * 0.5
        val primBackH = hy(4.0) * 0.5
        val primCoreV = vx(2.0) * 0.5
        val primCoreH = hy(2.0) * 0.5

        val subBackV = vx(3.0) * 0.5
        val subBackH = hy(3.0) * 0.5
        val subCoreV = vx(1.0) * 0.5
        val subCoreH = hy(1.0) * 0.5

        // 1. All 12 black backing quads first for clean intersections.
        emit(f.left, f.top, f.left + outerBackV, f.bottom, 0f, 0f, 0f)
        emit(f.right - outerBackV, f.top, f.right, f.bottom, 0f, 0f, 0f)
        emit(f.left, f.top, f.right, f.top + outerBackH, 0f, 0f, 0f)
        emit(f.left, f.bottom - outerBackH, f.right, f.bottom, 0f, 0f, 0f)
        for (x in layout.primaryX) emitV(x, primBackV, f, 0f, 0f, 0f)
        for (y in layout.primaryY) emitH(y, primBackH, f, 0f, 0f, 0f)
        for (x in layout.subX) emitV(x, subBackV, mr, 0f, 0f, 0f)
        for (y in layout.subY) emitH(y, subBackH, mr, 0f, 0f, 0f)

        // 2. Nested middle-right 3x3 gold cores (4 quads).
        for (x in layout.subX) emitV(x, subCoreV, mr, 1f, 0.84f, 0.14f)
        for (y in layout.subY) emitH(y, subCoreH, mr, 1f, 0.84f, 0.14f)

        // 3. Primary 3x3 cyan cores (4 quads).
        for (x in layout.primaryX) emitV(x, primCoreV, f, 0.20f, 0.94f, 1f)
        for (y in layout.primaryY) emitH(y, primCoreH, f, 0.20f, 0.94f, 1f)

        // 4. Outer 16:9 white border cores (4 quads, inset inside exact frame bounds).
        emit(f.left + outerInsetV, f.top + outerInsetH, f.left + outerInsetV + outerCoreV, f.bottom - outerInsetH, 1f, 1f, 1f)
        emit(f.right - outerInsetV - outerCoreV, f.top + outerInsetH, f.right - outerInsetV, f.bottom - outerInsetH, 1f, 1f, 1f)
        emit(f.left + outerInsetV, f.top + outerInsetH, f.right - outerInsetV, f.top + outerInsetH + outerCoreH, 1f, 1f, 1f)
        emit(f.left + outerInsetV, f.bottom - outerInsetH - outerCoreH, f.right - outerInsetV, f.bottom - outerInsetH, 1f, 1f, 1f)

        return quads
    }
}
