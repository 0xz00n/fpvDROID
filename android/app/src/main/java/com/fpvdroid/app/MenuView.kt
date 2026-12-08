package com.fpvdroid.app

import android.animation.ValueAnimator
import android.annotation.SuppressLint
import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.InsetDrawable
import android.text.TextUtils
import android.text.InputType
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.animation.DecelerateInterpolator
import android.widget.FrameLayout
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

enum class Tone { IDLE, BUSY, LIVE, WARN, ERROR }

/** The menu's tabs, in the rail's order. */
enum class Tab(val title: String) {
    CHANNEL("Channel"), SPECTRUM("Spectrum"), VIEW("View"), PICTURE("Picture"), SIGNAL("Signal"), RECORDING("Recording")
}

/** A signal a scan found: analog, or HDZero ([hdz], on its channel). */
data class Found(val mhz: Double, val name: String, val snrDb: Float, val std: String, val hdz: Boolean = false)

/** What the menu shows about the adapter and the radio; everything else on it is a [Settings] value. */
data class MenuState(
    val tone: Tone = Tone.IDLE,
    /** Over the preview's top left, beside the dot; not while the picture is [locked]. */
    val headline: String = "",
    /** Along the top of the menu ([StatusLine]); with this and [action] both empty ([quiet]), the app's name instead. */
    val detail: String = "",
    /** What tapping the status does ("Try again"); null: nothing. */
    val action: String? = null,
    /** The picture is locked: the preview shows it, and the headline gives way to it (the dot stays). */
    val locked: Boolean = false,
    /** The radio is up: picking a channel and scanning do something now. */
    val radioReady: Boolean = false,
    val scanning: Boolean = false,
    val scanStep: Int = 0,
    val scanSteps: Int = 0,
    val found: List<Found> = emptyList(),
    /** The last scan has ended and saw nothing. */
    val scanFoundNothing: Boolean = false,
    /** A line of numbers for the Signal tab (USB speed, sample rate, CPU, drops). */
    val stats: String = "",
    /** The radio is sweeping for the Spectrum tab (the picture is paused meanwhile). */
    val sweeping: Boolean = false,
    /** What the Spectrum tab draws; null: nothing (it is not on screen, or there is no radio). */
    val spectrum: Spectrum? = null,
    /** A locked analog standard enables Record. Once started, Stop stays available through a loss of sync. */
    val recordStd: String = "",
    val recording: Boolean = false,
    val saving: Boolean = false,
) {
    /** No words for the status line: the app's name stands in their place. */
    val quiet: Boolean get() = detail.isEmpty() && action == null

    /**
     * The status line has something to say over the picture, with the menu closed: about the picture or the adapter,
     * but not the figures of a picture that is fine ([Tone.LIVE]), which would sit over it for good.
     */
    val sayOverPicture: Boolean get() = !quiet && tone != Tone.LIVE
}

/**
 * The menu: everything the app has to offer, over a black screen. A rail on the left (the tabs, and at its
 * foot the picture, small, with the status dot and headline over its top left: tapping it closes the menu), the
 * chosen tab's settings on the right, and a line of the status's words along the top, the whole width. It changes
 * [Settings] itself and tells the [Listener] which kind of thing changed; it knows nothing of the radio. The
 * preview is a hole: it tells the [Listener] where it is, and the native screen draws the picture there.
 *
 * Closed ([close]), the status line is all that is left of it: in its place, over the picture, while it has
 * something to say ([MenuState.sayOverPicture]). Touches then go through it to the picture, but for the line's action.
 */
