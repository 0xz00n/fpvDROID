package com.fpvdroid.app

import android.animation.ValueAnimator
import android.annotation.SuppressLint
import android.content.Context
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.os.Build
import android.util.TypedValue
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.animation.DecelerateInterpolator
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.abs
import kotlin.math.min
import kotlin.math.roundToInt

/** The menu's look: white on dark panels over a black screen, one accent colour. */
object Skin {
    val ACCENT = Color.rgb(61, 220, 180)
    val TEXT = Color.argb(242, 255, 255, 255)
    val TEXT_2 = Color.argb(194, 255, 255, 255)   // what explains
    val TEXT_3 = Color.argb(150, 255, 255, 255)   // what merely labels
    val FILL = Color.argb(22, 255, 255, 255)
    val FILL_STRONG = Color.argb(40, 255, 255, 255)
    val STROKE = Color.argb(30, 255, 255, 255)
    val PANEL = Color.rgb(20, 22, 26)
    val ON_LIGHT = Color.rgb(16, 18, 22)   // text on a white control
    val WARN = Color.rgb(255, 182, 72)
    val ERROR = Color.rgb(255, 112, 112)
    val OVER_PICTURE = Color.argb(150, 10, 12, 15)   // a control's surface over the picture, and its edge
    val OVER_PICTURE_EDGE = Color.argb(70, 255, 255, 255)
    val WIFI = Color.rgb(150, 160, 255)   // a Wi-Fi network on the Spectrum tab
    val MEDIUM: Typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    val REGULAR: Typeface = Typeface.create("sans-serif", Typeface.NORMAL)

    /** [color] with its alpha set to [a] (0..255). */
    fun alpha(color: Int, a: Int): Int = (color and 0xFFFFFF) or (a shl 24)

    fun mix(a: Int, b: Int, t: Float): Int {
        val u = t.coerceIn(0f, 1f)
        fun ch(shift: Int) = ((a ushr shift and 255) + ((b ushr shift and 255) - (a ushr shift and 255)) * u).roundToInt()
        return Color.argb(ch(24), ch(16), ch(8), ch(0))
    }
}

/**
 * Draws what this activity shows [uiScale] times larger, by raising its density: every dp and sp in it is then so
 * much larger, the words' and the dialogs' too. On a phone nothing is changed. It has to be called from the activity's
 * attachBaseContext (later, its sizes have been read), and the scale is then that for as long as the activity lives.
 */
fun ContextThemeWrapper.drawLargerOnATablet() {
    val screen = baseContext.resources.configuration
    val scale = uiScale(screen)
    if (scale > 1f) applyOverrideConfiguration(Configuration().apply { densityDpi = (screen.densityDpi * scale).roundToInt() })
}

fun View.dp(v: Float): Float = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, resources.displayMetrics)
fun View.dpi(v: Float): Int = dp(v).roundToInt()
fun View.sp(v: Float): Float = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

fun rounded(color: Int, radius: Float, stroke: Int = 0, strokeWidth: Int = 0) = GradientDrawable().apply {
    setColor(color)
    cornerRadius = radius
    if (strokeWidth > 0) setStroke(strokeWidth, stroke)
}

fun label(ctx: Context, text: String, size: Float, color: Int, medium: Boolean = false) =
    TextView(ctx).asLabel(text, size, color, medium)

/** [this] made a [label]: for a TextView of a class of its own. */
fun <T : TextView> T.asLabel(text: String, size: Float, color: Int, medium: Boolean = false) = apply {
    this.text = text
    setTextSize(TypedValue.COMPLEX_UNIT_SP, size)
    setTextColor(color)
    typeface = if (medium) Skin.MEDIUM else Skin.REGULAR
    includeFontPadding = false
}

/**
 * [this] says [words]. Words it says already are left alone: set again, they ask for a layout all the same, and what the
 * menu shows is gone through four times a second.
 */
fun TextView.say(words: String) {
    if (text.toString() != words) text = words
}

/** [this] says [words], or with none (null, or empty) it goes. */
fun TextView.sayOrGo(words: String?) {
    if (!words.isNullOrEmpty()) say(words)
    visibility = if (words.isNullOrEmpty()) View.GONE else View.VISIBLE
}

/** A button's words: [on], greyed while it is disabled. */
private fun buttonWords(on: Int) =
    ColorStateList(arrayOf(intArrayOf(-android.R.attr.state_enabled), intArrayOf()), intArrayOf(Skin.TEXT_3, on))

