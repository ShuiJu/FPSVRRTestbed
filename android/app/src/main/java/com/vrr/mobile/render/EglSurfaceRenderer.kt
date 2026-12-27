package com.vrr.mobile.render

import android.content.res.AssetManager
import android.opengl.EGL14 as EGL
import android.opengl.EGLConfig
import android.opengl.EGLExt
import android.opengl.GLES30 as GL
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.os.Process
import android.util.Log
import android.view.Choreographer
import android.view.Surface
import com.vrr.mobile.core.PerfectFramePacer
import com.vrr.mobile.core.SceneMode
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

internal class EglSurfaceRenderer(
    private val assets: AssetManager,
    private val onStats: (Stats) -> Unit,
) {
    data class Timing(val targetFps: Double, val panelHz: Double, val presentationDeadlineNs: Long)
    data class Stats(
        val measuredFps: Double,
        val panelHz: Double,
        val targetFps: Double,
        val horizontalFovDeg: Double,
        val width: Int,
        val height: Int,
    )

    private val thread = HandlerThread("VrrRenderThread", Process.THREAD_PRIORITY_DISPLAY).apply { start() }
    private val handler = Handler(thread.looper)
    private val main = Handler(Looper.getMainLooper())
    private val choreographer by lazy(LazyThreadSafetyMode.NONE) { Choreographer.getInstance() }
    private val pacer = PerfectFramePacer()

    // Surface callbacks originate on the UI thread. A queued attach carries its surface generation.
    @Volatile private var surfaceGeneration = 0L
    private var closed = false

    private var boundGeneration = -1L
    private var nativeSurface: Surface? = null
    private var eglDisplay = EGL.EGL_NO_DISPLAY
    private var eglSurface = EGL.EGL_NO_SURFACE
    private var eglContext = EGL.EGL_NO_CONTEXT
    private var eglConfig: EGLConfig? = null
    private var actualSamples = 1
    private var range: RangeRenderer? = null
    private var width = 0
    private var height = 0
    private var startupLogged = false
    private var contextRecovered = false

    private var resumed = false
    private var callbackPending = false
    private var mode = SceneMode.CENTER_LOCK
    private var cameraGuide = false
    private var displayLandscape = false
    private var timing = Timing(60.0, 60.0, 0L)
    private var reportStats = false
    private var firstSampleNs: Long? = null
    private var sampleIntervals = 0

    private val frameCallback = Choreographer.FrameCallback(::renderFrame)

    init {
        handler.post { configurePacer() }
    }

    fun setResumed(value: Boolean) {
        handler.post {
            if (resumed != value) {
                resumed = value
                pacer.reanchor()
                resetSamples()
                if (resumed) schedule() else unschedule()
            }
        }
    }

    fun setMode(value: SceneMode) {
        handler.post { mode = value }
    }

    fun setCameraGuide(value: Boolean) {
        handler.post { cameraGuide = value }
    }

    fun setDisplayLandscape(value: Boolean) {
        handler.post {
            if (displayLandscape != value) {
                displayLandscape = value
                if (width > 0 && height > 0) range?.resize(width, height, displayLandscape)
            }
        }
    }

    fun setTiming(value: Timing) {
        handler.post {
            if (timing != value) {
                timing = value
                configurePacer()
                resetSamples()
            }
        }
    }

    fun setReportStats(value: Boolean) {
        handler.post {
            reportStats = value
            resetSamples()
        }
    }

    fun surfaceChanged(surface: Surface, width: Int, height: Int, displayLandscape: Boolean) {
        if (closed || width <= 0 || height <= 0) return
        val generation = surfaceGeneration
        handler.post {
            if (generation == surfaceGeneration && surface.isValid) {
                this.width = width
                this.height = height
                this.displayLandscape = displayLandscape
                if (eglSurface == EGL.EGL_NO_SURFACE) {
                    nativeSurface = surface
                    boundGeneration = generation
                    attach(surface)
                } else {
                    range?.resize(width, height, displayLandscape)
                    resetSamples()
                }
                schedule()
            }
        }
    }

    fun surfaceDestroyed() {
        if (closed) return
        surfaceGeneration++
        val released = CountDownLatch(1)
        if (handler.postAtFrontOfQueue {
                try {
                    detach()
                } finally {
                    released.countDown()
                }
            }) {
            try {
                if (!released.await(1500, TimeUnit.MILLISECONDS)) {
                    Log.w(TAG, "EGL surface release timed out")
                }
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    fun close() {
        if (closed) return
        surfaceDestroyed()
        closed = true
        handler.post {
            destroyContext()
            EGL.eglReleaseThread()
            thread.quitSafely()
        }
    }

    private fun configurePacer() {
        pacer.configure(timing.targetFps, timing.panelHz, timing.presentationDeadlineNs)
    }

    private fun schedule() {
        if (resumed && boundGeneration == surfaceGeneration && range != null && !callbackPending) {
            callbackPending = true
            choreographer.postFrameCallback(frameCallback)
        }
    }

    private fun unschedule() {
        if (callbackPending) {
            choreographer.removeFrameCallback(frameCallback)
            callbackPending = false
        }
    }

    private fun attach(surface: Surface) {
        try {
            if (eglContext == EGL.EGL_NO_CONTEXT) {
                createContextAndSurface(surface)
                range = RangeRenderer(assets)
            } else {
                check(makeWindowCurrent(surface, checkNotNull(eglConfig), eglContext)) { "EGL window rebind failed" }
            }
            check(EGL.eglSwapInterval(eglDisplay, 1)) { "EGL swap interval failed" }
            val renderer = checkNotNull(range)
            renderer.resize(width, height, displayLandscape)
            pacer.reanchor()
            resetSamples()
            if (!startupLogged) {
                Log.i(TAG, "GL=${GL.glGetString(GL.GL_RENDERER)} MSAA=${actualSamples}x " +
                    "${renderer.assetDescription} panel=${timing.panelHz} Hz")
                startupLogged = true
            }
        } catch (failure: Exception) {
            Log.e(TAG, "EGL initialization failed", failure)
            destroyContext()
        }
    }

    private fun createContextAndSurface(surface: Surface) {
        eglDisplay = EGL.eglGetDisplay(EGL.EGL_DEFAULT_DISPLAY)
        val version = IntArray(2)
        check(eglDisplay != EGL.EGL_NO_DISPLAY && EGL.eglInitialize(eglDisplay, version, 0, version, 1)) {
            "EGL display initialization failed"
        }
        check(EGL.eglBindAPI(EGL.EGL_OPENGL_ES_API))
        for (samples in intArrayOf(4, 2, 1)) {
            val config = chooseConfig(samples) ?: continue
            val attributes = intArrayOf(EGL.EGL_CONTEXT_CLIENT_VERSION, 3, EGL.EGL_NONE)
            val context = EGL.eglCreateContext(eglDisplay, config, EGL.EGL_NO_CONTEXT, attributes, 0)
            if (context == EGL.EGL_NO_CONTEXT) continue
            if (makeWindowCurrent(surface, config, context)) {
                eglContext = context
                eglConfig = config
                actualSamples = samples
                return
            }
            EGL.eglDestroyContext(eglDisplay, context)
        }
        error("EGL found no compatible RGBA8888/D24 ES 3.0 configuration")
    }

    private fun chooseConfig(samples: Int): EGLConfig? {
        val sampleCount = if (samples > 1) samples else 0
        val attributes = intArrayOf(
            EGL.EGL_SURFACE_TYPE, EGL.EGL_WINDOW_BIT,
            EGL.EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
            EGL.EGL_RED_SIZE, 8, EGL.EGL_GREEN_SIZE, 8, EGL.EGL_BLUE_SIZE, 8, EGL.EGL_ALPHA_SIZE, 8,
            EGL.EGL_DEPTH_SIZE, 24,
            EGL.EGL_SAMPLE_BUFFERS, if (samples > 1) 1 else 0,
            EGL.EGL_SAMPLES, sampleCount,
            EGL.EGL_NONE,
        )
        val count = IntArray(1)
        if (!EGL.eglChooseConfig(eglDisplay, attributes, 0, null, 0, 0, count, 0) || count[0] == 0) return null
        val candidates = arrayOfNulls<EGLConfig>(count[0])
        if (!EGL.eglChooseConfig(eglDisplay, attributes, 0, candidates, 0, candidates.size, count, 0)) return null
        val value = IntArray(1)
        fun matches(config: EGLConfig, name: Int, expected: Int): Boolean =
            EGL.eglGetConfigAttrib(eglDisplay, config, name, value, 0) && value[0] == expected

        return candidates.filterNotNull().firstOrNull {
            matches(it, EGL.EGL_RED_SIZE, 8) &&
                matches(it, EGL.EGL_GREEN_SIZE, 8) &&
                matches(it, EGL.EGL_BLUE_SIZE, 8) &&
                matches(it, EGL.EGL_ALPHA_SIZE, 8) &&
                matches(it, EGL.EGL_DEPTH_SIZE, 24) &&
                matches(it, EGL.EGL_SAMPLES, sampleCount)
        }
    }

    private fun makeWindowCurrent(surface: Surface, config: EGLConfig, context: android.opengl.EGLContext): Boolean {
        val window = EGL.eglCreateWindowSurface(eglDisplay, config, surface, intArrayOf(EGL.EGL_NONE), 0)
        if (window == EGL.EGL_NO_SURFACE) return false
        if (!EGL.eglMakeCurrent(eglDisplay, window, window, context)) {
            EGL.eglDestroySurface(eglDisplay, window)
            return false
        }
        eglSurface = window
        return true
    }

    private fun releaseEglSurface() {
        if (eglSurface != EGL.EGL_NO_SURFACE) {
            EGL.eglMakeCurrent(eglDisplay, EGL.EGL_NO_SURFACE, EGL.EGL_NO_SURFACE, EGL.EGL_NO_CONTEXT)
            EGL.eglDestroySurface(eglDisplay, eglSurface)
            eglSurface = EGL.EGL_NO_SURFACE
        }
    }

    private fun detach() {
        unschedule()
        releaseEglSurface()
        nativeSurface = null
        boundGeneration = -1L
        contextRecovered = false
        pacer.reanchor()
        resetSamples()
    }

    private fun destroyContext() {
        releaseEglSurface()
        if (eglContext != EGL.EGL_NO_CONTEXT) EGL.eglDestroyContext(eglDisplay, eglContext)
        if (eglDisplay != EGL.EGL_NO_DISPLAY) EGL.eglTerminate(eglDisplay)
        eglContext = EGL.EGL_NO_CONTEXT
        eglDisplay = EGL.EGL_NO_DISPLAY
        eglConfig = null
        range = null
    }

    private fun renderFrame(frameTimeNanos: Long) {
        callbackPending = false
        if (!resumed || boundGeneration != surfaceGeneration || eglSurface == EGL.EGL_NO_SURFACE) return
        val renderer = checkNotNull(range)
        val frame = pacer.onVsync(frameTimeNanos)
        if (frame == null) {
            schedule()
            return
        }

        renderer.draw(mode, frame.sceneTimeSec, cameraGuide)
        if (boundGeneration != surfaceGeneration) return
        EGLExt.eglPresentationTimeANDROID(eglDisplay, eglSurface, frame.scheduledPtsNs)
        if (!EGL.eglSwapBuffers(eglDisplay, eglSurface)) {
            val error = EGL.eglGetError()
            val surface = nativeSurface
            if (error == EGL.EGL_CONTEXT_LOST && !contextRecovered &&
                boundGeneration == surfaceGeneration && surface?.isValid == true
            ) {
                contextRecovered = true
                destroyContext()
                attach(surface)
                schedule()
            } else {
                Log.w(TAG, "EGL swap failed: 0x${error.toString(16)}")
                destroyContext()
            }
            return
        }
        if (reportStats) sample(frameTimeNanos, renderer.horizontalFovDeg)
        schedule()
    }

    private fun resetSamples() {
        firstSampleNs = null
        sampleIntervals = 0
    }

    private fun sample(frameTimeNanos: Long, horizontalFovDeg: Double) {
        val first = firstSampleNs
        if (first == null) {
            firstSampleNs = frameTimeNanos
            return
        }
        sampleIntervals++
        val elapsed = frameTimeNanos - first
        if (elapsed < STATS_PERIOD_NS) return
        val stats = Stats(sampleIntervals * 1e9 / elapsed, timing.panelHz, timing.targetFps, horizontalFovDeg, width, height)
        main.post { onStats(stats) }
        firstSampleNs = frameTimeNanos
        sampleIntervals = 0
    }

    private companion object {
        const val TAG = "VrrRenderer"
        const val EGL_OPENGL_ES3_BIT_KHR = 0x0040
        const val STATS_PERIOD_NS = 250_000_000L
    }
}