@SuppressLint("ViewConstructor")
class MenuView(ctx: Context, private val s: Settings, private val on: Listener) : FrameLayout(ctx) {
    interface Listener {
        /** A channel was picked ([Settings.channelMhz] and [Settings.band] are already set). */
        fun onTune()
        fun onScan()
        fun onRecord()
        /** A view setting changed (aspect, scaling, size, screen brightness, goggles). */
        fun onView()
        /** A picture switch changed. */
        fun onPicture()
        /** A signal setting changed. */
        fun onSignal()
        /**
         * A view slider is being dragged ([on]) or was let go: while it is, the menu steps aside (all but that
         * slider) so the picture can be seen changing, and the picture should be shown full size.
         */
        fun onPeek(on: Boolean)
        /**
         * The Spectrum tab wants the radio sweeping ([on]: the tab was opened, or Sweep pressed), or no longer
         * does (another tab was opened). Picking a channel on it comes as [onTune], and ends the sweep too.
         */
        fun onSweep(on: Boolean) {}
        /** The Spectrum tab now shows another span (another band or system: [Plans.of] says which). */
        fun onSpectrumSpan() {}
        /** A finger has come down somewhere on the menu. */
        fun onTouched() {}
        fun onStatusAction()
        fun onClose()
        /**
         * The preview is now at [left], [top], [right], [bottom] (pixels, in the menu's own coordinates: the screen's,
         * as the menu fills it), its corners rounded by [radius]: the picture goes there while the menu is up.
         */
        fun onPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float) {}
    }

    private var state = MenuState()
    /** The tab chosen (whether or not the menu is open). */
    var tab = Tab.CHANNEL
        private set
    /** Open: the whole menu. Closed: the status line alone, while it has something to say. */
    var isOpen = true
        private set
    /** The Spectrum tab is on screen: only then is the spectrum worth reading for it. */
    val showsSpectrum get() = isOpen && tab == Tab.SPECTRUM
    /** The picture fills the screen: the menu is closed, or has stepped aside for a view slider being dragged. */
    val pictureFull get() = !isOpen || peeking != null
    private val group = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }   // status line, rail + card
    internal val body = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL }   // the rail and the card
    private lateinit var rail: View
    private lateinit var railContent: LinearLayout   // the rail above the preview: the tabs
    private lateinit var preview: PreviewTile
    private lateinit var previewBox: FrameLayout     // the preview and the status badge over it
    private val previewAt = Rect()                   // where the listener was last told the preview is
    private lateinit var card: FrameLayout
    private val pageBodies = ArrayList<LinearLayout>()
    private val pageScrollers = ArrayList<ScrollView>()
    private var peeking: View? = null
    private var peekBody: LinearLayout? = null   // the page whose other rows the peek has faded
    private var peekShade = 255                  // how much of the scrim and the card is showing, 0..255
    private var peekAnim: ValueAnimator? = null
    private var cutLeft = 0    // a camera cutout's share of either end of the screen, px
    private var cutRight = 0

    // status: the dot and the headline over the preview; the words along the top
    private val dot = View(ctx)
    internal val statusTitle = label(ctx, "", 13.5f, Skin.TEXT, medium = true).overPicture().apply {
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }
    internal val statusLine = StatusLine(ctx) { on.onStatusAction() }

    // rail
    private val tabViews = ArrayList<TextView>()
    private val pages = ArrayList<View>()

    // channel page
    private lateinit var systemPicker: Segmented
    private lateinit var bands: BandPickers
    // an analog band's long name, right beside its letters (HDZero's picker spells its bands out itself). It fills the
    // room between the pickers, blank with HDZero: that is what keeps the band picker at the row's right end.
    private val bandName = label(ctx, "", 12.5f, Skin.TEXT_2).apply {
        gravity = Gravity.END
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }
    // rows of TILES_PER_ROW: an analog band's 8 channels take two, HDZero's Raceband's 12 three
    private val tiles = List(12) { ChannelTile(ctx) }
    private val tileRows = ArrayList<LinearLayout>()
    private lateinit var scanButton: PillButton
    private val recordButton = PictureButton(ctx, "Record").apply { setOnClickListener { on.onRecord() } }
    private val recordingDot = GradientDrawable().apply {
        shape = GradientDrawable.OVAL
        setColor(Skin.ERROR)  // a bright red indicator stays visible on the translucent dark surface
        setBounds(0, 0, dpi(10f), dpi(10f))
    }
    private val scanText = label(ctx, "", 12.5f, Skin.TEXT_2)
    private val foundRow = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
    private var foundShown: List<Found>? = null

    private lateinit var spectrumPage: SpectrumPage
    private lateinit var resolutionBox: FrameLayout
    private var dvrFormats: Map<DvrFormat, List<DvrEncoder>>? = null
    private lateinit var bitrateButton: PillButton
    private var resolutionStandard: String? = null
    private var resolutionWide = false

    // view page
    private lateinit var fitRow: SettingRow
    private lateinit var sizeRow: SettingRow
    private lateinit var sizeDivider: View          // the line above it: both give way to the goggles rows
    private val eyeViews = mutableListOf<View>()   // goggles only: their rows, each after the line above it

    // picture page
    private lateinit var maxHzRow: SettingRow
    private lateinit var vsyncRow: SettingRow

    // signal page
    private lateinit var offsetRow: SettingRow
    private lateinit var gainRow: SettingRow
    private lateinit var gainPicker: Segmented
    private var gainApplied = s.gainDb   // the manual gain the radio was last told
    private lateinit var gainDivider: View
    private val stats = label(ctx, "", 12.5f, Skin.TEXT_2)

    // Everything the pages read while they are built has to be declared above this point: Kotlin runs property
    // initialisers and init blocks in the order they are written.
    private val fitWords = listOf(
        "Black bars",
        "Stretch to fill the screen",
        "Crop edges to fill the screen",
    )

    init {
        // no background: behind the menu the screen is black but for the picture in the preview
        isClickable = true   // touches stop here: nothing behind the menu reacts
        rail = buildRail()
        rail.background = rounded(Skin.PANEL, dp(22f), Skin.STROKE, dpi(1f))   // the preview clears its own hole in it
        rail.setPadding(dpi(8f), dpi(8f), dpi(8f), dpi(8f))
        card = FrameLayout(ctx).apply {
            background = rounded(Skin.PANEL, dp(22f), Skin.STROKE, dpi(1f))
            clipToOutline = true
        }
        for (t in Tab.entries) pages += scrolling(when (t) {
            Tab.CHANNEL -> buildChannelPage()
            Tab.SPECTRUM -> page().also { spectrumPage = SpectrumPage(it, s, on, ::syncChannel) }
            Tab.VIEW -> buildViewPage()
            Tab.PICTURE -> buildPicturePage()
            Tab.SIGNAL -> buildSignalPage()
            Tab.RECORDING -> buildRecordingPage()
        })
        for (p in pages) card.addView(p, LayoutParams(-1, -1))
        // along the top, the whole width: a line of the status's words, in from either end as far as the tabs' and
        // the card's words are; under it the rail and the card
        statusLine.setPadding(dpi(22f), 0, dpi(22f), 0)
        group.addView(statusLine, LinearLayout.LayoutParams(-1, dpi(STATUS_ROW_DP)))
        body.addView(rail, LinearLayout.LayoutParams(dpi(RAIL_DP), -1))
        body.addView(card, LinearLayout.LayoutParams(0, -1, 1f).apply { marginStart = dpi(12f) })
        group.addView(body, LinearLayout.LayoutParams(-1, 0, 1f))
        addView(group, LayoutParams(-1, -1, Gravity.CENTER))
        // Above the menu's closed status line so the control receives its own taps on the maximized picture.
        addView(recordButton, LayoutParams(-2, dpi(48f), Gravity.TOP or Gravity.RIGHT).apply {
            topMargin = dpi(8f)
            rightMargin = dpi(8f)
        })
        setOnApplyWindowInsetsListener { _, insets ->
            // keep clear of a camera cutout at either end (the picture runs under it, the menu does not)
            val cut = insets.displayCutout
            val left = cut?.safeInsetLeft ?: 0
            val right = cut?.safeInsetRight ?: 0
            val button = recordButton.layoutParams as LayoutParams
            button.topMargin = (cut?.safeInsetTop ?: 0) + dpi(8f)
            button.rightMargin = right + dpi(8f)
            recordButton.layoutParams = button
            if (left != cutLeft || right != cutRight) {
                cutLeft = left
                cutRight = right
                requestLayout()
            }
            insets
        }
        showTab(Tab.CHANNEL, animate = false)
        syncChannel()
        render(state)
    }

    override fun dispatchTouchEvent(e: MotionEvent): Boolean {
        if (isOpen && e.actionMasked == MotionEvent.ACTION_DOWN) on.onTouched()
        // While a slider is held and the rest has faded away, what cannot be seen must not be pressed: a second
        // finger (a thumb resting where the preview was) goes nowhere.
        if (peeking != null && e.actionMasked == MotionEvent.ACTION_POINTER_DOWN) return true
        return super.dispatchTouchEvent(e)
    }

    /**
     * On a phone the menu takes the whole screen; on anything larger it stays a phone-sized group in the middle.
     * The channel tiles take what height the card can spare, within reason.
     */
    override fun onMeasure(w: Int, h: Int) {
        val lp = group.layoutParams
        lp.width = min(MeasureSpec.getSize(w), dpi(1010f))
        lp.height = min(MeasureSpec.getSize(h), dpi(470f))
        // the margin round the menu (the status's line inside it at the top): less of it on a short screen, where
        // every line counts, and above and below a third less again than at the sides
        val base = dpi(if (lp.height < dpi(SHORT_DP)) 12f else 18f)
        val ends = (base * VERTICAL_MARGIN).roundToInt()
        group.setPadding(max(base, cutLeft + dpi(8f)), ends, max(base, cutRight + dpi(8f)), ends)
        val cardHeight = lp.height - group.paddingTop - group.paddingBottom - dpi(STATUS_ROW_DP)
        val railHeight = cardHeight - rail.paddingTop - rail.paddingBottom
        fitRail(railHeight)
        fitPreview(railHeight)
        // two rows, or three for HDZero's Raceband (lower, down to TILE_MIN_DP, so that the scan row still fits)
        val rows = tileRows.count { it.visibility == View.VISIBLE }
        val tileHeight = ((cardHeight - dpi(CHANNEL_PAGE_REST) - (rows - 1) * dpi(TILE_GAP_DP)) / rows)
            .coerceIn(dpi(if (rows > 2) TILE_MIN_DP else 56f), dpi(84f))
        for (r in tileRows) r.layoutParams.height = tileHeight
        super.onMeasure(w, h)
    }

    /**
     * The listener hears where the preview is (the picture is drawn there). Whatever moved it (another aspect ratio,
     * another screen), this runs after it.
     */
    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        super.onLayout(changed, l, t, r, b)
        val at = Rect(0, 0, preview.width, preview.height)
        offsetDescendantRectToMyCoords(preview, at)
        if (at != previewAt) {
            previewAt.set(at)
            on.onPreview(at.left, at.top, at.right, at.bottom, preview.radius)
        }
    }

    // ------------------------------------------------------------------------------------------ open, closed
    /** The rail and the card come up under the status line (which stays where it is, if it was showing). */
    fun open() {
        if (isOpen) return
        isOpen = true
        isClickable = true   // touches stop here again: nothing behind the menu reacts
        render(state)        // the pages catch up with what they were not shown while it was closed
        body.animate().cancel()
        body.visibility = View.VISIBLE
        body.alpha = 0f
        body.translationY = dp(10f)
        body.animate().alpha(1f).translationY(0f).setDuration(OPEN_MS).setInterpolator(DecelerateInterpolator(1.5f))
            .withEndAction(null).start()
    }

    /** The rail and the card go; the status line stays in its place while it has something to say. */
    fun close() {
        if (!isOpen) return
        isOpen = false        // before the peek ends: the listener hears of that with the menu already closed
        endPeek()
        isClickable = false   // a tap anywhere but on the line's action is a tap on the picture
        render(state)
        body.animate().cancel()
        body.animate().alpha(0f).translationY(dp(10f)).setDuration(CLOSE_MS).setInterpolator(DecelerateInterpolator(1.5f))
            .withEndAction { body.visibility = View.INVISIBLE }.start()   // not GONE: the preview keeps its place
    }

    // ------------------------------------------------------------------------------------------ rail
    private fun buildRail(): View {
        // The tabs at the top, the preview always at the bottom, in place of a Close button; should the tabs not
        // fit above it on some very short screen, they scroll.
        val whole = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        val rail = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        railContent = rail
        for ((i, which) in Tab.entries.withIndex()) {
            val t = label(context, which.title, 15f, Skin.TEXT_2).apply {
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dpi(14f), 0, dpi(14f), 0)
                isClickable = true
                setOnClickListener { showTab(which) }
            }
            tabViews += t
            rail.addView(t, LinearLayout.LayoutParams(-1, dpi(42f)).apply { topMargin = if (i == 0) 0 else dpi(2f) })
        }
        val above = ScrollView(context).apply {
            isVerticalFadingEdgeEnabled = true
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(rail, ViewGroup.LayoutParams(-1, -2))
        }
        whole.addView(above, LinearLayout.LayoutParams(-1, 0, 1f))

        // the preview, with the status dot and headline over its top left (a finger there still closes the menu)
        val box = FrameLayout(context)
        previewBox = box
        preview = PreviewTile(context).apply { setOnClickListener { on.onClose() } }
        box.addView(preview, LayoutParams(-1, -1))
        val badge = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        dot.background = GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(Skin.TEXT_3) }
        badge.addView(dot, LinearLayout.LayoutParams(dpi(8f), dpi(8f)))
        badge.addView(statusTitle, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dpi(7f) })
        box.addView(badge, LayoutParams(-2, -2, Gravity.TOP or Gravity.START).apply {
            topMargin = dpi(10f)
            marginEnd = dpi(11f)
            marginStart = dpi(11f)
        })
        whole.addView(box, LinearLayout.LayoutParams(-1, dpi(PREVIEW_MIN_DP)).apply { topMargin = dpi(PREVIEW_GAP_DP) })
        return whole
    }

    /** The rail on a screen [height] px tall inside its padding: lower tabs when it is short. */
    private fun fitRail(height: Int) {
        val tab = dpi(if (height < dpi(SHORT_DP - 40f)) 36f else 42f)
        for (t in tabViews) if (t.layoutParams.height != tab) t.layoutParams.height = tab
    }

    /**
     * The preview takes whatever height of the rail ([height] px inside its padding) the tabs leave, up to the
     * picture's own shape at the rail's width, and no less than [PREVIEW_MIN_DP].
     */
    private fun fitPreview(height: Int) {
        val width = dpi(RAIL_DP) - rail.paddingLeft - rail.paddingRight
        railContent.measure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED))
        val least = dpi(PREVIEW_MIN_DP)
        val most = max(least, (width / s.aspect).roundToInt())
        val tile = (height - railContent.measuredHeight - dpi(PREVIEW_GAP_DP)).coerceIn(least, most)
        if (previewBox.layoutParams.height != tile) previewBox.layoutParams.height = tile
    }

    fun showTab(to: Tab, animate: Boolean = true) {
        endPeek()
        val was = tab
        tab = to
        if (to == Tab.RECORDING) syncResolution()
        if ((was == Tab.SPECTRUM) != (to == Tab.SPECTRUM)) on.onSweep(to == Tab.SPECTRUM)
        val index = to.ordinal
        for ((i, t) in tabViews.withIndex()) {
            val sel = i == index
            t.isSelected = sel
            t.background = if (sel) rounded(Skin.FILL_STRONG, dp(13f)) else null
            t.setTextColor(if (sel) Skin.TEXT else Skin.TEXT_2)
            t.typeface = if (sel) Skin.MEDIUM else Skin.REGULAR
        }
        for ((i, p) in pages.withIndex()) {
            p.animate().cancel()
            if (i == index) {
                p.visibility = View.VISIBLE
                if (animate) {
                    p.alpha = 0f
                    p.translationY = dp(6f)
                    p.animate().alpha(1f).translationY(0f).setDuration(160).start()
                } else {
                    p.alpha = 1f
                    p.translationY = 0f
                }
            } else {
                p.visibility = View.GONE
            }
        }
    }

    private fun scrolling(content: View) = ScrollView(context).apply {
        isVerticalScrollBarEnabled = false
        overScrollMode = View.OVER_SCROLL_NEVER
        isFillViewport = true
        // a page taller than the card fades out at the edge it continues past: the only sign that it scrolls
        isVerticalFadingEdgeEnabled = true
        setFadingEdgeLength(dpi(28f))
        addView(content, ViewGroup.LayoutParams(-1, -2))
        pageScrollers += this
    }

    /** A row that has just appeared may be below the card's edge: bring it into view. */
    private fun reveal(row: View) {
        val scroller = pageScrollers.firstOrNull { row.isDescendantOf(it) } ?: return
        scroller.post {
            val bottom = row.bottom + dpi(16f)
            if (bottom > scroller.scrollY + scroller.height) scroller.smoothScrollTo(0, bottom - scroller.height)
        }
    }

    /**
     * Rows that come and go with a setting, each after the line above it: [views] in that order, so the last is a
     * row, brought into view as they appear. (Kept on the page itself, not in a group of their own: [peek] fades
     * the page's children one by one, all but the row being dragged.)
     */
    private fun showRows(on: Boolean, views: List<View>) {
        val appearing = on && views.last().visibility != View.VISIBLE
        for (v in views) v.visibility = if (on) View.VISIBLE else View.GONE
        if (appearing) reveal(views.last())
    }

    private fun View.isDescendantOf(group: ViewGroup): Boolean {
        var p = parent
        while (p != null) {
            if (p === group) return true
            p = p.parent
        }
        return false
    }

    private fun page() = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dpi(22f), dpi(PAGE_PAD_DP), dpi(22f), dpi(PAGE_PAD_DP))
        // a row being dragged gets a backing a little wider than itself, reaching into the padding (peek)
        clipChildren = false
        clipToPadding = false
        pageBodies += this
    }

    /**
     * While a view slider is dragged ([row], else null): everything but that row fades away, so the picture
     * can be seen changing under the finger, and comes back when the finger lifts.
     */
    private fun peek(row: View?) {
        if (row === peeking) return
        val was = peeking
        peeking = row
        val to = if (row == null) 1f else 0f
        rail.animate().alpha(to).setDuration(PEEK_MS).start()
        // a peek comes only with the menu open, where the line always shows: its own fade (StatusLine.show) runs
        // only between open and closed
        statusLine.animate().alpha(to).setDuration(PEEK_MS).start()
        // the page that is faded is the one the row is on, whatever tab is showing by the time it comes back
        val body = (if (row != null) pageBodies[tab.ordinal] else peekBody) ?: pageBodies[tab.ordinal]
        peekBody = if (row != null) body else null
        for (i in 0 until body.childCount) {
            val c = body.getChildAt(i)
            if (c !== (row ?: was)) c.animate().alpha(to).setDuration(PEEK_MS).start()
        }
        // a backing for the row left standing, a little wider than it. (A background with insets hands its
        // insets to the view as padding: the row keeps its own.)
        (row ?: was)?.let { r ->
            val pad = intArrayOf(r.paddingLeft, r.paddingTop, r.paddingRight, r.paddingBottom)
            r.background = if (row == null) null
            else InsetDrawable(rounded(Color.argb(176, 10, 12, 15), dp(18f)), -dpi(14f), 0, -dpi(14f), 0)
            r.setPadding(pad[0], pad[1], pad[2], pad[3])
        }
        peekAnim?.cancel()
        peekAnim = ValueAnimator.ofInt(peekShade, if (row == null) 255 else 0).apply {
            duration = PEEK_MS
            addUpdateListener {
                peekShade = it.animatedValue as Int
                card.background.alpha = peekShade
                rail.background?.alpha = peekShade
            }
            start()
        }
        on.onPeek(row != null)
    }

    /** Whatever was being dragged, the menu is whole again (the menu is closing, or another tab is wanted). */
    private fun endPeek() = peek(null)

    /** For a picture of the peek (the screenshot test): as if the size slider were held. */
    internal fun peekSizeRow(on: Boolean) = peek(if (on) sizeRow else null)

    // ------------------------------------------------------------------------------------------ channel
    private fun buildChannelPage(): View {
        val p = page()
        // the system on the left, the band on the right, as on the Spectrum tab (BandPickers)
        val head = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        // what the channel is watched as: analog video, or HDZero (its VTX on some of the same channels: with it, the
        // band picker offers HDZero's two bands, HdzBand, and the tiles their channels)
        val systems = listOf("Analog", "HDZero")
        systemPicker = Segmented(context, systems, if (s.hdzero) 1 else 0) { i ->
            s.hdzero = i == 1
            syncChannel()
            if (s.channelMhz > 0) on.onTune()
        }.apply { label = "System" }
        head.addView(systemPicker, BandPickers.systemParams(head, systems.size))
        head.addView(bandName, LinearLayout.LayoutParams(0, -2, 1f).apply { marginEnd = dpi(12f) })
        bands = BandPickers(head, s) { band ->
            s.band = band
            syncChannel()
        }
        p.addView(head)
        for (r in 0 until tiles.size / TILES_PER_ROW) {
            val line = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
            tileRows += line
            for (c in 0 until TILES_PER_ROW) {
                val tile = tiles[r * TILES_PER_ROW + c]
                tile.setOnClickListener {
                    val ch = tile.channel ?: return@setOnClickListener
                    s.channelMhz = ch.mhz
                    s.band = ch.band
                    syncChannel()
                    on.onTune()
                }
                line.addView(tile, LinearLayout.LayoutParams(0, -1, 1f).apply { if (c > 0) marginStart = dpi(8f) })
            }
            p.addView(line, LinearLayout.LayoutParams(-1, dpi(60f)).apply { topMargin = dpi(if (r == 0) TILES_TOP_DP else TILE_GAP_DP) })
        }
        val scan = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        scanButton = PillButton(context, "Scan").apply { setOnClickListener { on.onScan() } }
        scan.addView(scanButton, LinearLayout.LayoutParams(-2, dpi(SCAN_ROW_DP)))
        scan.addView(scanText, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dpi(14f) })
        val chips = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(foundRow)
        }
        scan.addView(chips, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = dpi(12f) })
        p.addView(scan, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dpi(SCAN_TOP_DP) })
        return p
    }

    private fun buildRecordingPage(): View = page().apply {
        addView(SettingRow(context, "Auto-record", "Start after a second of locked analog video",
            Toggle(context, s.autoRecord) { s.autoRecord = it }))
        addView(divider(context))
        addView(SettingRow(context, "Auto-stop", "Save the clip when the picture fades to colour bars",
            Toggle(context, s.autoStop) { s.autoStop = it }))
        addView(divider(context))
        resolutionBox = FrameLayout(context)
        addView(resolutionBox)
        addView(divider(context))
        bitrateButton = PillButton(context, s.dvrQuality.title).apply {
            setOnClickListener { chooseQuality() }
        }
        addView(SettingRow(context, "Bitrate", "Target data rate for the next clip", bitrateButton))
    }

    private fun saveQuality(quality: DvrQuality, custom: Int = s.dvrBitrate) {
        if (quality == DvrQuality.CUSTOM) s.dvrBitrate = custom
        s.dvrQuality = quality
        resolutionStandard = null
        syncResolution()
    }

    private fun effectiveResolution(): DvrResolution {
        val sizes = dvrFormats?.let { DvrResolution.supported(it, recordingPal(), s.wide, s.recordingBitrate) }.orEmpty()
        return s.dvrResolution.takeIf { it in sizes } ?: sizes.firstOrNull() ?: s.dvrResolution
    }

    private fun chooseQuality() {
        val size = effectiveResolution()
        val formats = dvrFormats
        val choices = DvrQuality.entries.filter { quality ->
            quality == DvrQuality.CUSTOM || formats == null ||
                size in DvrResolution.supported(formats, recordingPal(), s.wide, DvrBitrate(quality, s.dvrBitrate))
        }
        val labels = choices.map { quality ->
            if (quality == DvrQuality.CUSTOM) "${quality.title}..." else
                "${quality.title} · ${bitrateMbps(DvrBitrate(quality, s.dvrBitrate).target(size))} Mb/s"
        }.toTypedArray()
        AlertDialog.Builder(context).setTitle("Recording bitrate · ${size.title}")
            .setSingleChoiceItems(labels, choices.indexOf(s.dvrQuality)) { dialog, index ->
                dialog.dismiss()
                val quality = choices[index]
                if (quality == DvrQuality.CUSTOM) editBitrate() else saveQuality(quality)
            }.setNegativeButton("Cancel", null).show()
    }

    private fun editBitrate() {
        val input = EditText(context).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            setSingleLine()
            setText(bitrateMbps(s.dvrBitrate))
            selectAll()
            contentDescription = "Bitrate in Mb/s"
        }
        val dialog = AlertDialog.Builder(context).setTitle("Recording bitrate (Mb/s)").setView(input)
            .setNegativeButton("Cancel", null)
            .setNeutralButton("Use Balanced") { _, _ -> saveQuality(DvrQuality.BALANCED) }
            .setPositiveButton("Save", null).show()
        // The platform's default Save handler dismisses even on an invalid entry. Keep the editor open
        // so the user can correct the number without losing it or changing the previous preference.
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            val rate = parseBitrateMbps(input.text.toString())
            val formats = dvrFormats
            val pal = recordingPal()
            when {
                rate == null -> input.error = "Enter a positive bitrate in Mb/s"
                formats == null -> input.error = "Checking the hardware encoder"
                effectiveResolution() !in DvrResolution.supported(formats, pal, s.wide, DvrBitrate(DvrQuality.CUSTOM, rate)) ->
                    input.error = "Unsupported bitrate for the selected resolution and video standard"
                else -> {
                    saveQuality(DvrQuality.CUSTOM, rate)
                    dialog.dismiss()
                }
            }
        }
    }

    private fun recordingPal() = when (state.recordStd) { "PAL" -> true; "NTSC" -> false; else -> null }

    fun setDvrFormats(formats: Map<DvrFormat, List<DvrEncoder>>) {
        dvrFormats = formats
        resolutionStandard = null
        if (tab == Tab.RECORDING) syncResolution()
    }

    /** Rebuild the selector only when its options change. Frequent status updates must leave an active
     * touch or accessibility focus alone. A selection applies to the next clip, including an auto-start. */
    private fun syncResolution() {
        val wide = s.wide
        if (resolutionStandard == state.recordStd && resolutionWide == wide) return
        resolutionStandard = state.recordStd
        resolutionWide = wide
        val pal = recordingPal()
        val formats = dvrFormats
        val sizes = formats?.let { DvrResolution.supported(it, pal, wide, s.recordingBitrate) }.orEmpty()
        bitrateButton.text = s.dvrQuality.title
        resolutionBox.removeAllViews()
        val aspectHint = "Set 4:3 or 16:9 in View → Aspect ratio."
        if (sizes.isEmpty()) {
            val detail = when {
                formats == null -> "Checking hardware encoder"
                pal == null && formats.isNotEmpty() -> "Tune an analog channel to see available sizes"
                else -> "No compatible hardware encoder for this format"
            }
            resolutionBox.addView(SettingRow(context, "Resolution", "$detail. $aspectHint", View(context)))
            return
        }
        val selected = sizes.indexOf(s.dvrResolution).coerceAtLeast(0)
        fun showRate(size: DvrResolution) {
            bitrateButton.text = "${s.dvrQuality.title} · ${bitrateMbps(s.recordingBitrate.target(size))} Mb/s"
        }
        showRate(sizes[selected])
        fun detail(size: DvrResolution): String {
            if (pal == null && size == DvrResolution.DEFAULT) {
                val ntsc = size.output(false, wide)
                val palSize = size.output(true, wide)
                return "NTSC ${ntsc.width} × ${ntsc.height} · PAL ${palSize.width} × ${palSize.height}. $aspectHint"
            }
            val output = size.output(pal == true, wide)
            return "Next clip: ${output.width} × ${output.height}. $aspectHint"
        }
        lateinit var row: SettingRow
        val picker = Segmented(context, sizes.map { it.title }, selected) { i ->
            s.dvrResolution = sizes[i]
            showRate(sizes[i])
            row.detailView.text = detail(sizes[i])
        }
        row = SettingRow(context, "Resolution", detail(sizes[selected]), picker)
        resolutionBox.addView(row)
    }

    /**
     * The pickers follow [Settings.band] / [Settings.channelMhz] / [Settings.hdzero] (after a tap here, or when a scan
     * chose a channel). With HDZero the band picker is HDZero's, and the tiles are its band's channels.
     */
    fun syncChannel() {
        systemPicker.select(if (s.hdzero) 1 else 0)
        bands.sync(if (s.hdzero) ChannelSystem.HDZERO else ChannelSystem.ANALOG)
        bandName.text = if (s.hdzero) "" else Channels.bands[Channels.indexOf(s.band)].second
        val list = if (s.hdzero) HdzBand.of(s.band).channels else Channels.of(s.band)
        for ((i, tile) in tiles.withIndex()) {
            val ch = list.getOrNull(i)
            tile.channel = ch
            tile.chosen = ch?.mhz == s.channelMhz
            tile.bars = ch?.let { barsOn(it) } ?: 0
        }
        // a row with no channel goes, and the rows left share the height (onMeasure)
        for ((r, row) in tileRows.withIndex()) row.visibility = if (r * TILES_PER_ROW < list.size) View.VISIBLE else View.GONE
        spectrumPage.sync()
    }

    private fun barsOn(ch: Channel): Int {
        val f = state.found.filter { abs(it.mhz - ch.mhz) < Channels.SAME_CHANNEL_MHZ }.maxByOrNull { it.snrDb } ?: return 0
        return barsFor(f.snrDb).coerceAtLeast(1)
    }

    // ------------------------------------------------------------------------------------------ view
    private fun buildViewPage(): View {
        val p = page()
        p.addView(SettingRow(context, "Aspect ratio", "An analog camera's. HDZero follows what the VTX says",
            Segmented(context, listOf("4:3", "16:9"), if (s.wide) 1 else 0) { i ->
                s.wide = i == 1
                requestLayout()   // the preview takes the picture's shape
                on.onView()
            }
                .sized(dpi(150f))))
        p.addView(divider(context))
        fitRow = SettingRow(context, "Scaling", fitWords[s.fit],
            Segmented(context, listOf("Fit", "Stretch", "Crop"), s.fit) { i ->
                s.fit = i
                fitRow.detailView.text = fitWords[i]
                on.onView()
            }.sized(dpi(216f)))
        p.addView(fitRow)
        /** A slider for the picture's place, size or brightness: the picture is shown full while it is dragged (peek). */
        fun sliderRow(title: String, words: () -> String, min: Float, max: Float, value: Float, detent: Float,
                      fromDetent: Boolean = false, set: (Float) -> Unit): SettingRow {
            lateinit var row: SettingRow
            row = SettingRow(context, title, words(),
                Slider(context, min, max, value, detent, fromDetent) { v, done ->
                    set(v)
                    row.detailView.text = words()
                    peek(if (done) null else row)
                    on.onView()
                }.sized(dpi(216f)))
            return row
        }
        sizeDivider = divider(context)
        p.addView(sizeDivider)
        sizeRow = sliderRow("Size", { "${percent(s.scale)}% of the screen" }, Settings.SCALE_MIN, Settings.SCALE_MAX,
            s.scale, 1f) { s.scale = it }
        p.addView(sizeRow)
        p.addView(divider(context))
        // Set: the value's row under the choice
        val brightnessRows = listOf(divider(context),
            sliderRow("Brightness value", { "${percent(s.brightness)}%" }, 0f, 1f, s.brightness, 1f) { s.brightness = it })
        p.addView(SettingRow(context, "Screen brightness", "Forced screen brightness",
            Segmented(context, listOf("Auto", "Set"), if (s.brightnessSet) 1 else 0) { i ->
                s.brightnessSet = i == 1
                showRows(s.brightnessSet, brightnessRows)
                on.onView()
            }.sized(dpi(170f))))
        for (v in brightnessRows) p.addView(v)
        showRows(s.brightnessSet, brightnessRows)
        p.addView(divider(context))
        p.addView(SettingRow(context, "Goggles", "Two pictures side by side, one for each eye in goggles that hold a phone",
            Toggle(context, s.goggles) { v ->
                s.goggles = v
                showEyeRows()
                on.onView()
            }))
        // with goggles on, these take the place of Size
        fun eyeRow(row: SettingRow) {
            val line = divider(context)
            p.addView(line)
            p.addView(row)
            eyeViews += line
            eyeViews += row
        }
        eyeRow(sliderRow("Size", { "${percent(s.gogglesScale)}% of each half of the screen" }, Settings.SCALE_MIN,
            Settings.SCALE_MAX, s.gogglesScale, 1f) { s.gogglesScale = it })
        eyeRow(sliderRow("Eye spacing", { "Slide until the two pictures line up with the lenses" }, -1f, 1f, s.eyeSpacing, 0f,
            fromDetent = true) { s.eyeSpacing = it })
        eyeRow(sliderRow("Horizontal offset", { "Moves both pictures left or right" }, -1f, 1f, s.eyeOffsetX, 0f,
            fromDetent = true) { s.eyeOffsetX = it })
        eyeRow(sliderRow("Vertical offset", { "Moves both pictures down or up" }, -1f, 1f, s.eyeOffsetY, 0f,
            fromDetent = true) { s.eyeOffsetY = it })
        showEyeRows()
        return p
    }

    private fun percent(scale: Float) = (scale * 100).roundToInt()

    /**
     * With goggles on, their rows show (the last brought into view as they appear) and the screen's own Size row
     * gives way to theirs.
     */
    private fun showEyeRows() {
        showRows(s.goggles, eyeViews)
        showRows(!s.goggles, listOf(sizeDivider, sizeRow))
    }

    // ------------------------------------------------------------------------------------------ picture
    private fun buildPicturePage(): View {
        val p = page()
        fun toggle(title: String, words: String, value: Boolean, set: (Boolean) -> Unit) =
            SettingRow(context, title, words, Toggle(context, value) { v ->
                set(v)
                on.onPicture()
            })
        p.addView(toggle("Comb filter", "A sharper picture with no rainbow fringes on text and fine detail. Off saves processing",
            s.comb) { s.comb = it })
        p.addView(divider(context))
        p.addView(toggle("Smooth lines", "A steady picture with clean diagonals instead of stair steps", s.smoothLines) { s.smoothLines = it })
        p.addView(divider(context))
        maxHzRow = toggle("Max screen Hz", MAX_HZ_WORDS, s.maxScreenHz) { s.maxScreenHz = it }
        p.addView(maxHzRow)
        p.addView(divider(context))
        vsyncRow = toggle("Vsync", "On: Show only complete video frames. Off: Draw rows of each frame as they arrive, minimises latency",
            s.vsync) { s.vsync = it }
        p.addView(vsyncRow)
        p.addView(divider(context))
        p.addView(toggle("HDZero OSD", "The flight controller's on-screen display over an HDZero picture, as the goggles show it",
            s.osd) { s.osd = it })
        return p
    }

    /** Vsync was set from outside the menu (the debug extra): its switch follows [Settings]. */
    fun syncVsync() = (vsyncRow.control as Toggle).set(s.vsync, animate = false)

    /**
     * The screen's refresh rate, said under Max screen Hz: [now], and where it differs [flying], what it was the
     * last time the menu was closed (0: not known). An open menu can hold the screen at a faster rate than it runs
     * at with the picture alone.
     */
    fun showScreenHz(now: Float, flying: Float) {
        fun hz(v: Float) = if (abs(v - v.roundToInt()) < 0.01f) "${v.roundToInt()} Hz" else "%.2f Hz".format(v)
        maxHzRow.detailView.text = MAX_HZ_WORDS + when {
            now <= 0 -> ""
            flying > 0 && hz(flying) != hz(now) -> "\nScreen now ${hz(now)}, ${hz(flying)} with the menu closed"
            else -> "\nScreen now ${hz(now)}"
        }
    }

    // ------------------------------------------------------------------------------------------ signal
    private fun buildSignalPage(): View {
        val p = page()
        p.addView(SettingRow(context, "Sample rate", "40 hears more of the channel. 20 is easier on the USB link, and takes over by itself when 40 keeps dropping out",
            Segmented(context, listOf("40 MS/s", "20 MS/s"), if (s.rate40) 0 else 1) { i ->
                s.rate40 = i == 0
                offsetRow.setAvailable(s.rate40)
                on.onSignal()
            }.sized(dpi(184f))))
        p.addView(divider(context))
        p.addView(SettingRow(context, "Diversity", "Combine adds both of the adapter's antennas, so a fade on one is covered by the other. Best uses the cleaner one, for less processing",
            Segmented(context, listOf("Off", "Best", "Combine"), Diversity.entries.indexOf(s.diversity)) { i ->
                s.diversity = Diversity.entries[i]
                on.onSignal()
            }.sized(dpi(216f))))
        p.addView(divider(context))
        // at 20 MS/s the stream is too narrow to sit beside the channel, and the radio stays centred whatever this says
        offsetRow = SettingRow(context, "Tune beside the channel", "Keeps the chip's blind spot out of the picture, where it would show as stripes at the left edge and ghost outlines. Needs sample rate 40",
            Toggle(context, s.offsetTune) { v -> s.offsetTune = v; on.onSignal() })
        offsetRow.setAvailable(s.rate40)
        p.addView(offsetRow)
        p.addView(divider(context))
        // where the radio is not beside the channel (20 MS/s, the switch above off): the same stripes, undone in the
        // samples. It costs processing, which a slower phone may rather keep.
        p.addView(SettingRow(context, "Blind spot repair", "Clears the blind spot's stripes and ghost outlines on a strong signal, at sample rate 20 or when not tuned beside the channel",
            Toggle(context, s.blindSpotRepair) { v -> s.blindSpotRepair = v; on.onSignal() }))
        p.addView(divider(context))
        gainPicker = Segmented(context, listOf("Auto", "Manual"), if (s.gainAuto) 0 else 1) { i ->
            s.gainAuto = i == 0
            showGainRow()
            on.onSignal()
        }.sized(dpi(170f))
        p.addView(SettingRow(context, "Gain", "Automatic turns itself down while a close transmitter overloads the adapter. Manual holds the gain you set",
            gainPicker))
        gainDivider = divider(context)
        p.addView(gainDivider)
        gainRow = SettingRow(context, "Manual gain", gainWords(),
            Slider(context, 0f, Settings.GAIN_MAX, s.gainDb, 30f) { v, done ->
                s.gainDb = v.roundToInt().toFloat()
                gainRow.detailView.text = gainWords()
                // a new gain interrupts the picture: told once, when the finger lifts, and only for a new value
                if (done && s.gainDb != gainApplied) {
                    gainApplied = s.gainDb
                    on.onSignal()
                }
            }.apply { spoken = { "${it.roundToInt()} dB" } }.sized(dpi(216f)))
        p.addView(gainRow)
        showGainRow()
        p.addView(divider(context))
        stats.setLineSpacing(dp(3f), 1f)
        p.addView(stats, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dpi(12f) })
        return p
    }

    private fun gainWords() = "${s.gainDb.roundToInt()} dB"

    /** The gain was set from outside the menu (the debug extra): its controls follow [Settings]. */
    fun syncGain() {
        gainApplied = s.gainDb
        (gainRow.control as Slider).set(s.gainDb)
        gainRow.detailView.text = gainWords()
        gainPicker.select(if (s.gainAuto) 0 else 1, animate = false)
        showGainRow()
    }

    private fun showGainRow() = showRows(!s.gainAuto, listOf(gainDivider, gainRow))

    private fun <T : View> T.sized(width: Int): T = apply { layoutParams = LinearLayout.LayoutParams(width, dpi(38f)) }

    companion object {
        /** What Max screen Hz says of itself; the screen's rate now goes under it ([showScreenHz]). */
        const val MAX_HZ_WORDS = "Force max screen refresh rate, minimises latency"
        const val RAIL_DP = 204f
        /** A screen lower than this is short: most phones held sideways are, by a little. */
        const val SHORT_DP = 400f
        const val PEEK_MS = 150L
        const val OPEN_MS = 240L
        const val CLOSE_MS = 200L
        /** The preview is no lower than this (dp), and sits at least this far below the tabs. */
        const val PREVIEW_MIN_DP = 64f
        const val PREVIEW_GAP_DP = 8f
        /** Along the top, the whole width: one line of the status's words, with a gap under it (dp). */
        const val STATUS_ROW_DP = 24f
        /** The margin above and below the menu, against the one at its sides. */
        const val VERTICAL_MARGIN = 0.65f
        /** A page's padding above and below (dp). */
        const val PAGE_PAD_DP = 16f
        /** On the channel page (dp): the gap above the tiles, the one above the scan row, and the scan row's height. */
        const val TILES_TOP_DP = 12f
        const val SCAN_TOP_DP = 14f
        const val SCAN_ROW_DP = 40f
        /**
         * Height (dp) of everything on the channel page but its rows of tiles and the TILE_GAP_DP between them: its
         * padding, the row of the system and band pickers, the gap above the tiles and the scan row with its own.
         */
        const val CHANNEL_PAGE_REST = 2 * PAGE_PAD_DP + BandPickers.ROW_DP + TILES_TOP_DP + SCAN_TOP_DP + SCAN_ROW_DP
        /** The channel tiles: so many to a row, so far apart (dp), and no lower than this (dp) in a third row. */
        const val TILES_PER_ROW = 4
        const val TILE_GAP_DP = 8f
        const val TILE_MIN_DP = 42f
    }

    // ------------------------------------------------------------------------------------------ state
    fun render(new: MenuState) {
        state = new.copy(found = new.found.filter { it.mhz.isFinite() && it.mhz > 0 })   // nothing to tune otherwise
        statusLine.render(state, isOpen)
        recordButton.visibility = if (!isOpen && (state.recordStd.isNotEmpty() || state.recording)) View.VISIBLE else View.GONE
        val caption = when {
            state.saving -> "Saving…"
            state.recording -> "Stop recording"
            else -> "Record"
        }
        if (recordButton.text != caption) {
            recordButton.text = caption
            recordButton.compoundDrawablePadding = dpi(6f)
            recordButton.setCompoundDrawablesRelative(if (state.recording && !state.saving) recordingDot else null, null, null, null)
        }
        if (recordButton.isEnabled == state.saving) recordButton.isEnabled = !state.saving
        if (isOpen) renderBody(state)   // closed, the rest is not on screen: open() catches it up
    }

    /** The rail (the dot and the headline over the preview) and the card's pages. */
    private fun renderBody(st: MenuState) {
        if (tab == Tab.RECORDING) syncResolution()
        (dot.background as GradientDrawable).setColor(when (st.tone) {
            Tone.LIVE -> Skin.ACCENT
            Tone.BUSY -> Color.WHITE
            Tone.WARN -> Skin.WARN
            Tone.ERROR -> Skin.ERROR
            Tone.IDLE -> Skin.TEXT_3
        })
        // a locked picture speaks for itself: over it only the dot
        if (statusTitle.text.toString() != st.headline) statusTitle.text = st.headline
        statusTitle.visibility = if (st.locked || st.headline.isEmpty()) View.GONE else View.VISIBLE

        scanButton.isEnabled = st.radioReady && !st.scanning
        scanButton.text = if (st.scanning) "Scanning" else "Scan"
        val words = when {
            st.scanning -> "${st.scanStep} of ${st.scanSteps}"
            !st.radioReady -> ""
            st.scanFoundNothing -> "No video found on any channel"
            st.found.isEmpty() -> "Looks for video on every channel"
            else -> ""
        }
        if (scanText.text.toString() != words) scanText.text = words
        scanText.visibility = if (words.isEmpty()) View.GONE else View.VISIBLE
        if (st.found != foundShown) {
            foundShown = st.found
            foundRow.removeAllViews()
            for (f in st.found.sortedByDescending { it.snrDb }) {
                // a signal further than that from any channel is shown, saved and tuned by its own frequency; HDZero
                // found is on one of HDZero's own channels (R7, not F8)
                val ch = if (f.hdz) HdzBand.channelAt(f.mhz, Channels.SAME_CHANNEL_MHZ)
                    else Channels.nearest(f.mhz, s.band, Channels.SAME_CHANNEL_MHZ)
                val name = ch?.name ?: "${f.mhz.roundToInt()}"
                val chip = FoundChip(context, if (f.hdz) "HDZ $name" else name, barsFor(f.snrDb).coerceAtLeast(1))
                chip.setOnClickListener {
                    s.choose(ch, f.mhz, f.hdz)
                    syncChannel()
                    on.onTune()
                }
                foundRow.addView(chip, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(8f) })
            }
            for (tile in tiles) tile.bars = tile.channel?.let { barsOn(it) } ?: 0
        }
        if (stats.text.toString() != st.stats) stats.text = st.stats
        spectrumPage.render(st)
    }
}
