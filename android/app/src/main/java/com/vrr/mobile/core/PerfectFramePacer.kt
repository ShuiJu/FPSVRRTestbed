package com.vrr.mobile.core

import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.roundToInt
import kotlin.math.roundToLong

class PerfectFramePacer {
    data class Frame(val scheduledPtsNs: Long, val sceneTimeSec: Double)

    var vsyncDivisor: Int? = null
        private set
    private var targetPeriodNs = 0.0
    private var panelPeriodNs = 0.0
    private var deadlineNs = 0L
    private var epochVsyncNs: Long? = null
    private var epochPtsNs = 0L
    private var frameIndex = 0L

    private var sceneEpochPtsNs: Long? = null
    private var sceneTimeOffsetSec = 0.0
    private var lastFrame: Frame? = null

    fun configure(targetFps: Double, panelHz: Double, presentationDeadlineNs: Long) {
        require(targetFps.isFinite() && targetFps > 0.0 && panelHz.isFinite() && panelHz > 0.0)
        targetPeriodNs = NANOS_PER_SECOND / targetFps
        panelPeriodNs = NANOS_PER_SECOND / panelHz
        deadlineNs = presentationDeadlineNs.coerceAtLeast(0L)
        val divisor = (panelHz / targetFps).roundToInt().coerceAtLeast(1)
        val tolerance = FrameRateCatalog.TOLERANCE_HZ
        vsyncDivisor = divisor.takeIf {
            targetFps <= panelHz + tolerance && abs(panelHz / it - targetFps) <= tolerance
        }
        reanchor()
    }

    fun reanchor() {
        epochVsyncNs = null
        sceneEpochPtsNs = null
        frameIndex = 0
    }

    fun onVsync(frameTimeNanos: Long): Frame? {
        val earliestPtsNs = frameTimeNanos + deadlineNs
        val jitterNs = JITTER_FRACTION * panelPeriodNs
        val divisor = vsyncDivisor
        val stepNs = if (divisor == null) targetPeriodNs else divisor * panelPeriodNs
        if (epochVsyncNs == null) {
            epochVsyncNs = frameTimeNanos
            // A whole panel tick gives a phase-locked frame a full callback interval to queue.
            val leadTicks = if (divisor == null) deadlineNs / panelPeriodNs + 1.0
                else ceil((deadlineNs + jitterNs) / panelPeriodNs)
            epochPtsNs = frameTimeNanos + (leadTicks * panelPeriodNs).roundToLong()
            lastFrame?.let { previous ->
                val minimumPts = previous.scheduledPtsNs + 1
                if (epochPtsNs < minimumPts) {
                    val quantum = if (divisor == null) 1.0 else panelPeriodNs
                    epochPtsNs += (ceil((minimumPts - epochPtsNs) / quantum) * quantum).roundToLong()
                }
            }
        }

        fun ptsAt(index: Long): Long = epochPtsNs + (index * stepNs).roundToLong()

        val pts: Long
        if (divisor != null) {
            val epoch = checkNotNull(epochVsyncNs)
            val nextDueVsyncNs = epoch + (frameIndex * stepNs).roundToLong()
            if (frameTimeNanos < nextDueVsyncNs - jitterNs) return null
            val dueIndex = floor((frameTimeNanos - epoch + jitterNs) / stepNs).toLong()
            val deadlineIndex = ceil((earliestPtsNs - epochPtsNs - 0.5) / stepNs).toLong()
            val index = maxOf(frameIndex, dueIndex, deadlineIndex)
            pts = ptsAt(index)
            frameIndex = index + 1
        } else {
            var scheduled = ptsAt(frameIndex)
            if (scheduled < earliestPtsNs) {
                epochPtsNs = earliestPtsNs
                frameIndex = 0
                scheduled = epochPtsNs
            }
            if (scheduled > earliestPtsNs + panelPeriodNs + jitterNs) return null
            pts = scheduled
            frameIndex++
        }

        if (sceneEpochPtsNs == null) {
            sceneEpochPtsNs = pts
            sceneTimeOffsetSec = lastFrame?.let { it.sceneTimeSec + stepNs * 1e-9 } ?: 0.0
        }
        val sceneTimeSec = sceneTimeOffsetSec + (pts - checkNotNull(sceneEpochPtsNs)) * 1e-9
        return Frame(pts, sceneTimeSec).also { lastFrame = it }
    }

    private companion object {
        const val NANOS_PER_SECOND = 1_000_000_000.0
        const val JITTER_FRACTION = 0.4
    }
}
