package com.fpvdroid.app

import android.graphics.*
import android.text.TextPaint
import android.text.TextUtils
import android.view.Surface
import kotlin.math.roundToInt

internal fun rateLabel(hz: Float): String {
    val whole = hz.roundToInt()
    return if (hz == whole.toFloat()) "$whole Hz" else "$hz Hz"
}

/** The short label draws as a dot. Both forms still offer Stop. */
internal const val RECORDING_DOT = "REC"

internal fun recordingTime(elapsedMs: Long): String {
    val seconds = elapsedMs.coerceAtLeast(0) / 1000
    fun two(n: Long) = n.toString().padStart(2, '0')
    val hours = if (seconds >= 3600) "${seconds / 3600}:" else ""
    return "$RECORDING_DOT  $hours${two(seconds / 60 % 60)}:${two(seconds % 60)}"
}

/** The quick controls and the DVR tab offer the same action. While the clip is saved both buttons are idle. */
internal enum class RecorderAction(val quick: String, val tile: String = quick) {
    RECORD("Record"), STOP("Stop recording", "Stop"), SAVING("Saving")
}

/** A change of the elapsed time between pressing and releasing leaves the action the same. */
internal val String.recorderAction: RecorderAction get() = when {
    isEmpty() -> RecorderAction.RECORD
    startsWith(RECORDING_DOT) -> RecorderAction.STOP
    else -> RecorderAction.SAVING
}

/** On USB 2 the radio stays idle after an HDZero tune, even with a transmitter on the channel. */
internal fun hdZeroNeedsUsb3(hdzero: Boolean, channelMhz: Int, usb2: Boolean, mode: RadioStatus.Mode?) =
    hdzero && channelMhz > 0 && usb2 && (mode == null || mode == RadioStatus.Mode.IDLE)

/**
 * The activity's snapshot of the menu and the words over the picture. The XR thread can still be showing
 * an earlier snapshot while [QuestHud] draws this one.
 */