/** A shadow under the words, so that they read over the picture, whatever it shows (over black it is not seen). */
fun TextView.overPicture() = apply { setShadowLayer(dp(3f), 0f, dp(1f), Color.argb(200, 0, 0, 0)) }

/** A rounded button, of quiet glass. */
@SuppressLint("ViewConstructor")
class PillButton(ctx: Context, text: String) : TextView(ctx) {
    init {
        this.text = text
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        typeface = Skin.MEDIUM
        gravity = Gravity.CENTER
        includeFontPadding = false
        isClickable = true
        isFocusable = true
        minHeight = dpi(44f)
        setPadding(dpi(18f), 0, dpi(18f), 0)
        setTextColor(buttonWords(Skin.TEXT))
        val r = dp(22f)
        background = RippleDrawable(ColorStateList.valueOf(Color.argb(50, 255, 255, 255)),
            rounded(Skin.FILL, r, Skin.STROKE, dpi(1f)), rounded(Color.WHITE, r))
    }
}

/**
 * The rail's panel: what [rounded] draws, with a rounded [hole] left out of it where the preview is, so that the
 * window is see-through there and the native screen's picture shows. Nothing is cleared: the preview used to clear
 * the panel under it (PorterDuff.CLEAR), which on a tablet was seen to turn the whole window white as a page
 * scrolled (Piroman1200/Analog-SDR-FPV issue 149, PR 155).
 */
