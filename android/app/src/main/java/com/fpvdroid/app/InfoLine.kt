package com.fpvdroid.app

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.RectF
import android.graphics.drawable.Drawable
import android.os.SystemClock
import android.text.Layout
import android.text.SpannableString
import android.text.Spanned
import android.text.format.DateUtils
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan
import android.view.Gravity
import android.view.ViewGroup
import android.widget.TextView
import java.util.Locale
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * The info section of the picture while it fills the screen (the menu closed): what is watched and how well it
 * arrives, in a few figures ([WatchInfo]), in two groups, and the Record button ([RecordButton]) with, while a clip
 * runs, its time. The channel's: its name, frequency, the VTX's measured offset from it (on a USB 2 link: that it is
 * one) and the picture's format, then the phone's battery and heat. The link's: each antenna's signal, how much of the
 * picture and of the adapter's stream arrives, the processing's load, the stream's sample rate, and the gain. A figure
 * that is not as it should be turns amber, or red ([Levels]).
 *
 * It keeps to the screen's black ([InfoPlace]): the channel's column up from the foot of the left bar, the link's up
 * from the foot of the right bar against the screen's edge; all in one bar where a cutout leaves only one; or a line
 * under the picture, the channel's figures from the screen's left edge and the link's to its right edge, the same gaps
 * within each group on every screen and what room is over between them. A picture that fills the screen has the line
 * over its foot. The Record button and its time are at the top, level with the status line, which ends short of it
 * ([recordReach]): over the column it heads, or at the right with a line.
 *
 * Nothing moves as the figures change. Each has its place for as long as the section is up, as large as the figure's
 * widest value (its template: the digits all of one width, "tnum") or as it has been, whichever is the more, and a
 * figure that goes (the offset no longer measured, the format with no picture locked) leaves its place empty. The
 * figures the watch may have hold theirs from the start ([Hold]), the rest (the second antenna, the gain while
 * automatic: there or not from the watch's start) from when they first come; and the places are laid out afresh each
 * time the section comes. (A value on the right grows to the left, from the screen's edge.) Where there is not room
 * for every figure, the one of the highest rank gives way, and so on (gain, the format, load, heat, the offset, the
 * rate ...: the battery, the antennas, the picture's share and the channel go last).
 *
 * The View tab's Fullscreen Info ([InfoDetail]) has all the figures, the few that go last (to [MINIMAL_RANK]: the
 * channel, the antennas, the picture's share and the phone's battery), or none: the Record button stays whatever it is.
 *
 * Under the Record button is the IQ capture's, where the Signal tab's Developer options have it ([CaptureButton]).
 *
 * It lies over the whole screen, but only those buttons take a touch: anywhere else a tap is a tap on the picture.
 * With goggles on there is no section, nor its button: it would lie across the two eyes' pictures, half in each. (A
 * clip is then started and saved by Auto-record, or before the goggles are put on.)
 */
@SuppressLint("ViewConstructor")
internal class InfoLine(ctx: Context, onRecord: () -> Unit) : ViewGroup(ctx) {
    /**
     * A figure's words: its [number] as the app writes it (or a name: the channel's, the format), placed in [format] (a
     * string with one %1$s) where it has one. The words before the number are its name ("Lock", "USB"), those after it
     * its unit (dB, %, MHz): both drawn smaller ([styled]).
     */
    class Words(val number: String, val format: Int? = null)

    /** From when a figure's place is held while the section is up: from the start ... */
    enum class Hold {
        ALWAYS,
        /** ... or from when it first has words (the second antenna, the gain while automatic). */
        SEEN,
    }

    /**
     * A figure: whether it is the link's ([link]: on the right, in its column or the line), its [rank] (the highest
     * gives way first, the lowest are Fullscreen Info's Minimal), when its place is held ([hold]), and its widest words
     * ([template]; null: none known, its place is as large as it has been). While the section is up it keeps its place
     * ([placeW] x [placeH]), and knows whether it has had words ([seen]) and has no room ([dropped]).
     */
    @SuppressLint("ViewConstructor")
    inner class Figure(val link: Boolean, val rank: Int, private val hold: Hold, size: Float, medium: Boolean,
                       private val template: () -> Words?) : TextView(context) {
        var placeW = 0
        var placeH = 0
        var seen = false
        var dropped = false

        init {
            asLabel("", size, Skin.TEXT, medium).overPicture()
            visibility = GONE
            maxLines = 2
            fontFeatureSettings = "tnum"   // every digit one width: a number that changes keeps its length
        }

        val on get() = visibility != GONE
        /** The Fullscreen Info setting has it ([detail]). */
        val wanted get() = when (detail) {
            InfoDetail.NONE -> false
            InfoDetail.MINIMAL -> rank <= MINIMAL_RANK
            InfoDetail.FULL -> true
        }
        /** It has a place ... */
        val placed get() = wanted && when (hold) {
            Hold.ALWAYS -> true
            Hold.SEEN -> seen
        }
        /** ... and room for it. */
        val laid get() = placed && !dropped

        fun forget() {
            placeW = 0
            placeH = 0
            seen = false
            dropped = false
        }

        /** [words] ([color] as it is, amber or red by [level]), their name and unit as [styled] has them; none: it goes. */
        fun say(given: Words?, color: Int = Skin.TEXT, level: Level? = null) {
            val words = given?.takeIf { wanted }
            val c = when (level) {
                Level.BAD -> Skin.ERROR
                Level.LOW -> Skin.WARN
                else -> color
            }
            // (the unit's colour is the figure's: styled again when that changes)
            if (words != null) {
                val shown = styled(words, c)
                if (text.toString() != shown.toString() || currentTextColor != c) text = shown
            }
            visibility = if (words == null) GONE else VISIBLE
            if (currentTextColor != c) setTextColor(c)
        }

        /** Its place, in a column [room] px across, or (null) in the line, where it is on one line however wide. */
        fun measurePlace(room: Int?) {
            if (on) seen = true
            if (!placed) return
            val free = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
            if (on) measure(room?.let { MeasureSpec.makeMeasureSpec(it, MeasureSpec.AT_MOST) } ?: free, free)
            val across = room ?: Int.MAX_VALUE
            val widest = template()?.let { widthOf(it) } ?: 0
            val lines = if (widest > across) 2 else 1
            placeW = maxOf(placeW, if (on) measuredWidth else 0, min(widest, across))
            placeH = maxOf(placeH, if (on) measuredHeight else 0, lines * textLine())
        }

        /** How wide [words] are here (its size, its digits, its name and unit as [styled] has them, its battery sign). */
        private fun widthOf(words: Words) =
            ceil(Layout.getDesiredWidth(styled(words, currentTextColor), paint)).toInt() + totalPaddingLeft + totalPaddingRight
    }

    private val all = ArrayList<Figure>()
    private var hdzero = false   // the watch's: the signal's figure is HDZero's corrupt blocks, else analog's lock
    /** How much of the section the Fullscreen Info setting asks for ([Figure.wanted]); another lays the places out afresh. */
    private var detail = InfoDetail.FULL
        set(v) {
            if (v == field) return
            field = v
            forget()
            requestLayout()
        }

    private fun figure(link: Boolean, rank: Int, hold: Hold = Hold.ALWAYS, size: Float = TEXT_SP, medium: Boolean = false,
                       template: () -> Words?) = Figure(link, rank, hold, size, medium, template).also {
        all += it
        addView(it)
    }

    // the channel's, top down, and the phone's under it
    val channel = figure(link = false, rank = 0, size = CHANNEL_SP, medium = true) { Words("W8") }
    val mhz = figure(link = false, rank = 6) { Words("5888", R.string.info_mhz) }
    val offset = figure(link = false, rank = 8) { Words("\u22128.8", R.string.info_mhz) }
    val format = figure(link = false, rank = 11) { null }
    // (a place as wide as the figure mostly is: one wider, such as a full battery, widens it from the start)
    val battery = figure(link = false, rank = 4) { Words("88", R.string.info_battery) }
    val heat = figure(link = false, rank = 9) { Words("88", R.string.info_heat) }
    // the link's, top down
    val antennaA = figure(link = true, rank = 1) { Words("88", R.string.info_antenna_a) }
    val antennaB = figure(link = true, rank = 2, hold = Hold.SEEN) { Words("88", R.string.info_antenna_b) }
    val signal = figure(link = true, rank = 3) {
        if (hdzero) Words("88", R.string.info_corrupt) else Words("100", R.string.info_lock)
    }
    val usb = figure(link = true, rank = 5) { Words("100", R.string.info_usb) }
    val load = figure(link = true, rank = 10) { Words("88", R.string.info_load) }
    // (at 40 MS/s as it should be, amber at a rate it fell back to; an HDZero watch is at 40 whatever)
    val rate = figure(link = true, rank = 7) { Words("88", R.string.info_rate) }
    val gain = figure(link = true, rank = 12, hold = Hold.SEEN) { Words("88", R.string.info_gain) }

    /** Every figure, in its order: the channel's, then the link's. */
    val figures: List<TextView> = all

    // The two groups: the channel's, the link's
    private val channelSide = all.filter { !it.link }
    private val linkSide = all.filter { it.link }

    /** How long the clip under way has run, under the Record button. */
    val time = label(ctx, "", TEXT_SP, Skin.TEXT).overPicture().apply {
        visibility = GONE
        maxLines = 1
        fontFeatureSettings = "tnum"
        addView(this)
    }
    private var timeH = 0   // its place's height while the section is up
    val record = RecordButton(ctx).apply {
        setOnClickListener { onRecord() }
        addView(this)
    }
    val capture = CaptureButton(ctx).also { addView(it) }
    private val glyph = BatteryGlyph().also {
        it.setBounds(0, 0, dpi(17f), dpi(8.5f))
        battery.setCompoundDrawablesRelative(it, null, null, null)
        battery.compoundDrawablePadding = dpi(5f)
    }

    /**
     * A column of [figures] up from the foot of a bar [bar] px wide: against the screen's right edge with [end], else
     * from its left; with [record], under the Record button and its time, else under the status line's row.
     */
    private class Column(val figures: List<Figure>, val end: Boolean, val bar: Int, val record: Boolean)

    private var place: InfoPlace = InfoPlace.Foot(dpi(ROW_DP))
    private var columns: List<Column> = emptyList()   // the place's (none: a line)
    private var frame = InfoFrame()
    private var shown = false   // showing, or coming

    init {
        alpha = 0f
        visibility = INVISIBLE
    }

    /** Laid out for [to] within [frame] from the next layout on, its places afresh. */
    fun place(to: InfoPlace, frame: InfoFrame) {
        if (to == place && frame == this.frame) return
        place = to
        this.frame = frame
        columns = when (to) {
            is InfoPlace.Split -> listOf(Column(channelSide, end = false, to.left, record = false),
                Column(linkSide, end = true, to.right, record = true))
            is InfoPlace.Side -> listOf(Column(all, end = to.right, to.width, record = true))
            is InfoPlace.Foot -> emptyList()
        }
        // a figure on two lines in a narrow column keeps to its edge of the screen (a line's are on one line each)
        for (f in all) f.gravity = Gravity.START
        for (c in columns) if (c.end) for (f in c.figures) f.gravity = Gravity.END
        forget()
        requestLayout()
    }

    /** The places start again (the section comes, or goes elsewhere). */
    private fun forget() {
        for (f in all) f.forget()
        timeH = 0
    }

    /**
     * What [st] has for the section, with the menu closed, as much of it as [detail] asks for, and the IQ [capture]'s
     * button; with it open, or with [goggles] on, the section is away.
     */
    fun render(st: MenuState, menuOpen: Boolean, goggles: Boolean, detail: InfoDetail, capture: CaptureAction?) {
        this.detail = detail
        val want = !menuOpen && !goggles
        // (also while it is away: the buttons are right the moment the section comes)
        record.state = st.record
        record.visibility = if (st.record == RecordState.Off) GONE else VISIBLE
        this.capture.action = capture
        if (want) {
            showFigures(st.info)
            val since = (st.record as? RecordState.Recording)?.since
            time.sayOrGo(since?.let { DateUtils.formatElapsedTime((SystemClock.elapsedRealtime() - it).coerceAtLeast(0) / 1000) })
        }
        show(want)
    }

    private fun showFigures(info: WatchInfo?) {
        if (info != null) hdzero = info.hdzero
        channel.say(info?.channel?.let { Words(it) })
        mhz.say(info?.let { Words(whole(it.mhz), R.string.info_mhz) }, Skin.TEXT_2)
        // (a USB 2 link has no offset to say: its place says why the picture is black and white)
        if (info?.usb2 == true) offset.say(Words(context.getString(R.string.info_usb2)), level = Level.BAD)
        else offset.say(info?.offsetMhz?.let { Words(signed(it), R.string.info_mhz) }, Skin.TEXT_2, info?.offsetMhz?.let(Levels::offset))
        format.say(info?.format?.let { Words(it) }, Skin.TEXT_2)
        // Best: the antenna in use stands out from the one waiting
        antennaA.say(info?.snrA?.let { Words(whole(it), R.string.info_antenna_a) }, if (info?.using == 1) Skin.TEXT_3 else Skin.TEXT)
        antennaB.say(info?.snrB?.let { Words(whole(it), R.string.info_antenna_b) }, if (info?.using == 0) Skin.TEXT_3 else Skin.TEXT)
        val r = info?.reception
        signal.say(when (r) {
            is Reception.Lock -> Words(whole(r.percent), R.string.info_lock)
            is Reception.Corrupt -> Words(percent(r.share), R.string.info_corrupt)
            null -> null
        }, level = r?.let(Levels::reception))
        usb.say(info?.usb?.let { Words(whole(it), R.string.info_usb) }, level = info?.usb?.let(Levels::usb))
        val p = info?.phone
        battery.say(p?.batteryPct?.let { Words(whole(it), R.string.info_battery) }, Skin.TEXT_2, p?.batteryPct?.let(Levels::battery))
        battery.contentDescription = p?.batteryPct?.let { context.getString(R.string.a11y_battery, it) }
        glyph.level = (p?.batteryPct ?: 0) / 100f
        glyph.color = battery.currentTextColor
        heat.say(p?.batteryC?.let { Words(whole(it), R.string.info_heat) }, Skin.TEXT_2, p?.let(Levels::heat))
        load.say(info?.load?.let { Words(whole(it), R.string.info_load) }, level = info?.load?.let(Levels::load))
        gain.say(info?.gainDb?.let { Words(whole(it), R.string.info_gain) })
        rate.say(info?.rateMsps?.let { Words(whole(it), R.string.info_rate) }, level = if (info?.fellBack == true) Level.LOW else null)
    }

    /** [words] in [color], as [styled] has them. */
    private fun styled(words: Words, color: Int): CharSequence {
        val format = words.format?.let { context.getString(it) } ?: return words.number
        // (the format as it is stored: "Lock %1$s%%")
        val (name, unit) = format.split("%1\$s", limit = 2).map { it.replace("%%", "%") }.let { it[0] to it.getOrElse(1) { "" } }
        return styled(name, words.number, unit, color)
    }

    /**
     * In as the menu closes, with it, its places afresh; away at once as the menu opens (its card comes up there).
     * Either way the menu lays its status line out again, which ends short of the Record button only while it is up.
     */
    private fun show(want: Boolean) {
        if (want == shown) return
        shown = want
        animate().cancel()
        forget()
        requestLayout()
        if (want) {
            visibility = VISIBLE
            animate().alpha(1f).setDuration(MenuView.CLOSE_MS).start()
        } else {
            alpha = 0f
            visibility = INVISIBLE
        }
    }

    // ------------------------------------------------------------------------------------------ layout
    private val pad get() = dpi(SIDE_PAD_DP)
    private val disc get() = dpi(RecordButton.DISC_DP)
    private val spare get() = dpi((RecordButton.SIZE_DP - RecordButton.DISC_DP) / 2)   // round the disc, in its touch target
    private val stack get() = dpi(STACK_GAP_DP)

    /** A line of [this]'s words, px high. */
    private fun TextView.textLine() = paint.fontMetricsInt.let { it.descent - it.ascent }

    /** A column's width for its words, in a bar [bar] px wide. */
    private fun columnWidth(bar: Int) = (bar - pad - dpi(SIDE_GAP_DP)).coerceAtLeast(0)

    override fun onMeasure(wSpec: Int, hSpec: Int) {
        val w = MeasureSpec.getSize(wSpec)
        val h = MeasureSpec.getSize(hSpec)
        setMeasuredDimension(w, h)
        if (place is InfoPlace.Foot) for (f in all) f.measurePlace(null)
        for (c in columns) for (f in c.figures) f.measurePlace(columnWidth(c.bar))
        val free = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
        time.measure(free, free)
        timeH = maxOf(timeH, if (time.visibility != GONE) time.measuredHeight else 0, time.textLine())
        val touch = MeasureSpec.makeMeasureSpec(dpi(RecordButton.SIZE_DP), MeasureSpec.EXACTLY)
        record.measure(touch, touch)
        capture.measure(MeasureSpec.makeMeasureSpec(dpi(CaptureButton.WIDTH_DP), MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(dpi(CaptureButton.HEIGHT_DP), MeasureSpec.EXACTLY))
        // the figures that have no room give way, highest rank first
        for (f in all) f.dropped = false
        if (place is InfoPlace.Foot) while (lineWidth() > w) giveWay(all) ?: break
        for (c in columns) {
            val room = h - frame.cutBottom - pad - if (c.record) buttonsBottom() else frame.top
            while (columnHeight(c.figures) > room) giveWay(c.figures) ?: break
        }
    }

    /** Of [figs], the one with room of the highest rank gives way; null: none is left. */
    private fun giveWay(figs: List<Figure>) = figs.filter { it.laid }.maxByOrNull { it.rank }?.also { it.dropped = true }

    private fun columnHeight(figs: List<Figure>): Int {
        val laid = figs.filter { it.laid }
        return laid.sumOf { it.placeH } + (laid.size - 1).coerceAtLeast(0) * stack
    }

    /** Where the Record button's place at the top of its bar ends: its disc, its time under it, the gap after. */
    private fun recordBottom() = frame.statusTop + disc + dpi(TIME_GAP_DP) + timeH + dpi(RECORD_GAP_DP)

    /** ... and the capture button's under it, while it is there. */
    private fun buttonsBottom() = recordBottom() + if (capture.visibility == GONE) 0 else capture.measuredHeight + dpi(RECORD_GAP_DP)

    /** The Record button heads a column at the screen's left; else it is at the right. */
    private val recordLeft get() = columns.any { it.record && !it.end }

    /** Where the Record button's disc starts across a screen [w] px wide. */
    private fun recordX(w: Int) = if (recordLeft) frame.cutLeft + pad else w - frame.cutRight - pad - disc

    /**
     * How far the Record button's disc reaches into the top of a screen [w] px wide, from its left edge and from its
     * right (px; 0 on the side it is not on, both while the section is away): where the status line has to end short of
     * it (MenuView).
     */
    fun recordReach(w: Int): Pair<Int, Int> {
        if (!shown) return 0 to 0
        val x = recordX(w)
        return if (recordLeft) x + disc to 0 else 0 to w - x
    }

    /** The line's two groups, with room, each in its order. */
    private fun lineGroups() = channelSide.filter { it.laid } to linkSide.filter { it.laid }

    /** The space after [f] in its group of the line: after the channel's name, or a figure's. */
    private fun lineGap(f: Figure) = dpi(if (f === channel) CHANNEL_GAP_DP else GAP_DP)

    /** A group of the line's figures, px across: their places and the gaps between them. */
    private fun groupWidth(figs: List<Figure>) = figs.sumOf { it.placeW } + figs.dropLast(1).sumOf { lineGap(it) }

    private fun lineWidth(): Int {
        val (left, right) = lineGroups()
        return frame.cutLeft + frame.cutRight + 2 * pad + groupWidth(left) + dpi(MIDDLE_DP) + groupWidth(right)
    }

    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        val w = r - l
        val h = b - t
        for (f in all) if (!f.laid) f.layout(0, 0, 0, 0)
        recordAt(recordX(w))
        // the words against the screen's edge: the left column's from its left, the right one's to its right
        when (val p = place) {
            is InfoPlace.Foot -> line(p.height, w, h)
            else -> for (c in columns) column(c.figures, if (c.end) w - frame.cutRight - pad else frame.cutLeft + pad, c.end, h)
        }
    }

    /** The Record button at the top, level with the status line, its disc from [x], and in the middle under it its time
     * and ([recordBottom]) the capture button. */
    private fun recordAt(x: Int) {
        val y = frame.statusTop
        record.layout(x - spare, y - spare, x + disc + spare, y + disc + spare)
        if (time.visibility != GONE) {
            val tx = x + (disc - time.measuredWidth) / 2
            val ty = y + disc + dpi(TIME_GAP_DP)
            time.layout(tx, ty, tx + time.measuredWidth, ty + time.measuredHeight)
        }
        val cx = x + (disc - capture.measuredWidth) / 2
        capture.layout(cx, recordBottom(), cx + capture.measuredWidth, recordBottom() + capture.measuredHeight)
    }

    /**
     * [figs] one under another, the last at the foot of the bar ([h]: the screen's height), each in its place: from
     * [edge], or with [end] to it.
     */
    private fun column(figs: List<Figure>, edge: Int, end: Boolean, h: Int) {
        var bottom = h - frame.cutBottom - pad
        for (f in figs.filter { it.laid }.asReversed()) {
            val top = bottom - f.placeH
            val x = if (end) edge - f.measuredWidth else edge
            if (f.on) f.layout(x, top, x + f.measuredWidth, top + f.measuredHeight)
            bottom = top - stack
        }
    }

    /**
     * The line, in the middle of the bar [height] px high at the foot of the screen: the channel's figures from the
     * left edge, the link's to the right edge (as far in as a column is), each in its place, the same gaps within each
     * group on every screen and the room over in the middle.
     */
    private fun line(height: Int, w: Int, h: Int) {
        val cy = h - frame.cutBottom - height / 2
        fun at(f: Figure, x: Int) {
            if (!f.on) return
            val y = cy - f.measuredHeight / 2
            f.layout(x, y, x + f.measuredWidth, y + f.measuredHeight)
        }
        val (left, right) = lineGroups()
        var x = frame.cutLeft + pad
        for (f in left) {
            at(f, x)
            x += f.placeW + lineGap(f)
        }
        var end = w - frame.cutRight - pad
        for (f in right.asReversed()) {   // (each to its place's right end)
            at(f, end - f.measuredWidth)
            end -= f.placeW + lineGap(f)
        }
    }

    companion object {
        /** A line's height (dp): its words in the middle of it at the foot, the MENU button's hint above it. A bar under
         * the picture may hold less of it. */
        const val ROW_DP = 56f
        /** The words, and the channel's name, sp. */
        const val TEXT_SP = 12.5f
        const val CHANNEL_SP = 22f
        /** Fullscreen Info's Minimal: the figures of this rank and below, the last to give way. */
        const val MINIMAL_RANK = 4
        /** Between two figures of a line, after the channel's name, and between its two groups at the least (dp): every
         * figure of an analog watch with two antennas and automatic gain fits in an unfolded foldable's, 760 dp. */
        const val GAP_DP = 12f
        const val CHANNEL_GAP_DP = 10f
        const val MIDDLE_DP = 24f
        /** A column: from the screen's edge, and from the picture; between two figures; from the Record button to its
         * time (clear of its touch target); and from the time to the figures (dp). */
        const val SIDE_PAD_DP = 12f
        const val SIDE_GAP_DP = 6f
        const val STACK_GAP_DP = 5f
        const val TIME_GAP_DP = 10f
        const val RECORD_GAP_DP = 12f

        /** How much smaller a figure's name and unit are than its number, and how much dimmer its unit. */
        const val NAME_SIZE = 0.78f
        const val UNIT_SIZE = 0.78f
        const val UNIT_DIM = 0.7f

        /**
         * [name], [number] and [unit] in [color]: the name ("Lock", "USB") smaller than the number, the unit (dB, %, MHz,
         * °C, MS/s; the space before it left as it is) smaller and a little dimmer, in its colour: the number is what is
         * read. With neither, the number as it is.
         */
        fun styled(name: String, number: String, unit: String, color: Int): CharSequence {
            val words = name + number + unit
            val unitAt = name.length + number.length + (unit.length - unit.trimStart().length)
            val named = name.isNotBlank()
            val hasUnit = unitAt < words.length
            if (!named && !hasUnit) return words
            return SpannableString(words).apply {
                if (named) setSpan(RelativeSizeSpan(NAME_SIZE), 0, name.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                if (hasUnit) {
                    setSpan(RelativeSizeSpan(UNIT_SIZE), unitAt, words.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                    val dim = Skin.alpha(color, (android.graphics.Color.alpha(color) * UNIT_DIM).roundToInt())
                    setSpan(ForegroundColorSpan(dim), unitAt, words.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                }
            }
        }

        /** A whole number as the phone's language writes it. */
        private fun whole(n: Int) = String.format(Locale.getDefault(), "%d", n)
        private fun whole(x: Double) = String.format(Locale.getDefault(), "%.0f", x)

        /** A share (0..1) as a whole percentage, without the sign: "12"; "<1" for some that would read as none, "0" for none. */
        fun percent(share: Double): String {
            val p = share * 100
            return when {
                p <= 0 -> "0"
                p < 0.5 -> "<1"
                else -> p.roundToInt().toString()
            }
        }

        /** A signed offset to a tenth: "+1.3", "−0.4" (a minus sign), "±0.0". */
        fun signed(mhz: Double): String {
            val tenths = (mhz * 10).roundToInt()
            val digits = String.format(Locale.getDefault(), "%.1f", abs(tenths) / 10.0)
            return (if (tenths > 0) "+" else if (tenths < 0) "\u2212" else "\u00B1") + digits
        }
    }
}

/** A battery on its side, beside the battery's figure: its outline, filled to [level] (0..1), in [color]. */
private class BatteryGlyph : Drawable() {
    var level = 1f
        set(v) {
            if (field != v) { field = v; invalidateSelf() }
        }
    var color = Skin.TEXT
        set(v) {
            if (field != v) { field = v; invalidateSelf() }
        }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val box = RectF()

    override fun draw(c: Canvas) {
        val b = bounds
        val unit = b.height() / 8.5f   // a dp, as the bounds are set
        val stroke = 1.2f * unit
        val nub = 1.6f * unit
        paint.color = color
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = stroke
        box.set(b.left + stroke / 2, b.top + stroke / 2, b.right - nub - stroke / 2, b.bottom - stroke / 2)
        c.drawRoundRect(box, 1.8f * unit, 1.8f * unit, paint)
        paint.style = Paint.Style.FILL
        val cy = b.exactCenterY()
        box.set(b.right - nub, cy - 1.8f * unit, b.right.toFloat(), cy + 1.8f * unit)
        c.drawRoundRect(box, 0.6f * unit, 0.6f * unit, paint)
        val inset = stroke + 1f * unit
        val left = b.left + inset
        val right = b.right - nub - inset
        box.set(left, b.top + inset, left + (right - left) * level.coerceIn(0f, 1f), b.bottom - inset)
        c.drawRoundRect(box, 0.6f * unit, 0.6f * unit, paint)
    }

    override fun setAlpha(alpha: Int) {
        paint.alpha = alpha
        invalidateSelf()
    }

    override fun setColorFilter(filter: ColorFilter?) {
        paint.colorFilter = filter
        invalidateSelf()
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}
