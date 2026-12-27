package com.vrr.mobile

import android.content.res.Configuration
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Display
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import android.widget.FrameLayout
import androidx.activity.ComponentActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import com.vrr.mobile.core.DisplayModeInfo
import com.vrr.mobile.core.DisplayModeSelector
import com.vrr.mobile.core.FrameRateCatalog
import com.vrr.mobile.core.SceneMath
import com.vrr.mobile.core.SceneMode
import com.vrr.mobile.render.EglSurfaceRenderer
import java.util.Locale
import kotlin.math.abs

class MainActivity : ComponentActivity(), SurfaceHolder.Callback, DisplayManager.DisplayListener {
    private lateinit var root: FrameLayout
    private lateinit var rangeView: SurfaceView
    private lateinit var console: RangeConsole
    private lateinit var renderer: EglSurfaceRenderer
    private lateinit var displayManager: DisplayManager

    private var mode = SceneMode.CENTER_LOCK
    private var targetFps: Double? = null
    private var consoleOpen = false
    private var cameraGuide = false
    private var catalog: FrameRateCatalog? = null
    private var panel: DisplayModeInfo? = null
    private var panelHz = 60.0
    private var surfaceWidth = 0
    private var surfaceHeight = 0
    private var horizontalFov = SceneMath.horizontalFovDeg(1.0)
    private var measuredFps: Double? = null
    private var consoleDensity = 0
    private var consoleFontScale = 0f

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        savedInstanceState?.let { state ->
            mode = SceneMode.entries.firstOrNull { it.name == state.getString(STATE_MODE) }
                ?: SceneMode.CENTER_LOCK
            if (state.containsKey(STATE_RATE)) targetFps = state.getDouble(STATE_RATE)
            consoleOpen = state.getBoolean(STATE_CONSOLE)
            cameraGuide = state.getBoolean(STATE_GUIDE)
        }
        displayManager = getSystemService(DisplayManager::class.java)
        renderer = EglSurfaceRenderer(assets, ::onRenderStats)
        renderer.setMode(mode)
        renderer.setCameraGuide(cameraGuide)
        renderer.setReportStats(consoleOpen)

        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        applyImmersiveMode()

