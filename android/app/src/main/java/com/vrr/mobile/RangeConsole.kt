package com.vrr.mobile

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.util.TypedValue
import android.view.Gravity
import android.view.LayoutInflater
import android.view.View
import android.view.View.GONE
import android.view.View.INVISIBLE
import android.view.View.VISIBLE
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import com.vrr.mobile.core.FrameRateCatalog
import com.vrr.mobile.core.SceneMode
import kotlin.math.roundToInt

internal class RangeConsole(
    private val context: Context,
    toggleConsole: () -> Unit,
    selectMode: (SceneMode) -> Unit,
    private val selectRate: (Double) -> Unit,
    toggleGuide: () -> Unit,
) {
    val view = FrameLayout(context)

    private val scrim = View(context).apply {
        setBackgroundColor(0xDC0A1018.toInt())
        isClickable = true
        importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
    }
    private val controls = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private val status = TextView(context).apply {
        setTextSize(12f)
        setTextColor(TEXT)
        gravity = Gravity.CENTER_VERTICAL
        setPadding(0, dp(4), dp(6), dp(4))
    }
    private val toggle = button().apply {
        setOnClickListener { toggleConsole() }
        minWidth = dp(48)
        minHeight = dp(48)
        style(this, false)
    }
    private val guideButton = button().apply {
        minHeight = dp(52)
        setOnClickListener { toggleGuide() }
        style(this, false)
    }
    private val split = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
    private val modes = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(0, 0, dp(6), 0)
    }
    private val rates = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private val rateButtons = mutableListOf<Pair<Double, Button>>()
    private val modeButtons = SceneMode.entries.associateWith { mode ->
        button().apply {
            text = mode.label
            setAutoSizeTextTypeUniformWithConfiguration(9, 17, 1, TypedValue.COMPLEX_UNIT_SP)
            setOnClickListener { selectMode(mode) }
        }
    }

    init {
        view.addView(scrim, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        view.addView(controls, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        val header = LinearLayout(context).apply {
            gravity = Gravity.TOP
            isBaselineAligned = false
        }
        header.addView(status, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        header.addView(toggle, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        controls.addView(header, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        controls.addView(split, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply { topMargin = dp(8) })
        controls.addView(guideButton, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(8) })
        split.addView(modes, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
        modeButtons.values.forEachIndexed { index, button ->
            modes.addView(button, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply {
                if (index > 0) topMargin = dp(8)
            })
        }

        val right = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(6), 0, 0, 0)
        }
        split.addView(right, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
        val heading = TextView(context).apply {
            setText(R.string.frame_rate)
            setTextColor(TEXT)
            setTextSize(16f)
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            ViewCompat.setAccessibilityHeading(this, true)
            setPadding(dp(6), 0, 0, dp(6))
        }
        right.addView(heading, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        val scroll = LayoutInflater.from(context).inflate(R.layout.frame_rate_scroll, right, false) as ScrollView
        scroll.addView(rates, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        right.addView(scroll, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))

        ViewCompat.setOnApplyWindowInsetsListener(view) { _, insets ->
            val safe = insets.getInsets(WindowInsetsCompat.Type.displayCutout() or WindowInsetsCompat.Type.systemBars())
            controls.setPadding(safe.left + dp(8), safe.top + dp(8), safe.right + dp(8), safe.bottom + dp(8))
            insets
        }
        controls.setPadding(dp(8), dp(8), dp(8), dp(8))
    }

    fun setOpen(open: Boolean) {
        scrim.visibility = if (open) VISIBLE else GONE
        status.visibility = if (open) VISIBLE else INVISIBLE
        split.visibility = if (open) VISIBLE else GONE
        guideButton.visibility = if (open) VISIBLE else GONE
        toggle.setText(if (open) R.string.console_hide else R.string.console_show)
    }

    fun setCameraGuide(enabled: Boolean) {
        guideButton.setText(if (enabled) R.string.camera_guide_off else R.string.camera_guide_on)
        style(guideButton, enabled)
    }

    fun setStatus(text: CharSequence) {
        status.text = text
    }

    fun setMode(mode: SceneMode) {
        for ((key, button) in modeButtons) style(button, key == mode)
    }

    fun setCatalog(catalog: FrameRateCatalog) {
        rates.removeAllViews()
        rateButtons.clear()
        for (rate in catalog.options) {
            val button = button().apply {
                text = FrameRateCatalog.formatHz(rate)
                minHeight = dp(56)
                setOnClickListener { selectRate(rate) }
            }
            rateButtons += rate to button
            rates.addView(button, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
                bottomMargin = dp(6)
            })
        }
    }

    fun setTargetRate(rate: Double) {
        for ((key, button) in rateButtons) style(button, key == rate)
    }

    private fun button() = Button(context).apply {
        isAllCaps = false
        maxLines = 2
        gravity = Gravity.CENTER
        minWidth = 0
        setPadding(dp(8), dp(6), dp(8), dp(6))
        setTextSize(16f)
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        stateListAnimator = null
    }

    private fun style(button: Button, active: Boolean) {
        button.isSelected = active
        button.setTextColor(if (active) Color.rgb(10, 16, 24) else TEXT)
        val shape = GradientDrawable().apply {
            setColor(if (active) ACCENT else INACTIVE)
            cornerRadius = dp(8).toFloat()
        }
        button.background = RippleDrawable(ColorStateList.valueOf(0x30486E84), shape, null)
    }

    private fun dp(value: Int): Int = (value * context.resources.displayMetrics.density).roundToInt()

    private companion object {
        const val ACCENT = 0xFF78CBEF.toInt()
        const val INACTIVE = 0xFF1E2E3D.toInt()
        const val TEXT = 0xFFEAF2F7.toInt()
    }
}