class RailPanel(private val color: Int, private val radius: Float, private val stroke: Int, strokeWidth: Int) : Drawable() {
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).also { it.color = color }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).also {
        it.color = stroke
        it.style = Paint.Style.STROKE
        it.strokeWidth = strokeWidth.toFloat()
    }
    private val panel = RectF()
    private val hole = RectF()
    private var holeRadius = 0f

    /** Where the hole is, in the panel's own pixels, and its corners' radius. Drawn again only if that is news. */
    fun hole(at: Rect, radius: Float) {
        val to = RectF(at)
        if (to == hole && radius == holeRadius) return
        hole.set(to)
        holeRadius = radius
        invalidateSelf()
    }

    override fun onBoundsChange(bounds: Rect) {
        panel.set(bounds)
        panel.inset(strokePaint.strokeWidth / 2, strokePaint.strokeWidth / 2)   // the hairline inside the edge
    }

    override fun draw(c: Canvas) {
        c.drawDoubleRoundRect(panel, radius, radius, hole, holeRadius, holeRadius, fillPaint)
        c.drawRoundRect(panel, radius, radius, strokePaint)
    }

    override fun setAlpha(alpha: Int) {
        fillPaint.alpha = Color.alpha(color) * alpha / 255
        strokePaint.alpha = Color.alpha(stroke) * alpha / 255
        invalidateSelf()
    }

    override fun setColorFilter(filter: ColorFilter?) {
        fillPaint.colorFilter = filter
        strokePaint.colorFilter = filter
        invalidateSelf()
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/**
 * The picture, small, at the foot of the menu's rail: over the hole in the rail's panel ([RailPanel]) the native
 * screen draws the picture into (or NO SIGNAL), with nothing of its own but a hairline and the sign of a full-screen
 * button. Tapping it closes the menu.
 */
class PreviewTile(ctx: Context) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val box = RectF()
    /** Its corners' radius: the rail's less the rail's padding, so that the two curves run side by side. */
    val radius: Float get() = dp(RADIUS_DP)
    /** How much larger than on a phone the button's sign is (the menu sets it with the preview's size). */
    var signScale = 1f

    init {
        isClickable = true
        isFocusable = true
        contentDescription = ctx.getString(R.string.close_menu)
        foreground = RippleDrawable(ColorStateList.valueOf(Color.argb(60, 255, 255, 255)), null, rounded(Color.WHITE, dp(RADIUS_DP)))
    }

    override fun onDraw(c: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        val half = dp(0.5f)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = dp(1f)
        paint.color = Color.argb(46, 255, 255, 255)
        box.set(half, half, w - half, h - half)
        c.drawRoundRect(box, radius - half, radius - half, paint)
        // bottom right, on a dark disc: four corners of a square pointing out; larger with the preview, from its corner
        c.scale(signScale, signScale, w, h)
        val r = dp(13f)
        val cx = w - dp(8f) - r
        val cy = h - dp(8f) - r
        paint.style = Paint.Style.FILL
        paint.color = Skin.OVER_PICTURE
        c.drawCircle(cx, cy, r, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = dp(1.6f)
        paint.strokeCap = Paint.Cap.ROUND
        paint.color = Color.WHITE
        val a = dp(4.5f)
        val arm = dp(2.8f)
        for (sx in intArrayOf(-1, 1)) for (sy in intArrayOf(-1, 1)) {
            val x = cx + sx * a
            val y = cy + sy * a
            c.drawLine(x, y, x - sx * arm, y, paint)
            c.drawLine(x, y, x, y - sy * arm, paint)
        }
    }

    companion object {
        const val RADIUS_DP = 14f
    }
}

/** A control's dark, see-through surface over the picture, its corners rounded by [radius] (dp), lit where it is pressed. */
private fun View.overPictureSurface(radius: Float) = RippleDrawable(ColorStateList.valueOf(Color.argb(60, 255, 255, 255)),
    rounded(Skin.OVER_PICTURE, dp(radius), Skin.OVER_PICTURE_EDGE, dpi(1f)), rounded(Color.WHITE, dp(radius)))

/** Controls drawn directly over live video share the Menu button's translucent surface and touch target.
 * The minimum width suits Menu and Record. Longer labels and the recording indicator can use more room. */
@SuppressLint("ViewConstructor")
class PictureButton(ctx: Context, caption: String) : TextView(ctx) {
    init {
        text = caption
        setAllCaps(true)
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        typeface = Skin.MEDIUM
        letterSpacing = 0.22f
        setTextColor(buttonWords(Color.WHITE))
        gravity = Gravity.CENTER
        includeFontPadding = false
        isClickable = true
        isFocusable = true
        minWidth = dpi(132f)
        minHeight = dpi(48f)
        setPadding(dpi(18f), 0, dpi(18f), 0)
        background = overPictureSurface(24f)
    }

}

/**
 * The Record button of the info section over the full-screen picture ([InfoLine]): a dark disc, the Menu button's
 * surface, with the sign of what a press does. A red dot: record. A red square: stop (a clip is being recorded). The
 * square greyed: the clip is being saved, and there is nothing to press. A screen reader hears it in words.
 *
 * It is drawn smaller than it is to touch: the disc is [DISC_DP] across, in the middle of [SIZE_DP].
 */
class RecordButton(ctx: Context) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val sign = RectF()

    /** What it shows and does; [RecordState.Off] is drawn as ready (the info section hides it then). */
    var state: RecordState = RecordState.Off
        set(v) {
            if (field == v && contentDescription != null) return
            field = v
            contentDescription = context.getString(when (v) {
                is RecordState.Saving -> R.string.record_saving
                is RecordState.Recording -> R.string.record_stop
                else -> R.string.record
            })
            isEnabled = v !is RecordState.Saving
            invalidate()
        }

    init {
        isClickable = true
        isFocusable = true
        state = RecordState.Off
    }

    override fun drawableStateChanged() {
        super.drawableStateChanged()
        invalidate()   // pressed, or let go
    }

    override fun onDraw(c: Canvas) {
        val d = min(dp(DISC_DP), min(height.toFloat(), width.toFloat()))
        if (d <= 0) return
        val cx = width / 2f
        val cy = height / 2f
        paint.style = Paint.Style.FILL
        paint.color = if (isPressed) Color.argb(190, 70, 72, 76) else Skin.OVER_PICTURE
        c.drawCircle(cx, cy, d / 2, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = dp(1f)
        paint.color = Skin.OVER_PICTURE_EDGE
        c.drawCircle(cx, cy, d / 2 - dp(0.5f), paint)
        paint.style = Paint.Style.FILL
        when (state) {
            is RecordState.Recording, is RecordState.Saving -> {
                paint.color = if (state is RecordState.Saving) Skin.TEXT_3 else Skin.ERROR
                val r = d * 0.19f
                sign.set(cx - r, cy - r, cx + r, cy + r)
                c.drawRoundRect(sign, d * 0.05f, d * 0.05f, paint)
            }
            else -> {
                paint.color = Skin.ERROR
                c.drawCircle(cx, cy, d * 0.23f, paint)
            }
        }
    }

    companion object {
        /** Its side as a touch target, and the disc drawn in it (dp). */
        const val SIZE_DP = 56f
        const val DISC_DP = 40f
    }
}

/**
 * The IQ capture's button under the Record button ([InfoLine]): a pill of [WIDTH_DP] x [HEIGHT_DP] that says and does
 * what the Developer options' does ([DevOptions.overPicture]). Its words shrink to fit it.
 */
@SuppressLint("ViewConstructor")
internal class CaptureButton(ctx: Context) : TextView(ctx) {
    /** What it says and does; null: it is away. */
    var action: CaptureAction? = null
        set(v) {
            field = v
            visibility = if (v == null) GONE else VISIBLE
            if (v == null) return
            say(context.getString(R.string.info_iq, context.getString(v.label)))
            isEnabled = v.press != null
        }

    init {
        asLabel("", TEXT_SP, Skin.TEXT, medium = true)
        setTextColor(buttonWords(Skin.TEXT))
        gravity = Gravity.CENTER
        maxLines = 2
        setPadding(dpi(4f), 0, dpi(4f), 0)
        setAutoSizeTextTypeUniformWithConfiguration(dpi(7f), sp(TEXT_SP).roundToInt(), 1, TypedValue.COMPLEX_UNIT_PX)
        background = overPictureSurface(WIDTH_DP / 2)
        setOnClickListener { action?.press?.invoke() }
        action = null
    }

    companion object {
        const val WIDTH_DP = 48f
        const val HEIGHT_DP = 60f
        const val TEXT_SP = 10.5f
    }
}

/** One choice out of a few, side by side; the white thumb slides to the chosen one. */
@SuppressLint("ViewConstructor")
class Segmented(ctx: Context, private val labels: List<String>, selected: Int, private val onSelect: (Int) -> Unit) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = Skin.MEDIUM; textSize = sp(13.5f) }
    private val box = RectF()
    private var thumb = selected.toFloat()   // where the thumb is drawn, in segments
    private var anim: ValueAnimator? = null

    var selected = selected
        private set

    /** Move to [index] without telling the listener. */
    fun select(index: Int, animate: Boolean = true) {
        if (index == selected && anim == null) return
        selected = index
        describe()
        anim?.cancel()
        if (!animate || !isLaidOut) { thumb = index.toFloat(); invalidate(); return }
        anim = ValueAnimator.ofFloat(thumb, index.toFloat()).apply {
            duration = 180
            interpolator = DecelerateInterpolator(1.6f)
            addUpdateListener { thumb = it.animatedValue as Float; invalidate() }
            start()
        }
    }

    /** What this chooses ("Scaling"), for a screen reader: it then says "Scaling: Fit". */
    var label = ""
        set(v) { field = v; describe() }
    private var pressed = -1   // the segment under the finger, while it is down on one

    private fun describe() {
        contentDescription = if (label.isEmpty()) labels[selected] else context.getString(R.string.a11y_choice, label, labels[selected])
    }

    init { isClickable = true; isFocusable = true; describe() }

    /** Without a pointer (a screen reader's double tap, a switch, a keyboard): on to the next choice, and round. */
    override fun performClick(): Boolean {
        super.performClick()
        if (pressed < 0) {
            select((selected + 1) % labels.size)
            onSelect(selected)
        }
        return true
    }

    override fun onMeasure(w: Int, h: Int) {
        val want = labels.size * dpi(56f)
        setMeasuredDimension(resolveSize(want, w), resolveSize(dpi(38f), h))
    }

    override fun onDraw(c: Canvas) {
        val h = height.toFloat()
        val pad = dp(3f)
        val seg = (width - 2 * pad) / labels.size
        paint.style = Paint.Style.FILL
        paint.color = Skin.FILL
        box.set(0f, 0f, width.toFloat(), h)
        c.drawRoundRect(box, h / 2, h / 2, paint)
        paint.color = Color.argb(238, 255, 255, 255)
        box.set(pad + thumb * seg, pad, pad + (thumb + 1) * seg, h - pad)
        c.drawRoundRect(box, (h - 2 * pad) / 2, (h - 2 * pad) / 2, paint)
        val base = h / 2 - (text.descent() + text.ascent()) / 2
        for (i in labels.indices) {
            text.color = Skin.mix(Skin.TEXT_2, Skin.ON_LIGHT, 1f - abs(thumb - i))
            c.drawText(labels[i], pad + (i + 0.5f) * seg, base, text)
        }
    }

    private fun segmentAt(e: MotionEvent): Int {
        val slop = dp(8f)
        if (e.x < -slop || e.x > width + slop || e.y < -slop || e.y > height + slop) return -1
        return (e.x / width * labels.size).toInt().coerceIn(0, labels.size - 1)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        if (!isEnabled) return false
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> pressed = segmentAt(e)
            MotionEvent.ACTION_UP -> {
                // the choice is the segment the finger went down on, if it is still there: sliding off cancels
                val i = segmentAt(e)
                if (i >= 0 && i == pressed) {
                    if (i != selected) {
                        select(i)
                        onSelect(i)
                    }
                    performClick()
                }
                pressed = -1
            }
            MotionEvent.ACTION_CANCEL -> pressed = -1
        }
        return true
    }
}