internal data class PanelState(
    val menu: Boolean = false,
    /** Controller selection in the quick controls or index in [OptionsPage.tiles]. */
    val row: Int = 0,
    val size: Int = 1,
    val rateIndex: Int = 0,
    val values: List<String> = emptyList(),
    val status: String = "",
    val locked: Boolean = false,
    /** Empty when idle, the timer or [RECORDING_DOT] while recording, then the saving message. */
    val recording: String = "",
    val message: String = "",
    val snr: String = "",
    val fps: String = "",
    val action: String = "",
    val room: RoomView = RoomView.OFF,
    val requestRoom: Boolean = false,
    val vsync: Boolean = false,
    val wide: Boolean = false,
    /** The settings page, null for the quick controls or the full-screen picture. */
    val page: OptionsPage? = null,
    val flight: String = "",
    val notice: String = "",
    val capture: String = "",
    val stalled: Boolean = false,
    val reconnecting: Boolean = false,
    val disconnected: Boolean = false,
    val leftHand: Boolean = false,
    val checkingUsb: Boolean = false,
    val handFlags: Int = 0
) {
    fun hudVisible(hint: Boolean) = menu || hint || stalled || reconnecting || disconnected ||
        recording.isNotEmpty() || flight.isNotEmpty() || capture.isNotEmpty() || notice.isNotEmpty()

    // A format change can crop the picture between sampling a hand and submitting the frame.
    private fun onPicture(x: Int, y: Int) = (wide || x in 200..1399) && pinchTarget(false, x, y) >= 0

    fun controlsHintAt(x: Int, y: Int) = !menu && onPicture(x, y) && !captureAt(x, y)

    /** Use the handle's own hint only when no other words or warnings need the panel. */
    fun hintOnHandle(hint: Boolean, warn: Boolean) = hint && !warn && !hudVisible(false)

    /** The decoder can still report lock when the last row is stale. The XR thread supplies [warn] each frame. */
    fun forDisplay(warn: Boolean) = when {
        menu && locked && warn -> copy(status = "VIDEO STALLED", locked = false, fps = "—", stalled = true)
        warn != stalled -> copy(stalled = warn)
        else -> this
    }

    // A detached adapter can turn Scan into Test pattern during a pinch.
    fun accepts(target: Int, shown: PanelState?): Boolean = when (target) {
        8 -> action.isNotEmpty() && shown?.action == action
        9 -> recording.recorderAction != RecorderAction.SAVING &&
            recording.recorderAction == shown?.recording?.recorderAction
        11 -> !menu || room != RoomView.UNAVAILABLE
        else -> true
    }

    fun captureAt(x: Int, y: Int) = !menu && capture.isNotEmpty() && x in 226..519 && y in 785..875

    /** A release may drift within a tile. Its step direction or graph point comes from pinch-down. */
    fun sameTarget(x: Int, y: Int, endX: Int, endY: Int): Boolean = when {
        !menu -> onPicture(endX, endY) && captureAt(x, y) == captureAt(endX, endY)
        page != null -> page.target(x, y) == page.target(endX, endY)
        else -> pinchTarget(true, x, y) == pinchTarget(true, endX, endY)
    }

    /** Whether the control under the finger still does the same thing. Other tiles and timers can change. */
    fun sameControl(other: PanelState, x: Int, y: Int): Boolean {
        if (menu != other.menu || leftHand != other.leftHand) return false
        if (!menu) return onPicture(x, y) && other.onPicture(x, y) &&
            ((!captureAt(x, y) && !other.captureAt(x, y)) || capture == other.capture)
        if (page != null) return page.matches(other.page, page.target(x, y))
        if (other.page != null) return false
        val target = pinchTarget(true, x, y)
        return when (target) {
            in 0..6 -> target in values.indices && values[target] == other.values.getOrNull(target)
            11 -> room != RoomView.UNAVAILABLE && room == other.room && requestRoom == other.requestRoom
            12 -> vsync == other.vsync
            else -> target >= 0 && other.accepts(target, this)
        }
    }

    /**
     * Check the controller selection again on the activity thread. [shown] is the submitted layer and
     * [current] the activity's state by the time the key reaches it. The focus can move between the two.
     */
    fun controllerAccepts(keys: Int, shown: PanelState?, hover: Int, current: PanelState): Boolean {
        if (keys == 16) return true // Placement already succeeded. The notice targets no control.
        if (BuildConfig.QUEST_TOOLS && keys and (4 or 8) != 0 &&
            (checkingUsb || shown?.checkingUsb == true || current.checkingUsb)) return false
        if (menu != current.menu) return false
        // Match QuestActivity.controls. Back and settings navigation take precedence over X and Y.
        val shortcut = when {
            keys and 2 != 0 || page != null && keys and (128 or 256 or 97) != 0 -> null
            keys and 4 != 0 -> 8
            keys and 8 != 0 -> 9
            else -> null
        }
        if (shortcut != null) {
            if (!accepts(shortcut, current)) return false
            // Only the quick menu paints the X action. Other layers can reuse an older snapshot.
            if (shown != null && (shortcut == 9 || menu && page == null) && !accepts(shortcut, shown)) return false
        }
        if (!menu) return true
        if (shown?.menu != true) return false
        if (page == null && (shown.page != null || current.page != null)) return false
        if (shortcut != null || keys and 97 == 0 || keys and (2 or 128 or 256) != 0) {
            // Navigation and shortcuts belong to the page even when a live reading changes.
            return page == null || (page.section == shown.page?.section && page.section == current.page?.section &&
                page.editing == shown.page?.editing && page.editing == current.page?.editing)
        }
        if (row != shown.row || row != current.row || hover != controllerTarget(row, page)) return false
        if (page != null) {
            if (!page.matches(shown.page, row) || !page.matches(current.page, row)) return false
            // Deflecting the stick must never authorize deletion.
            val tile = page.tiles[row]
            return tile.enabled && (tile.action != Option.ACCEPT || !tile.warning || keys == 1)
        }
        return when (row) {
            in 0..6 -> row in values.indices && values[row] == shown.values.getOrNull(row) &&
                values[row] == current.values.getOrNull(row)
            8 -> requestRoom == shown.requestRoom && requestRoom == current.requestRoom
            9 -> vsync == shown.vsync && vsync == current.vsync
            else -> true
        }
    }

    /** The layer flags and refresh rate index read by the frame loop in quest.cpp. */
    fun options(recenter: Boolean, showPanel: Boolean = hudVisible(false)) = size or (if (menu) 4 else 0) or
        (if (recenter) 8 else 0) or (if (requestRoom) 16 else 0) or
        (if (showPanel) 32 else 0) or (if (!menu && !wide) 64 else 0) or (rateIndex shl 7) or
        (if (leftHand) 1 shl 23 else 0)
}

