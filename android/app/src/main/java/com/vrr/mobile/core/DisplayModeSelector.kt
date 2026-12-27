package com.vrr.mobile.core

import kotlin.math.abs
import kotlin.math.roundToInt

data class DisplayModeInfo(val modeId: Int, val width: Int, val height: Int, val refreshHz: Double)

object DisplayModeSelector {
    fun sameResolution(active: DisplayModeInfo, supported: List<DisplayModeInfo>): List<DisplayModeInfo> {
        val shortSide = minOf(active.width, active.height)
        val longSide = maxOf(active.width, active.height)
        return supported.filter {
            minOf(it.width, it.height) == shortSide && maxOf(it.width, it.height) == longSide
        }.ifEmpty { listOf(active) }
    }

    fun select(active: DisplayModeInfo, supported: List<DisplayModeInfo>, targetFps: Double): DisplayModeInfo {
        val modes = sameResolution(active, supported).sortedBy { it.refreshHz }
        val closest = modes.minBy { abs(it.refreshHz - targetFps) }
        if (abs(closest.refreshHz - targetFps) <= FrameRateCatalog.TOLERANCE_HZ) return closest

        val multiple = modes.firstOrNull {
            val divisor = (it.refreshHz / targetFps).roundToInt()
            divisor >= 2 && abs(it.refreshHz - divisor * targetFps) <= FrameRateCatalog.TOLERANCE_HZ
        }
        return multiple ?: modes.last()
    }
}
