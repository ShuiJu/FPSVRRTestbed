package com.vrr.mobile.core

import java.math.BigDecimal
import java.math.RoundingMode
import kotlin.math.abs

class FrameRateCatalog(val maxHz: Double) {
    val options: List<Double> = buildList {
        addAll(listOf(30.0, 60.0, 90.0, 120.0))
        for (rate in listOf(maxHz, maxHz / 2.0, maxHz / 4.0)) {
            if (none { abs(it - rate) <= TOLERANCE_HZ }) add(rate)
        }
    }.sortedDescending()

    fun defaultOptionIndex(): Int = closestOptionIndex(maxHz)

    fun closestOptionIndex(rate: Double): Int = options.indices.minBy { abs(options[it] - rate) }

    companion object {
        const val TOLERANCE_HZ = 0.5

        fun formatNumber(rate: Double): String =
            BigDecimal.valueOf(rate).setScale(2, RoundingMode.HALF_UP).stripTrailingZeros().toPlainString()

        fun formatHz(rate: Double): String = "${formatNumber(rate)} Hz"
    }
}