/**
 * The states reported by Passthrough::status, in native order. The pilot can still have passthrough
 * switched on while the runtime is recovering.
 */
internal enum class RoomView {
    UNAVAILABLE, OFF, ON, FAILED, RECOVERING;

    fun label(requested: Boolean): String = when {
        this == UNAVAILABLE -> "N/A"
        this == ON -> "On"
        !requested -> "Off"
        this == RECOVERING -> "Recovering"
        else -> "Starting"
    }
}

/**
 * The control under the fingers when a pinch begins. Keep it only while the submitted layer and the
 * activity agree on that control. Once cancelled, a pinch stays cancelled until release.
 */
internal class QuestPress {
    private var held = false
    private var original: PanelState? = null
    // Resolve the point on the graph the pilot pressed, even if a new sweep has arrived.
    fun pressedPage(submitted: PanelState?) = (if (held) original else submitted)?.page

    var startX = -1
        private set
    var startY = -1
        private set

    fun update(
        holding: Boolean,
        trigger: Boolean,
        x: Int,
        y: Int,
        current: PanelState,
        submitted: PanelState?
    ): Boolean {
        if (!holding && !held && !trigger) return false
        // A direct tap starts and finishes on the same frame.
        if (!held) {
            startX = x
            startY = y
        }
        // Only bare video is actionable without a submitted layer.
        val shown = submitted ?: current.takeIf { !it.menu && !it.captureAt(startX, startY) }
        val start = if (held) original else shown
        held = holding
        if (start == null || shown == null || x < 0 || y < 0 ||
            !start.sameControl(current, startX, startY) ||
            (start !== shown && current !== shown && !start.sameControl(shown, startX, startY))) {
            original = null
            return false
        }
        original = if (holding) start else null
        if (!trigger || (x == startX && y == startY)) return trigger
        return current.sameTarget(startX, startY, x, y) &&
            (current === shown || shown.sameTarget(startX, startY, x, y))
    }
}

/** The stick skips three quick controls that have their own buttons on the controller. */
private fun controllerTarget(row: Int, page: OptionsPage?) =
    if (page == null && row >= 8) row + 3 else row

/** Hand aiming cancels persistent stick focus, including over gaps and the preview. */
internal class QuestFocus {
    private var controller = false

    fun target(menu: Boolean, row: Int, x: Int, y: Int, buttons: Int, page: OptionsPage? = null): Int {
        if (x >= 0) controller = false
        else if (buttons != 0) controller = true
        if (!menu) return -1
        if (controller) return controllerTarget(row, page)
        return page?.target(x, y) ?: pinchTarget(true, x, y)
    }
}

