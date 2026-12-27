package com.vrr.mobile.core

import org.junit.Assert.assertEquals
import org.junit.Test

class DisplayModeSelectorTest {
    private val hz30 = DisplayModeInfo(1, 1080, 2400, 30.0)
    private val hz60 = DisplayModeInfo(2, 2400, 1080, 60.0)
    private val hz90 = DisplayModeInfo(3, 1080, 2400, 90.0)
    private val hz120 = DisplayModeInfo(4, 1080, 2400, 120.00001)
    private val hz165 = DisplayModeInfo(5, 1080, 2400, 165.0)
    private val otherResolution = DisplayModeInfo(6, 720, 1600, 240.0)

    @Test
    fun resolutionComparisonIgnoresOrientationAndExcludesOtherSizes() {
        val modes = listOf(hz30, hz60, otherResolution)
        assertEquals(listOf(hz30, hz60), DisplayModeSelector.sameResolution(hz30, modes))
        assertEquals(listOf(hz30, hz60), DisplayModeSelector.sameResolution(hz60, modes))
        assertEquals(listOf(hz60), DisplayModeSelector.sameResolution(hz60, listOf(otherResolution)))
    }

    @Test
    fun exactMatchUsesTolerance() {
        assertEquals(hz120, DisplayModeSelector.select(hz60, listOf(hz60, hz120, hz165), 120.0))
        assertEquals(hz60, DisplayModeSelector.select(hz60, listOf(hz60, hz120), 59.5))
    }

    @Test
    fun integerMultipleChoosesLowestMatchingPanelMode() {
        val hz180 = DisplayModeInfo(7, 1080, 2400, 180.0)
        assertEquals(hz90, DisplayModeSelector.select(hz60, listOf(hz180, hz120, hz90, hz60), 45.0))
        assertEquals(hz165, DisplayModeSelector.select(hz60, listOf(hz60, hz120, hz165), 41.25))
    }

    @Test
    fun highestSameResolutionWinsWhenNoExactMatchOrMultipleExists() {
        assertEquals(hz120, DisplayModeSelector.select(hz60, listOf(hz30, hz60, hz120, otherResolution), 90.0))
        assertEquals(hz60, DisplayModeSelector.select(hz60, listOf(hz60), 120.0))
    }
}