/** An on/off switch. */
@SuppressLint("ViewConstructor")
class Toggle(ctx: Context, on: Boolean, private val onChange: (Boolean) -> Unit) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val box = RectF()
    private var pos = if (on) 1f else 0f
    private var anim: ValueAnimator? = null

    var isOn = on
        private set

    fun set(on: Boolean, animate: Boolean = true) {
        if (on == isOn) return
        isOn = on
        anim?.cancel()
        val to = if (on) 1f else 0f
        if (!animate || !isLaidOut) { pos = to; invalidate(); return }
        anim = ValueAnimator.ofFloat(pos, to).apply {
            duration = 160
            interpolator = DecelerateInterpolator(1.6f)
            addUpdateListener { pos = it.animatedValue as Float; invalidate() }
            start()
        }
    }

    init { isClickable = true; isFocusable = true }

    // a switch, on or off, to anything that asks (a screen reader says so, with the name its row gives it)
    override fun getAccessibilityClassName(): CharSequence = android.widget.Switch::class.java.name

    override fun onInitializeAccessibilityNodeInfo(info: android.view.accessibility.AccessibilityNodeInfo) {
        super.onInitializeAccessibilityNodeInfo(info)
        info.isCheckable = true
        info.isChecked = isOn
    }

    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(dpi(50f), dpi(30f))

    override fun onDraw(c: Canvas) {
        val h = height.toFloat()
        paint.color = Skin.mix(Skin.FILL_STRONG, Skin.ACCENT, pos)
        box.set(0f, 0f, width.toFloat(), h)
        c.drawRoundRect(box, h / 2, h / 2, paint)
        val r = h / 2 - dp(3f)
        paint.color = Color.WHITE
        c.drawCircle(h / 2 + pos * (width - h), h / 2, r, paint)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        if (!isEnabled) return false
        if (e.actionMasked == MotionEvent.ACTION_UP) {
            val slop = dp(12f)   // lifted on the switch (a little outside counts): sliding away cancels
            if (e.x >= -slop && e.x <= width + slop && e.y >= -slop && e.y <= height + slop) performClick()
        }
        return true
    }

    override fun performClick(): Boolean {
        if (!isEnabled) return false
        super.performClick()
        set(!isOn)
        onChange(isOn)
        return true
    }
}