/** Three 2 m squares in native tile order: untracked, above, below. There is no fixed viewing direction. */
internal fun drawActivationPlane(canvas: Canvas) {
    canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
    val ink = Paint(Paint.ANTI_ALIAS_FLAG)
    val step = 512f / 20 // 10 cm
    val rim = 9.5f * step
    fun fade(color: Int) = RadialGradient(
        0f, 0f, rim, intArrayOf(color, color, color and 0x00ffffff), floatArrayOf(0f, .72f, 1f), Shader.TileMode.CLAMP
    )

    val colors = intArrayOf(0xffeef4fa.toInt(), 0xff62edd0.toInt(), 0xffffc471.toInt())
    for ((tile, color) in colors.withIndex()) {
        canvas.save()
        canvas.translate(tile * 512f + 256f, 256f)

        // A light shade behind the lines keeps the grid legible over bright passthrough.
        ink.style = Paint.Style.FILL
        ink.shader = fade(0xff0c131e.toInt())
        ink.alpha = 36
        canvas.drawCircle(0f, 0f, rim, ink)

        ink.style = Paint.Style.STROKE
        ink.shader = fade(color)
        for (i in -9..9) {
            if (i == 0) continue
            val major = i % 5 == 0
            ink.strokeWidth = if (major) 1.8f else 1.25f
            ink.alpha = if (major) 92 else 64
            val p = i * step
            canvas.drawLine(p, -rim, p, rim, ink)
            canvas.drawLine(-rim, p, rim, p, ink)
        }
        // Leave a gap around the centre mark.
        ink.strokeWidth = 2f
        ink.alpha = 100
        repeat(4) {
            canvas.drawLine(0f, 20f, 0f, rim, ink)
            canvas.rotate(90f)
        }

        ink.shader = null
        ink.color = color
        ink.alpha = 88
        ink.strokeWidth = 1.5f
        canvas.drawCircle(0f, 0f, 5 * step, ink)
        ink.alpha = 136
        ink.strokeWidth = 2.5f
        canvas.drawCircle(0f, 0f, rim, ink)
        canvas.drawCircle(0f, 0f, 14f, ink)
        ink.style = Paint.Style.FILL
        ink.alpha = 176
        canvas.drawCircle(0f, 0f, 4f, ink)
        canvas.restore()
    }
}

/**
 * The menu and the words over the picture, drawn on a 1600 by 900 canvas. [pinchTarget] and [Tile] use
 * the same coordinates whatever the resolution of the surface. The video has its own layer beneath this one.
 */
internal class QuestPanel {
    private val ink = TextPaint(Paint.ANTI_ALIAS_FLAG)
    private val textBounds = Rect()
    private val clear = PorterDuffXfermode(PorterDuff.Mode.CLEAR)
    private var spectrumLine: Path? = null
    private val medium = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    private val bold = Typeface.create("sans-serif", Typeface.BOLD)
    private val white = 0xffeef4fa.toInt()
    private val muted = 0xffa0b4c7.toInt()
    private val dark = 0xff0c131e.toInt()
    private val mint = 0xff62edd0.toInt()
    private val amber = 0xffffc471.toInt()
    private val labels = listOf("Band", "Channel", "System", "Camera", "Screen", "Refresh", "Antennas", "Watch")

    fun draw(surface: Surface, state: PanelState, rate: Float, hover: Int, showHint: Boolean) {
        val canvas = surface.lockCanvas(null)
        try {
            draw(canvas, state, rate, hover, showHint)
        } finally {
            surface.unlockCanvasAndPost(canvas)
        }
    }

    fun draw(canvas: Canvas, state: PanelState, rate: Float, hover: Int = -1, showHint: Boolean = false) {
        canvas.save()
        canvas.scale(canvas.width / 1600f, canvas.height / 900f)
        // Both menus fill the entire layer before cutting out any preview.
        if (state.menu) canvas.drawColor(dark)
        else canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
        canvas.render(state, rate, hover, showHint)
        canvas.restore()
    }

    private fun Canvas.box(x: Int, y: Int, w: Int, h: Int, radius: Float, color: Int) {
        ink.color = color
        drawRoundRect(x.toFloat(), y.toFloat(), (x + w).toFloat(), (y + h).toFloat(), radius, radius, ink)
    }

    private fun Canvas.label(
        text: String,
        x: Int,
        y: Int,
        size: Int,
        color: Int = white,
        right: Boolean = false,
        max: Int = 1500,
        centered: Boolean = false
    ) {
        ink.color = color
        ink.textSize = size.toFloat()
        ink.typeface = if (size >= 36) bold else medium
        ink.textAlign = if (right) Paint.Align.RIGHT else Paint.Align.LEFT
        val shown = TextUtils.ellipsize(text, ink, max.toFloat(), TextUtils.TruncateAt.END).toString()
        if (centered) {
            // Center the visible letters, including descenders in "Saving clip".
            ink.getTextBounds(shown, 0, shown.length, textBounds)
            drawText(shown, x - textBounds.exactCenterX(), y - textBounds.exactCenterY(), ink)
        } else drawText(shown, x.toFloat(), y.toFloat(), ink)
    }