        root = FrameLayout(this)
        rangeView = SurfaceView(this).apply {
            holder.setFormat(PixelFormat.RGBA_8888)
            holder.addCallback(this@MainActivity)
        }
        root.addView(rangeView, FrameLayout.LayoutParams(-1, -1))
        buildConsole()
        setContentView(root)
        updateDisplay(forceApply = true)
    }

    override fun onStart() {
        super.onStart()
        if (Build.VERSION.SDK_INT >= 36) {
            val events = DisplayManager.EVENT_TYPE_DISPLAY_ADDED or DisplayManager.EVENT_TYPE_DISPLAY_CHANGED or
                DisplayManager.EVENT_TYPE_DISPLAY_REFRESH_RATE or DisplayManager.EVENT_TYPE_DISPLAY_REMOVED
            displayManager.registerDisplayListener(mainExecutor, events, this)
        } else {
            displayManager.registerDisplayListener(this, Handler(Looper.getMainLooper()))
        }
        updateDisplay(forceApply = true)
    }

    override fun onResume() {
        super.onResume()
        updateDisplay(forceApply = true)
        renderer.setResumed(true)
    }

    override fun onPause() {
        renderer.setResumed(false)
        measuredFps = null
        super.onPause()
    }

    override fun onStop() {
        displayManager.unregisterDisplayListener(this)
        super.onStop()
    }

    override fun onDestroy() {
        renderer.close()
        super.onDestroy()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        outState.putString(STATE_MODE, mode.name)
        targetFps?.let { outState.putDouble(STATE_RATE, it) }
        outState.putBoolean(STATE_CONSOLE, consoleOpen)
        outState.putBoolean(STATE_GUIDE, cameraGuide)
        super.onSaveInstanceState(outState)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) applyImmersiveMode()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (consoleDensity != newConfig.densityDpi || consoleFontScale != newConfig.fontScale) {
            buildConsole()
        }
        applyImmersiveMode()
        updateDisplay(forceApply = true)
        ViewCompat.requestApplyInsets(console.view)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        updateDisplay(forceApply = true)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        surfaceWidth = width
        surfaceHeight = height
        if (width > 0 && height > 0) horizontalFov = SceneMath.horizontalFovDeg(width.toDouble() / height)
        updateDisplay(forceApply = true)
        val landscape = currentDisplay()?.let(::isDisplayLandscape) ?: (width >= height)
        renderer.surfaceChanged(holder.surface, width, height, landscape)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        renderer.surfaceDestroyed()
        measuredFps = null
    }

    override fun onDisplayAdded(displayId: Int) = updateDisplay()
    override fun onDisplayRemoved(displayId: Int) = updateDisplay()
    override fun onDisplayChanged(displayId: Int) {
        if (currentDisplay()?.displayId == displayId) updateDisplay()
    }

    private fun applyImmersiveMode() {
        WindowCompat.setDecorFitsSystemWindows(window, false)
        if (Build.VERSION.SDK_INT >= 28) {
            window.attributes = window.attributes.apply {
                layoutInDisplayCutoutMode = if (Build.VERSION.SDK_INT >= 30) {
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                } else {
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
                }
            }
        }
        WindowCompat.getInsetsController(window, window.decorView).apply {
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            isAppearanceLightStatusBars = false
            isAppearanceLightNavigationBars = false
            hide(WindowInsetsCompat.Type.systemBars())
        }
        if (Build.VERSION.SDK_INT >= 35) window.setFrameRateBoostOnTouchEnabled(false)
    }

    private fun buildConsole() {
        if (::console.isInitialized) root.removeView(console.view)
        console = RangeConsole(this, ::toggleConsole, ::selectMode, ::selectFrameRate, ::toggleGuide)
        root.addView(console.view, FrameLayout.LayoutParams(-1, -1))
        consoleDensity = resources.configuration.densityDpi
        consoleFontScale = resources.configuration.fontScale
        console.setOpen(consoleOpen)
        console.setMode(mode)
        console.setCameraGuide(cameraGuide)
        catalog?.let(console::setCatalog)
        targetFps?.let(console::setTargetRate)
        updateStatus()
    }

    private fun toggleConsole() {
        consoleOpen = !consoleOpen
        measuredFps = null
        console.setOpen(consoleOpen)
        renderer.setReportStats(consoleOpen)
        updateStatus()
    }

    private fun selectMode(selected: SceneMode) {
        mode = selected
        console.setMode(selected)
        renderer.setMode(selected)
    }

    private fun selectFrameRate(rate: Double) {
        targetFps = rate
        measuredFps = null
        updateDisplay(forceApply = true)
    }

    private fun toggleGuide() {
        cameraGuide = !cameraGuide
        console.setCameraGuide(cameraGuide)
        renderer.setCameraGuide(cameraGuide)
    }

    private fun isDisplayLandscape(display: Display): Boolean {
        val m = display.mode
        val rotated = display.rotation == Surface.ROTATION_90 || display.rotation == Surface.ROTATION_270
        val w = if (rotated) m.physicalHeight else m.physicalWidth
        val h = if (rotated) m.physicalWidth else m.physicalHeight
        return w >= h
    }

    @Suppress("DEPRECATION")
    private fun currentDisplay(): Display? =
        rangeView.display ?: displayManager.getDisplay(Display.DEFAULT_DISPLAY)

    @Suppress("DEPRECATION")
    private fun updateDisplay(forceApply: Boolean = false) {
        val display = currentDisplay() ?: return
        val active = display.mode.toInfo()
        val supported = display.supportedModes.map { it.toInfo() }
        val sameResolution = DisplayModeSelector.sameResolution(active, supported)
        val maxHz = sameResolution.maxOf { it.refreshHz }
        val selectionChanged = catalog?.maxHz != maxHz
        val newCatalog = if (selectionChanged) {
            FrameRateCatalog(maxHz).also {
                catalog = it
                console.setCatalog(it)
            }
        } else {
            checkNotNull(catalog)
        }
        val oldTarget = targetFps
        val index = if (oldTarget == null) {
            newCatalog.defaultOptionIndex()
        } else {
            val closest = newCatalog.closestOptionIndex(oldTarget)
            if (abs(newCatalog.options[closest] - oldTarget) <= FrameRateCatalog.TOLERANCE_HZ) closest
            else newCatalog.defaultOptionIndex()
        }
        val target = newCatalog.options[index]
        if (panelHz != active.refreshHz || oldTarget != target) measuredFps = null
        val selected = DisplayModeSelector.select(active, sameResolution, target)
        val attributes = window.attributes
        val hintsChanged = attributes.preferredDisplayModeId != selected.modeId ||
            attributes.preferredRefreshRate != target.toFloat()

        panel = active
        panelHz = active.refreshHz
        targetFps = target
        if (forceApply || hintsChanged || selectionChanged) {
            attributes.preferredDisplayModeId = selected.modeId
            attributes.preferredRefreshRate = target.toFloat()
            window.attributes = attributes
            val surface = rangeView.holder.surface
            if (surface.isValid && Build.VERSION.SDK_INT >= 30) {
                if (Build.VERSION.SDK_INT >= 31) {
                    surface.setFrameRate(
                        target.toFloat(),
                        Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                        Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS,
                    )
                } else {
                    surface.setFrameRate(target.toFloat(), Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE)
                }
            }
        }
        console.setTargetRate(target)
        renderer.setDisplayLandscape(isDisplayLandscape(display))
        renderer.setTiming(EglSurfaceRenderer.Timing(target, panelHz, display.presentationDeadlineNanos))
        updateStatus()
    }

    private fun onRenderStats(stats: EglSurfaceRenderer.Stats) {
        if (!consoleOpen || isDestroyed || stats.panelHz != panelHz || stats.targetFps != targetFps) return
        if (stats.width != surfaceWidth || stats.height != surfaceHeight) return
        measuredFps = stats.measuredFps
        horizontalFov = stats.horizontalFovDeg
        updateStatus()
    }

    private fun updateStatus() {
        val active = panel ?: return
        val maxHz = catalog?.maxHz ?: return
        val target = targetFps ?: return
        if (!consoleOpen) return
        val shortSide = minOf(active.width, active.height)
        val longSide = maxOf(active.width, active.height)
        val portrait = if (surfaceWidth > 0 && surfaceHeight > 0) surfaceWidth < surfaceHeight
            else resources.configuration.orientation == Configuration.ORIENTATION_PORTRAIT
        val width = if (portrait) shortSide else longSide
        val height = if (portrait) longSide else shortSide
        val screen = getString(R.string.display_status, width, height,
            FrameRateCatalog.formatHz(maxHz), FrameRateCatalog.formatHz(panelHz))
        val fps = getString(R.string.frame_status, FrameRateCatalog.formatNumber(target),
            measuredFps?.let(FrameRateCatalog::formatNumber) ?: "—")
        val fov = String.format(Locale.ROOT, getString(R.string.view_status), SceneMath.VERTICAL_FOV_DEG, horizontalFov)
        console.setStatus("$screen\n$fps\n$fov")
    }

    private fun Display.Mode.toInfo() =
        DisplayModeInfo(modeId, physicalWidth, physicalHeight, refreshRate.toString().toDouble())

    private companion object {
        const val STATE_MODE = "sceneMode"
        const val STATE_RATE = "targetFps"
        const val STATE_CONSOLE = "consoleOpen"
        const val STATE_GUIDE = "cameraGuide"
    }
}