/**
 * A value between [min] and [max]. Dragging near [detent] snaps to it (and a mark shows where it is).
 * [fromDetent]: a value that goes either way from its detent, drawn filled from there instead of from the left.
 * [onChange] is told every move; the second argument is true when the finger lifts.
 */
@SuppressLint("ViewConstructor")
class Slider(
    ctx: Context, private val min: Float, private val max: Float, value: Float, private val detent: Float,
    private val fromDetent: Boolean = false, private val onChange: (Float, Boolean) -> Unit,
) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val box = RectF()

    var value = value.coerceIn(min, max)
        private set

    fun set(v: Float) { value = v.coerceIn(min, max); invalidate() }

    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(resolveSize(dpi(220f), w), resolveSize(dpi(38f), h))

    private val edge get() = dp(12f)
    /** Where [v] sits along the track, px from the left (a test's finger goes there). */
    internal fun xOf(v: Float) = edge + (v - min) / (max - min) * (width - 2 * edge)

    override fun onDraw(c: Canvas) {
        val cy = height / 2f
        val t = dp(2.5f)
        paint.color = Skin.FILL_STRONG
        box.set(edge, cy - t, width - edge, cy + t)
        c.drawRoundRect(box, t, t, paint)
        val x = xOf(value)
        val from = if (fromDetent) xOf(detent) else edge
        paint.color = Skin.ACCENT
        box.set(minOf(from, x), cy - t, maxOf(from, x), cy + t)
        c.drawRoundRect(box, t, t, paint)
        paint.color = Skin.TEXT_3
        c.drawCircle(xOf(detent), cy + dp(14f), dp(1.5f), paint)   // clear of the thumb when the value sits on it
        paint.color = Color.WHITE
        c.drawCircle(x, cy, dp(9f), paint)
    }

    private var downX = 0f
    private var downY = 0f
    private var dragging = false

    private fun valueAt(x: Float): Float {
        val v = min + ((x - edge) / (width - 2 * edge)).coerceIn(0f, 1f) * (max - min)
        return if (abs(v - detent) < (max - min) * 0.025f) detent else v
    }

    private fun move(v: Float) {
        if (v == value) return
        value = v
        invalidate()
        onChange(v, false)
    }

    /**
     * As a seek bar does inside something that scrolls: touching it changes nothing. It becomes a drag once the
     * finger has clearly moved along it (until then the page may still take the gesture as a scroll), and a
     * tap, a touch lifted where it landed, sets the value there.
     */
    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        if (!isEnabled) return false
        val slop = android.view.ViewConfiguration.get(context).scaledTouchSlop
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downX = e.x
                downY = e.y
                dragging = false
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = abs(e.x - downX)
                if (!dragging && dx > slop && dx > abs(e.y - downY)) {
                    dragging = true
                    parent?.requestDisallowInterceptTouchEvent(true)   // from here on this drag is ours
                }
                if (dragging) move(valueAt(e.x))
            }
            MotionEvent.ACTION_UP -> {
                if (!dragging && abs(e.x - downX) <= slop && abs(e.y - downY) <= slop) move(valueAt(e.x))   // a tap
                finish()
            }
            MotionEvent.ACTION_CANCEL -> finish()
        }
        return true
    }

    private fun finish() {
        parent?.requestDisallowInterceptTouchEvent(false)
        dragging = false
        onChange(value, true)
    }

    // a seek bar to anything that asks: its range, where it stands, and a step either way
    var label = ""
        set(v) { field = v; contentDescription = v }
    /** The value in words ("85%"), for a screen reader. */
    var spoken: (Float) -> String = { context.getString(R.string.percent, ((it - min) / (max - min) * 100).roundToInt()) }

    init { isFocusable = true }

    override fun getAccessibilityClassName(): CharSequence = android.widget.SeekBar::class.java.name

    override fun onInitializeAccessibilityNodeInfo(info: android.view.accessibility.AccessibilityNodeInfo) {
        super.onInitializeAccessibilityNodeInfo(info)
        info.rangeInfo = android.view.accessibility.AccessibilityNodeInfo.RangeInfo.obtain(
            android.view.accessibility.AccessibilityNodeInfo.RangeInfo.RANGE_TYPE_FLOAT, min, max, value)
        if (android.os.Build.VERSION.SDK_INT >= 30) info.stateDescription = spoken(value)
        info.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD)
        info.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD)
    }

    override fun performAccessibilityAction(action: Int, arguments: android.os.Bundle?): Boolean {
        val step = (max - min) / 20
        val to = when (action) {
            android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD -> value + step
            android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD -> value - step
            else -> return super.performAccessibilityAction(action, arguments)
        }
        val v = to.coerceIn(min, max)
        if (v != value) {   // a step, done in one: not a drag in progress followed by its end
            value = v
            invalidate()
            onChange(v, true)
        }
        return true
    }
}

