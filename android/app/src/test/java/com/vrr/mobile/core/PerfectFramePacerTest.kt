package com.vrr.mobile.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.roundToLong

class PerfectFramePacerTest {
    private val base = 1_000_000_000L
    private val panelPeriod = 1e9 / 120.0
    private val deadline = 6_000_000L

    private fun vsync(index: Int): Long = base + (index * panelPeriod).roundToLong()

    @Test
    fun integerDivisorsRenderOnlyOnTheirVsyncAndSnapPresentationTime() {
        for ((fps, divisor) in listOf(60.0 to 2, 30.0 to 4, 120.0 to 1)) {
            val pacer = PerfectFramePacer().apply { configure(fps, 120.0, deadline) }
            assertEquals(divisor, pacer.vsyncDivisor)
            val first = checkNotNull(pacer.onVsync(base))
            for (i in 1..16) {
                val frame = pacer.onVsync(vsync(i))
                if (i % divisor == 0) {
                    val expected = first.scheduledPtsNs + (i * panelPeriod).roundToLong()
                    assertEquals(expected, checkNotNull(frame).scheduledPtsNs)
                    assertTrue(frame.scheduledPtsNs >= vsync(i) + deadline)
                } else {
                    assertNull(frame)
                }
            }
        }
    }

    @Test
    fun subMillisecondVsyncJitterDoesNotDuplicateOrDropFrames() {
        val pacer = PerfectFramePacer().apply { configure(60.0, 120.0, deadline) }
        val first = checkNotNull(pacer.onVsync(base))
        for (i in 1..60) {
            val time = vsync(i) + if (i % 3 == 0) 380_000L else -450_000L
            val frame = pacer.onVsync(time)
            if (i % 2 == 0) {
                assertEquals(first.scheduledPtsNs + (i * panelPeriod).roundToLong(), checkNotNull(frame).scheduledPtsNs)
                assertTrue(frame.scheduledPtsNs >= time + deadline)
            } else {
                assertNull(frame)
            }
            assertNull(pacer.onVsync(time + 100_000L))
        }
    }

    @Test
    fun nonDivisorStaysPhaseLockedOverHundredsOfVsyncs() {
        val pacer = PerfectFramePacer().apply { configure(90.0, 120.0, deadline) }
        assertNull(pacer.vsyncDivisor)
        val frames = (0 until 360).mapNotNull { i ->
            pacer.onVsync(vsync(i))?.also { assertTrue(it.scheduledPtsNs >= vsync(i) + deadline) }
        }
        assertEquals(270, frames.size)
        frames.forEachIndexed { index, frame ->
            val elapsed = (index * 1e9 / 90.0).roundToLong()
            assertEquals(frames.first().scheduledPtsNs + elapsed, frame.scheduledPtsNs)
            assertEquals(elapsed * 1e-9, frame.sceneTimeSec, 1e-12)
        }
    }

    @Test
    fun nonDivisorRebasesAfterStallAndKeepsSceneTimeOnPresentationClock() {
        val pacer = PerfectFramePacer().apply { configure(90.0, 120.0, deadline) }
        val first = checkNotNull(pacer.onVsync(base))
        val stalled = checkNotNull(pacer.onVsync(vsync(20)))
        assertEquals(vsync(20) + deadline, stalled.scheduledPtsNs)
        assertEquals((stalled.scheduledPtsNs - first.scheduledPtsNs) * 1e-9, stalled.sceneTimeSec, 1e-12)
        val next = checkNotNull(pacer.onVsync(vsync(21)))
        assertEquals(stalled.scheduledPtsNs + (1e9 / 90.0).roundToLong(), next.scheduledPtsNs)
    }

    @Test
    fun switchingFpsAndResumingKeepPresentationAndAnimationMonotonic() {
        val pacer = PerfectFramePacer().apply { configure(60.0, 120.0, deadline) }
        pacer.onVsync(base)
        val before = checkNotNull(pacer.onVsync(vsync(2)))
        pacer.configure(120.0, 120.0, deadline)
        val switched = checkNotNull(pacer.onVsync(vsync(3)))
        assertTrue(switched.scheduledPtsNs > before.scheduledPtsNs)
        assertEquals(before.sceneTimeSec + 1.0 / 120, switched.sceneTimeSec, 1e-12)

        pacer.reanchor()
        val resumed = checkNotNull(pacer.onVsync(vsync(12_000)))
        assertTrue(resumed.scheduledPtsNs > switched.scheduledPtsNs)
        assertEquals(switched.sceneTimeSec + 1.0 / 120, resumed.sceneTimeSec, 1e-12)
    }
}
