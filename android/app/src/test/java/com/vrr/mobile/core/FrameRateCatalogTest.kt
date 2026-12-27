package com.vrr.mobile.core

import org.junit.Assert.assertEquals
import org.junit.Test

class FrameRateCatalogTest {
    @Test
    fun supportedDeviceRatesKeepFixedAndDistinctDerivedOptions() {
        val fixed = listOf(30.0, 60.0, 90.0, 120.0)
        val expectedDerived = mapOf(
            60.0 to listOf(15.0),
            90.0 to listOf(45.0, 22.5),
            120.0 to emptyList(),
            120.00001 to emptyList(),
            144.0 to listOf(144.0, 72.0, 36.0),
            165.0 to listOf(165.0, 82.5, 41.25),
            240.0 to listOf(240.0),
            59.94 to listOf(14.985),
            119.88 to emptyList(),
        )
        for ((maxHz, expected) in expectedDerived) {
            val catalog = FrameRateCatalog(maxHz)
            assertEquals("maxHz=$maxHz", (fixed + expected).sortedDescending(), catalog.options)
        }
    }

    @Test
    fun deduplicationIncludesToleranceBoundaryAndPreviouslyAcceptedRates() {
        assertEquals(listOf(120.0, 90.0, 60.0, 30.0), FrameRateCatalog(120.5).options)
        assertEquals(listOf(120.5001, 120.0, 90.0, 60.0, 30.0), FrameRateCatalog(120.5001).options)
        assertEquals(listOf(120.0, 90.0, 60.0, 30.0, 1.0, 0.25), FrameRateCatalog(1.0).options)
    }

    @Test
    fun formattingRoundsHalfUpAndStripsTrailingZeros() {
        assertEquals("60 Hz", FrameRateCatalog.formatHz(60.0))
        assertEquals("82.5 Hz", FrameRateCatalog.formatHz(82.5))
        assertEquals("41.25 Hz", FrameRateCatalog.formatHz(41.25))
        assertEquals("14.99 Hz", FrameRateCatalog.formatHz(59.94 / 4.0))
    }

    @Test
    fun defaultMatchesMaxEvenWhenHigherFixedOptionsExist() {
        for ((maxHz, expected) in listOf(59.94 to 60.0, 90.0 to 90.0, 119.88 to 120.0, 165.0 to 165.0)) {
            val catalog = FrameRateCatalog(maxHz)
            assertEquals(expected, catalog.options[catalog.defaultOptionIndex()], 0.0)
        }
    }
}