/** Four rising bars, lit by signal strength (0: not drawn at all). */
fun drawBars(c: Canvas, paint: Paint, right: Float, bottom: Float, unit: Float, bars: Int, lit: Int, dim: Int) {
    if (bars <= 0) return
    for (i in 0 until 4) {
        paint.color = if (i < bars) lit else dim
        val x1 = right - (3 - i) * unit * 1.7f
        c.drawRoundRect(x1 - unit, bottom - unit * (1.4f + i), x1, bottom, unit * 0.3f, unit * 0.3f, paint)
    }
}

fun barsFor(snrDb: Float) = when {
    snrDb >= 35 -> 4
    snrDb >= 25 -> 3
    snrDb >= 15 -> 2
    snrDb > 0 -> 1
    else -> 0
}

/** One channel in the picker: its name, its frequency, and signal bars when a scan found video on it. */
class ChannelTile(ctx: Context) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val name = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Skin.MEDIUM; textSize = sp(19f) }
    private val freq = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Skin.REGULAR; textSize = sp(11.5f) }
    private val box = RectF()
    private var sel = 0f
    private var anim: ValueAnimator? = null

    var channel: Channel? = null
        set(v) { field = v; contentDescription = v?.let { context.getString(R.string.a11y_channel, it.name, it.mhz) }; invalidate() }
    var bars = 0
        set(v) { if (field != v) { field = v; invalidate() } }
    var chosen = false
        set(v) {
            if (field == v) return
            field = v
            isSelected = v
            anim?.cancel()
            val to = if (v) 1f else 0f
            if (!isLaidOut) { sel = to; invalidate(); return }
            anim = ValueAnimator.ofFloat(sel, to).apply {
                duration = 160
                addUpdateListener { sel = it.animatedValue as Float; invalidate() }
                start()
            }
        }

    init { isClickable = true; isFocusable = true }

    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(resolveSize(dpi(120f), w), resolveSize(dpi(60f), h))

    override fun onDraw(c: Canvas) {
        val ch = channel ?: return
        val r = dp(14f)
        val inset = dp(0.75f)
        box.set(inset, inset, width - inset, height - inset)
        paint.style = Paint.Style.FILL
        paint.color = Skin.mix(if (isPressed) Skin.FILL_STRONG else Skin.FILL, Color.argb(235, 255, 255, 255), sel)
        c.drawRoundRect(box, r, r, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = dp(1f)
        paint.color = Skin.mix(Skin.STROKE, Color.TRANSPARENT, sel)
        c.drawRoundRect(box, r, r, paint)
        paint.style = Paint.Style.FILL
        val left = dp(14f)
        name.color = Skin.mix(Skin.TEXT, Skin.ON_LIGHT, sel)
        freq.color = Skin.mix(Skin.TEXT_2, Color.argb(170, 16, 18, 22), sel)
        val mid = height / 2f
        c.drawText(ch.name, left, mid + dp(1f), name)
        c.drawText("${ch.mhz}", left, mid + dp(17f), freq)
        drawBars(c, paint, width - dp(13f), mid + dp(8f), dp(3.2f), bars,
            Skin.mix(Skin.ACCENT, Color.rgb(0, 150, 115), sel), Skin.mix(Skin.FILL_STRONG, Color.argb(50, 0, 0, 0), sel))
    }

    override fun drawableStateChanged() {
        super.drawableStateChanged()
        invalidate()
    }
}