    private fun Canvas.controlsHint(top: Int = 806) {
        box(575, top, 450, 65, 28f, 0xe7101b29.toInt())
        label("Tap or pinch for controls", 615, top + 44, 30, max = 370)
    }

    /**
     * Paint the four tiles once per surface. WindowPlacement::positionHandle selects the plain handle
     * or the hint with the handle at one of three widths. The handle lies below the picture at y = 972.
     */
    fun drawHandles(c: Canvas) {
        c.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)

        fun handle(cx: Float, cy: Float, width: Float) {
            c.save()
            c.translate(cx, cy)
            c.scale(width / 512f, width / 512f)
            ink.color = 0xee162232.toInt()
            c.drawRoundRect(-256f, -32f, 256f, 32f, 32f, 32f, ink)
            ink.color = 0xffbcece5.toInt()
            c.drawRoundRect(-238f, -16f, 238f, 16f, 16f, 16f, ink)
            c.restore()
        }

        handle(256f, 112f, 512f)
        for ((i, width) in intArrayOf(288, 368, 400).withIndex()) {
            c.save()
            c.translate(512f * (i + 1) - 544f, -788f)
            c.controlsHint()
            handle(800f, 972f, width.toFloat())
            c.restore()
        }
    }

    private fun Canvas.settings(s: PanelState, p: OptionsPage, hz: Float, hover: Int) {
        if (p.editing) {
            label(p.caption, 60, 104, 44, white, max = 1460)
            if (p.tiles.size == 2) {
                label("Remove oldest clips?", 150, 413, 44, amber)
                label("This change also applies to future recordings.", 150, 479, 31, muted)
            }
        } else {
            label("Settings", 60, 85, 46)
            label(s.status, 310, 82, 26, if (s.locked) mint else muted, max = 362)
            label(rateLabel(hz), 1160, 83, 28, muted, true)
        }
        p.tiles.forEachIndexed { i, t ->
            val focus = t.enabled && hover == i
            val x = t.left
            val y = t.top
            val w = t.width
            val h = t.height
            val tint = if (!t.enabled) muted else if (t.warning) amber else mint
            val bg = when {
                focus -> tint
                t.selected && t.warning -> 0xff493b2c.toInt()
                t.selected -> 0xff16433f.toInt()
                t.action == Option.TAB -> 0xff111d2b.toInt()
                else -> 0xff192839.toInt()
            }
            val fg = if (focus) dark else if (t.selected || !t.enabled) tint else white
            if (focus) box(x - 4, y - 4, w + 8, h + 8, 21f, white)
            box(x, y, w, h, 17f, bg)
            when {
                t.action == Option.GRAPH -> spectrum(t, p)
                t.value.isEmpty() -> {
                    ink.textSize = 31f
                    ink.typeface = medium
                    label(t.title, x + (w - ink.measureText(t.title)).toInt() / 2, y + h / 2 + 11, 31, fg)
                }

                w > 500 -> {
                    val pad = if (t.stepper) 65 else 30
                    if (t.stepper) {
                        label("‹", x + 20, y + 69, 42, fg)
                        label("›", x + w - 40, y + 69, 42, fg)
                    }
                    label(t.title, x + pad, y + 68, 32, fg, max = 342)
                    label(t.value, x + w - pad, y + 68, 31, if (focus) dark else tint, true, 250)
                }

                else -> {
                    val pad = if (t.stepper) 56 else 24
                    if (t.stepper) {
                        label("‹", x + 16, y + 66, 40, fg)
                        label("›", x + w - 36, y + 66, 40, fg)
                    }
                    label(t.title, x + pad, y + 43, 30, fg, max = w - 2 * pad)
                    label(
                        t.value, x + pad, y + 83, 27,
                        if (focus) dark else if (t.warning || t.selected) tint else muted, max = w - 2 * pad
                    )
                }
            }
        }
        if (!p.editing && p.section == Section.SIGNAL && p.tiles.none { it.action == Option.USB_CHECK }) {
            p.caption.lines().take(3).forEachIndexed { i, line ->
                label(line, 68, 665 + i * 36, 26, muted, max = 1460)
            }
        } else if (!p.editing && p.caption.isNotEmpty()) {
            label(p.caption, 65, 776, 26, muted, max = 1460)
        }
        val tile = p.tiles.getOrNull(hover)
        if (BuildConfig.QUEST_TOOLS && tile?.action == Option.USB_CHECK && !s.checkingUsb && s.notice.isEmpty()) {
            // Keep the status caption visible while wrapping the measurements and advice below it.
            var text = tile.help
            ink.textSize = 24f
            ink.typeface = medium
            for (y in 808..872 step 32) {
                val fit = ink.breakText(text, true, 1090f, null)
                if (fit == text.length || y == 872) {
                    label(text, 65, y, 24, muted, max = 1090)
                    break
                }
                val end = text.lastIndexOf(' ', fit).takeIf { it > 0 } ?: fit
                label(text.substring(0, end), 65, y, 24, muted, max = 1090)
                text = text.substring(end).trimStart()
            }
            return
        }
        val help = tile?.help.orEmpty().ifEmpty { p.description }
        label(
            s.notice.ifEmpty { help }, 65, 836, 29, if (s.notice.isEmpty()) muted else mint,
            max = if (p.section == Section.CHANNEL || (BuildConfig.QUEST_TOOLS && p.section == Section.SIGNAL))
                1090 else 1460
        )
    }

    /** Draw on the same horizontal scale that [QuestOptions.graphSpot] uses for taps. */
    private fun Canvas.spectrum(tile: Tile, page: OptionsPage) {
        val x = tile.left
        val y = tile.top
        val w = tile.width
        box(x + 3, y + 3, w - 6, tile.height - 6, 14f, 0xff101d2a.toInt())
        val (lo, hi) = requireNotNull(page.plan).span
        val data = page.graph
        val startX = tile.graphLeft
        val span = tile.graphWidth
        fun px(mhz: Double) = startX + ((mhz - lo) / (hi - lo) * span).roundToInt()
        val bottom = y + 187
        save()
        clipRect(x + 20, y + 4, x + w - 20, bottom + 1)
        for (i in 0..3) box(startX, bottom - i * 41, span, 2, 0f, 0xff26394b.toInt())
        data?.signals?.forEach { sig ->
            box(
                px(sig.loMhz), y + 35, (px(sig.hiMhz) - px(sig.loMhz)).coerceAtLeast(1), 152, 0f,
                if (sig.active) 0x38ffa64a else 0x278da8cc
            )
        }
        if (data != null && data.atMhz > 0) box(px(data.atMhz), y + 35, 4, 152, 0f, amber)

        var end = -100
        page.plan.markers.sortedBy { it.mhz }.forEach { m ->
            val pos = px(m.mhz)
            box(pos, y + 40, 2, 147, 0f, 0xff3a566e.toInt())
            if (pos >= end) {
                val start = (pos - 18).coerceIn(startX, x + w - 110)
                label(m.name, start, y + 31, 22, muted, max = 86)
                end = start + 76
            }
        }

        if (data == null || data.empty) {
            label("No spectrum data", x + 580, y + 124, 34, muted)
        } else {
            val line = spectrumLine?.apply { rewind() } ?: Path().also { spectrumLine = it }
            var start = true
            data.db.forEachIndexed { i, db ->
                // Leave a break in the trace where the sweep has no reading.
                if (!db.isFinite()) start = true
                else {
                    val xx = px(data.firstMhz + i * data.binMhz).toFloat()
                    val yy = bottom - db.coerceIn(0f, 50f) * 2.85f
                    if (start) line.moveTo(xx, yy) else line.lineTo(xx, yy)
                    start = false
                }
            }
            ink.style = Paint.Style.STROKE
            ink.strokeWidth = 3f
            ink.color = mint
            drawPath(line, ink)
            ink.style = Paint.Style.FILL
        }
        restore()
        label("$lo MHz", startX, y + 224, 24, muted)
        label("Signal above noise    /    0–50 dB", x + 535, y + 224, 24, muted)
        label("$hi MHz", startX + span, y + 224, 24, muted, true)
    }

    private fun Canvas.render(s: PanelState, hz: Float, hover: Int, showHint: Boolean) {
        if (s.menu && s.page != null) {
            settings(s, s.page, hz, hover)
        } else if (s.menu) {
            // Cut through to the receiver preview on the lower composition layer.
            ink.xfermode = clear
            // The receiver fits 4:3 into the middle of the 16:9 preview.
            if (s.wide) box(680, 130, 860, 483, 15f, Color.BLACK)
            else box(788, 130, 644, 483, 15f, Color.BLACK)
            ink.xfermode = null

            for (i in 0..3) box(62 + i * 14, 78 - i * 10, 9, 12 + i * 10, 4f, mint)
            label("fpvDROID", 134, 89, 46)
            label("XR", 374, 89, 30, mint)
            box(457, 32, 213, 76, 18f, if (hover == 13) mint else 0xff203447.toInt())
            label("Settings", 494, 81, 31, if (hover == 13) dark else white)
            val selectedVsync = hover == 12
            box(980, 32, 260, 76, 18f, if (selectedVsync) mint else 0xff203447.toInt())
            label("Vsync", 1004, 81, 30, if (selectedVsync) dark else white)
            box(1128, 47, 88, 46, 23f, if (!s.vsync) 0xff51647a.toInt() else if (selectedVsync) dark else mint)
            ink.color = if (s.vsync && !selectedVsync) dark else white
            drawCircle(if (s.vsync) 1193f else 1151f, 70f, 17f, ink)

            // Keep the exact rate and a gap to Vsync even for fractional runtimes.
            val rate = rateLabel(hz)
            val display = "DISPLAY    $rate"
            ink.textSize = 29f
            ink.typeface = medium
            label(if (ink.measureText(display) <= 280f) display else rate, 1540, 85, 29, muted, true)

            labels.forEachIndexed { i, title ->
                val y = 130 + 80 * i
                val selected = hover == i
                if (selected) box(56, y - 4, 573, 80, 17f, white)
                box(60, y, 565, 72, 13f, if (selected) mint else 0xff162232.toInt())
                val color = if (selected) dark else white
                if (i != 7) {
                    label("‹", 83, y + 49, 40, color)
                    label("›", 584, y + 49, 40, color)
                    label(title, 133, y + 47, 30, if (selected) dark else muted)
                    label(s.values[i], 550, y + 47, 30, color, true, 252)
                } else label("Watch full screen", 212, y + 47, 32, color)
            }

            label(s.status, 680, 674, 34, if (s.locked) mint else amber, max = 498)
            label(s.snr + "     " + s.fps, 1540, 674, 31, white, true)
            label(s.message, 680, 731, 30, muted, max = 860)
            for (i in 0..3) {
                val title = when (i) {
                    0 -> s.action
                    1 -> s.recording.recorderAction.quick
                    2 -> "Recenter"
                    else -> "Passthrough"
                }
                val x = 60 + i * 375
                val enabledAction = s.accepts(i + 8, s)
                val selected = enabledAction && hover == i + 8
                box(x, 790, 355, 84, 18f, if (selected) mint else 0xff203447.toInt())
                if (i != 3) label(
                    title.ifEmpty { "Connecting…" }, x + 36, 843, 32,
                    if (!enabledAction) muted else if (selected) dark else mint, max = 286
                )
                else {
                    val enabled = s.room == RoomView.ON
                    val available = s.room != RoomView.UNAVAILABLE
                    label(title, x + 21, 843, 30, if (selected) dark else if (available) white else muted)
                    if (s.requestRoom && s.room == RoomView.RECOVERING) {
                        label("Retrying", x + 336, 842, 23, if (selected) dark else white, true)
                    } else if (available) {
                        box(x + 245, 809, 88, 46, 23f, if (enabled) {
                            if (selected) dark else mint
                        } else 0xff51647a.toInt())
                        ink.color = if (enabled && !selected) dark else white
                        drawCircle(x + (if (enabled) 310f else 268f), 832f, 17f, ink)
                    } else label("N/A", x + 326, 842, 25, if (selected) dark else muted, true)
                }
            }
        } else if (s.disconnected || s.stalled || s.reconnecting) {
            val text = when {
                s.disconnected -> "RECEIVER OFFLINE"
                s.reconnecting -> "RECONNECTING"
                else -> "VIDEO STALLED"
            }
            box(562, 790, 476, 82, 22f, 0xf3311c12.toInt())
            ink.color = amber
            drawCircle(602f, 831f, 10f, ink)
            label(text, 634, 844, 37, amber, max = 380)
        } else if (s.notice.isNotEmpty()) {
            // Stay inside the 4:3 crop and clear of the optional IQ button.
            val left = if (s.capture.isEmpty()) 330 else 544
            box(left, 806, 1270 - left, 65, 22f, 0xf0101b29.toInt())
            label(s.notice, (left + 1270) / 2, 839, 29, white, max = 1222 - left, centered = true)
        }

        if (!s.menu && showHint) {
            val occupied = s.disconnected || s.stalled || s.reconnecting || s.notice.isNotEmpty()
            controlsHint(if (occupied) 710 else 806)
        }
        if (!s.menu && s.capture.isNotEmpty()) {
            box(226, 785, 294, 91, 22f, 0xe7101b29.toInt())
            label(s.capture, 261, 842, 32, mint, max = 230)
        }
        if (!s.menu && s.flight.isNotEmpty()) {
            box(226, 24, 1148, 60, 20f, 0xdd101b29.toInt())
            label(s.flight, 248, 65, 28, white, max = if (s.recording.isEmpty()) 1100 else 850)
        }
        if (s.recording == RECORDING_DOT) {
            // Fullscreen 4:3 crops 200 pixels off each side. Keep the dot inside the picture.
            val inFlightBar = !s.menu && !s.wide && s.flight.isNotEmpty()
            val x = when {
                inFlightBar -> 1344f
                s.menu || s.wide -> 1568f
                else -> 1368f
            }
            val y = when {
                inFlightBar -> 54f
                s.menu -> 70f
                else -> 32f
            }
            ink.color = dark
            drawCircle(x, y, 15f, ink)
            ink.color = 0xffff4444.toInt()
            drawCircle(x, y, 11f, ink)
        } else if (s.recording.isNotEmpty() && s.page?.editing != true) {
            if (!s.menu && s.flight.isNotEmpty()) {
                label(s.recording, 1348, 65, 28, 0xffff766d.toInt(), true)
                return
            }
            // The quick controls leave a gap between Settings and Vsync. Fullscreen uses the picture center.
            val center = when {
                !s.menu -> 800
                s.page == null -> 825
                else -> 816
            }
            box(center - 140, 40, 280, 60, 26f, dark)
            label(s.recording, center, 70, 30, 0xffff766d.toInt(), max = 232, centered = true)
        }
    }
}

/** Quick control at ([x], [y]) in panel pixels, or -1 in a gap. The full-screen picture opens the menu. */
internal fun pinchTarget(menu: Boolean, x: Int, y: Int): Int {
    if (x !in 0..1599 || y !in 0..899) return -1
    if (!menu) return 11
    if (x in 457..669 && y in 32..107) return 13
    if (x in 980..1239 && y in 32..107) return 12
    if (x in 60..624 && y in 130..769 && (y - 130) % 80 < 72) return (y - 130) / 80
    if (y in 790..873 && x in 60..1539 && (x - 60) % 375 < 355) return 8 + (x - 60) / 375
    return -1
}