/**
 * A found signal, as a small button: name (or frequency), then its signal bars, or in place of them a [note] in plain
 * words (a Wi-Fi network: "in use"). [edge]: the colour it is outlined in.
 */
@SuppressLint("ViewConstructor")
class FoundChip(
    ctx: Context, private val title: String, private val bars: Int = 0, val note: String? = null, private val edge: Int = Skin.STROKE,
) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Skin.MEDIUM; textSize = sp(13.5f); color = Skin.TEXT }
    private val small = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Skin.REGULAR; textSize = sp(12.5f); color = Skin.TEXT_3 }
    private val box = RectF()

    init { isClickable = true; contentDescription = if (note != null) ctx.getString(R.string.a11y_noted, title, note) else title }

    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(
        (text.measureText(title) + if (note != null) small.measureText(note) + dp(36f) else dp(52f)).roundToInt(), dpi(36f))

    override fun onDraw(c: Canvas) {
        val h = height.toFloat()
        box.set(dp(0.75f), dp(0.75f), width - dp(0.75f), h - dp(0.75f))
        paint.style = Paint.Style.FILL
        paint.color = if (isPressed) Skin.FILL_STRONG else Skin.FILL
        c.drawRoundRect(box, h / 2, h / 2, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = dp(1f)
        paint.color = edge
        c.drawRoundRect(box, h / 2, h / 2, paint)
        paint.style = Paint.Style.FILL
        val base = h / 2 - (text.descent() + text.ascent()) / 2
        c.drawText(title, dp(14f), base, text)
        if (note != null) c.drawText(note, dp(14f) + text.measureText(title) + dp(8f), base, small)
        else drawBars(c, paint, width - dp(13f), h / 2 + dp(6f), dp(2.6f), bars, Skin.ACCENT, Skin.FILL_STRONG)
    }

    override fun drawableStateChanged() {
        super.drawableStateChanged()
        invalidate()
    }
}

/** The arrow at the end of a section's heading: down while the section is closed, up while it is open. */
@SuppressLint("ViewConstructor")
class SectionArrow(ctx: Context, private val onChange: (Boolean) -> Unit) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(2f)
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        color = Skin.TEXT_2
    }
    private val arrow = Path()

    var isOpen = false
        private set

    init { isClickable = true; isFocusable = true; describe() }

    private fun describe() {
        if (Build.VERSION.SDK_INT >= 30)
            stateDescription = context.getString(if (isOpen) R.string.a11y_section_open else R.string.a11y_section_closed)
    }

    override fun getAccessibilityClassName(): CharSequence = android.widget.Button::class.java.name

    // as wide as a switch, so that the arrows and the switches on a page line up
    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(dpi(50f), dpi(30f))

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        val x = w / 2f
        val y = h / 2f
        arrow.rewind()
        arrow.moveTo(x - dp(6f), y - dp(3f))
        arrow.lineTo(x, y + dp(3f))
        arrow.lineTo(x + dp(6f), y - dp(3f))
    }

    override fun onDraw(c: Canvas) = c.drawPath(arrow, paint)

    override fun performClick(): Boolean {
        super.performClick()
        isOpen = !isOpen
        describe()
        animate().rotation(if (isOpen) 180f else 0f).setDuration(160).start()
        onChange(isOpen)
        return true
    }
}

/** A setting: what it is called and what it does on the left, its control on the right. */
@SuppressLint("ViewConstructor")
class SettingRow(ctx: Context, title: String, detail: String, val control: View) : LinearLayout(ctx) {
    private val titleView = label(ctx, title, 15f, Skin.TEXT, medium = true)
    val detailView = label(ctx, detail, 12.5f, Skin.TEXT_2).apply { setLineSpacing(dp(2f), 1f) }

    init {
        orientation = HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        minimumHeight = dpi(58f)
        setPadding(0, dpi(9f), 0, dpi(9f))
        val words = LinearLayout(ctx).apply { orientation = VERTICAL }
        words.addView(titleView)
        words.addView(detailView, LayoutParams(-1, -2).apply { topMargin = dpi(4f) })
        if (detail.isEmpty()) detailView.visibility = GONE
        addView(words, LayoutParams(0, -2, 1f).apply { marginEnd = dpi(20f) })
        addView(control, control.layoutParams ?: LayoutParams(-2, -2))   // a control may come with its own width
        when (control) {
            is Toggle, is SectionArrow -> {
                // the switch or the arrow alone is a small thing to hit with a gloved thumb: the whole row works it
                control.contentDescription = title
                setOnClickListener { control.performClick() }
            }
            is Segmented -> control.label = title
            is Slider -> control.label = title
        }
    }

    /** Greyed out, with the control dead (a setting that needs another one on). */
    fun setAvailable(on: Boolean) {
        isEnabled = on   // the row too: it works a switch, and a screen reader must not offer a dead row as an action
        control.isEnabled = on
        control.alpha = if (on) 1f else 0.35f
        titleView.alpha = if (on) 1f else 0.4f
        detailView.alpha = if (on) 1f else 0.4f
    }
}

/** A setting's control (a [SettingRow]'s, a slider or a choice), [width] px wide and as high as they all are. */
fun <T : View> T.sized(width: Int): T = apply { layoutParams = LinearLayout.LayoutParams(width, dpi(38f)) }

/** A hairline between settings, starting [inset] px in. */
fun divider(ctx: Context, inset: Int = 0) = View(ctx).apply {
    setBackgroundColor(Color.argb(18, 255, 255, 255))
    layoutParams = LinearLayout.LayoutParams(-1, 1).apply { marginStart = inset }
}

/**
 * Rows that come and go with the row above them on a menu page, each after its line: [views] in that order, so the last
 * is a row. As they appear they are brought into view, but never so far that the row above them leaves at the top.
 * (They are on the page itself, not in a group of their own: MenuView.peek fades the page's children one by one.)
 */
fun showRows(on: Boolean, views: List<View>) {
    val last = views.last()
    val appearing = on && last.visibility != View.VISIBLE
    for (v in views) v.visibility = if (on) View.VISIBLE else View.GONE
    if (!appearing) return
    val page = last.parent as LinearLayout
    val scroller = page.parent as ScrollView
    val above = page.getChildAt(page.indexOfChild(views.first()) - 1)
    scroller.post {
        val foot = last.bottom + page.paddingBottom
        if (foot > scroller.scrollY + scroller.height)   // (the row above clear of the fade along the top edge)
            scroller.smoothScrollTo(0, min(foot - scroller.height, above.top - scroller.verticalFadingEdgeLength))
    }
}
