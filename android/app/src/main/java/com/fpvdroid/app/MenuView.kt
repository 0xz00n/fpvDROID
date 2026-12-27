package com.fpvdroid.app

import android.animation.ValueAnimator
import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.InsetDrawable
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.animation.DecelerateInterpolator
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

enum class Tone { IDLE, BUSY, LIVE, WARN, ERROR }

/** The menu's tabs, in the rail's order. [title]: its name (a string resource). */
enum class Tab(val title: Int) {
    CHANNEL(R.string.tab_channel), SPECTRUM(R.string.tab_spectrum), VIEW(R.string.tab_view),
    PICTURE(R.string.tab_picture), SIGNAL(R.string.tab_signal), DVR(R.string.tab_dvr)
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
    /** The analog standard or HDZero mode of the picture watched, once the decoder has locked to it; null: none. */
    val videoStd: VideoStd? = null,
    /** The Record button (DvrControl): once a clip is started, Stop stays through a loss of sync. */
    val record: RecordState = RecordState.Off,
    /** The watch's figures for the info section of the full-screen picture ([InfoLine]); null: no watch. */
    val info: WatchInfo? = null,
    /** The Signal tab's Developer options (DevTools): an IQ capture and the logs, saved to the phone. */
    val dev: DevState = DevState(),
    /** ... and the USB check there ([UsbCheck]). */
    val usbCheck: UsbCheckState = UsbCheckState.Idle,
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
 * Closed ([close]), the status line is left of it: in its place, over the picture, while it has something to say
 * ([MenuState.sayOverPicture]). And in the screen's black beside the picture the info section comes ([InfoLine]; not
 * with goggles on): the watch's figures, the Record button and, where the Developer options have it, the IQ capture's.
 * Touches then go through to the picture, but for the status line's action and those buttons.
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
        /** The DVR tab wants the clips kept within the space set for them and counted ([setDvrClips]): it was opened,
         * or that space ([Settings.dvrKeepGb]) was changed. */
        fun onDvrCount() {}
        /** The DVR tab's Record microphone was turned on: [Settings.dvrMic] is to be set if Android allows it, which may
         * mean asking the user, and [syncDvr] to show what came of it. */
        fun onDvrMic() {}
        /** Developer options: capture the next [seconds] of the watched channel's IQ, and [again] and again until
         * [onStopCapture] ([DevTools.startCapture]). */
        fun onCapture(seconds: Double, again: Boolean) {}
        /** ... no more of them after the one under way; one still waiting for samples is taken back. */
        fun onStopCapture() {}
        /** ... save the logs to the phone. */
        fun onSaveLogs() {}
        /** ... begin the USB check, or stop the one under way ([UsbCheck]). */
        fun onUsbCheck() {}
        /** ... show the folder they are saved to. */
        fun onOpenDevFolder() {}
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
    /** Open: the whole menu. Closed: the status line, while it has something to say, and the info section. */
    var isOpen = true
        private set
    /** The Spectrum tab is on screen: only then is the spectrum worth reading for it. */
    val showsSpectrum get() = isOpen && tab == Tab.SPECTRUM
    /** The picture fills the screen: the menu is closed, or has stepped aside for a view slider being dragged. */
    val pictureFull get() = !isOpen || peeking != null
    private val group = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }   // status line, rail + card
    internal val body = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL }   // the rail and the card
    private lateinit var rail: View
    private lateinit var railPanel: RailPanel        // the rail's background, with the preview's hole in it
    private lateinit var preview: PreviewTile
    private lateinit var previewBox: FrameLayout     // the preview and the status badge over it
    private lateinit var badge: LinearLayout         // ... the badge: the dot and the headline
    private val previewAt = Rect()                   // where the listener was last told the preview is
    private lateinit var card: FrameLayout
    private val pageBodies = ArrayList<LinearLayout>()
    private var peeking: View? = null
    private var peekBody: LinearLayout? = null   // the page whose other rows the peek has faded
    private var peekShade = 255                  // how much of the scrim and the card is showing, 0..255
    private var peekAnim: ValueAnimator? = null
    private var cutLeft = 0    // a camera cutout's share of either end of the screen, and of its foot, px
    private var cutRight = 0
    private var cutBottom = 0

    // status: the dot and the headline over the preview; the words along the top
    private val dot = View(ctx)
    internal val statusTitle = label(ctx, "", 13.5f, Skin.TEXT, medium = true).overPicture().apply {
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }
    internal val statusLine = StatusLine(ctx) { on.onStatusAction() }
    internal val infoLine = InfoLine(ctx) { on.onRecord() }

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
    private val scanText = label(ctx, "", 12.5f, Skin.TEXT_2)
    private val foundRow = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
    private var foundShown: List<Found>? = null

    private lateinit var spectrumPage: SpectrumPage
    private lateinit var picturePage: PicturePage
    private lateinit var dvrPage: DvrPage

    // view page
    private lateinit var fitRow: SettingRow
    private lateinit var sizeRow: SettingRow
    private lateinit var sizeDivider: View          // the line above it: both give way to the goggles rows
    private val eyeViews = mutableListOf<View>()   // goggles only: their rows, each after the line above it

    // signal page
    private lateinit var offsetRow: SettingRow
    private lateinit var gainRow: SettingRow
    private lateinit var gainPicker: Segmented
    private var gainApplied = s.gainDb   // the manual gain the radio was last told
    private lateinit var gainDivider: View
    private val stats = label(ctx, "", 12.5f, Skin.TEXT_2)
    private lateinit var devOptions: DevOptions

    // Everything the pages read while they are built has to be declared above this point: Kotlin runs property
    // initialisers and init blocks in the order they are written.
    private val fitWords = listOf(R.string.scaling_fit_detail, R.string.scaling_stretch_detail, R.string.scaling_crop_detail)
        .map { str(it) }

    init {
        // no background: behind the menu the screen is black but for the picture in the preview
        isClickable = true   // touches stop here: nothing behind the menu reacts
        rail = buildRail()
        railPanel = RailPanel(Skin.PANEL, dp(22f), Skin.STROKE, dpi(1f))   // holed where the preview is (onLayout)
        rail.background = railPanel
        rail.setPadding(dpi(8f), dpi(8f), dpi(8f), dpi(8f))
        card = FrameLayout(ctx).apply {
            background = rounded(Skin.PANEL, dp(22f), Skin.STROKE, dpi(1f))
            clipToOutline = true
        }
        for (t in Tab.entries) pages += scrolling(when (t) {
            Tab.CHANNEL -> buildChannelPage()
            Tab.SPECTRUM -> page().also { spectrumPage = SpectrumPage(it, s, on, ::syncChannel) }
            Tab.VIEW -> buildViewPage()
            Tab.PICTURE -> page().also { picturePage = PicturePage(it, s, on::onPicture) }
            Tab.SIGNAL -> buildSignalPage()
            Tab.DVR -> page().also { dvrPage = DvrPage(it, s, on::onDvrCount, on::onDvrMic) { state.record.std } }
        })
        for (p in pages) card.addView(p, LayoutParams(-1, -1))
        // along the top, the whole width: a line of the status's words, in from either end as far as the tabs' and
        // the card's words are; under it the rail and the card
        statusLine.setPadding(dpi(STATUS_PAD_DP), 0, dpi(STATUS_PAD_DP), 0)
        group.addView(statusLine, LinearLayout.LayoutParams(-1, dpi(STATUS_ROW_DP)))
        body.addView(rail, LinearLayout.LayoutParams(dpi(RAIL_DP), -1))
        body.addView(card, LinearLayout.LayoutParams(0, -1, 1f).apply { marginStart = dpi(12f) })
        group.addView(body, LinearLayout.LayoutParams(-1, 0, 1f))
        addView(group, LayoutParams(-1, -1, Gravity.CENTER))
        // over the closed menu, the whole screen, so that its Record button receives its own taps (where it lies:
        // placeInfo); a touch anywhere else goes through it
        addView(infoLine, LayoutParams(-1, -1))
        setOnApplyWindowInsetsListener { _, insets ->
            // keep clear of a camera cutout at either end (the picture runs under it, the menu and the info section do not)
            val cut = insets.displayCutout
            val left = cut?.safeInsetLeft ?: 0
            val right = cut?.safeInsetRight ?: 0
            val bottom = cut?.safeInsetBottom ?: 0
            if (left != cutLeft || right != cutRight || bottom != cutBottom) {
                cutLeft = left
                cutRight = right
                cutBottom = bottom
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
     * On a phone a compact group in the middle of the screen; on a tablet as much of the screen as [MenuShape] allows,
     * its rail (and so the preview) a share of the width, the channel tiles taller and the settings sharing what
     * height the card can spare. The sizes are set in the layout parameters as they stand: setting the parameters
     * anew would ask for another layout from inside this one.
     */
    override fun onMeasure(w: Int, h: Int) {
        val shape = MenuShape.of(resources.configuration)
        val lp = group.layoutParams
        lp.width = min(MeasureSpec.getSize(w), dpi(shape.maxWidth))
        lp.height = min(MeasureSpec.getSize(h), dpi(shape.maxHeight))
        // the margin round the menu (the status's line inside it at the top): less of it on a short screen, where
        // every line counts, and above and below a third less again than at the sides
        val base = dpi(if (lp.height < dpi(SHORT_DP)) 12f else 18f)
        val ends = (base * VERTICAL_MARGIN).roundToInt()
        group.setPadding(max(base, cutLeft + dpi(8f)), ends, max(base, cutRight + dpi(8f)), ends)
        placeInfo(MeasureSpec.getSize(w), MeasureSpec.getSize(h))
        val inside = lp.width - group.paddingLeft - group.paddingRight
        val cardHeight = lp.height - group.paddingTop - group.paddingBottom - dpi(STATUS_ROW_DP)
        fitRail(max(dpi(RAIL_DP), (inside * shape.railShare).roundToInt()), cardHeight)
        // two rows, or three for HDZero's Raceband (lower, down to TILE_MIN_DP, so that the scan row still fits)
        val rows = tileRows.count { it.visibility == View.VISIBLE }
        val tileHeight = ((cardHeight - dpi(CHANNEL_PAGE_REST) - (rows - 1) * dpi(TILE_GAP_DP)) / rows)
            .coerceIn(dpi(if (rows > 2) TILE_MIN_DP else 56f), dpi(shape.tileMax))
        for (r in tileRows) r.layoutParams.height = tileHeight
        for (page in pageBodies) for (i in 0 until page.childCount) {
            val row = page.getChildAt(i) as? SettingRow ?: continue
            (row.layoutParams as LinearLayout.LayoutParams).weight = shape.rowWeight
        }
        super.onMeasure(w, h)
    }

    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        super.onLayout(changed, l, t, r, b)
        railPanel.hole(Rect().also(previewBox::getHitRect), preview.radius)   // (the box is the rail's own child)
        placePreview()
    }

    /**
     * The info section goes where the picture, full on a screen of [w] x [h] px, leaves the screen black ([InfoPlace]):
     * by the view settings, which the menu may have changed since it was last closed, and the picture's shape.
     */
    private fun placeInfo(w: Int, h: Int) {
        val to = InfoPlace.of(w, h, pictureBox(w.toFloat(), h.toFloat(), s.view), cutLeft, cutRight, cutBottom,
            resources.displayMetrics.density)
        // a column stops under the status line's row, the Record button is level with it
        infoLine.place(to, InfoFrame(cutLeft, cutRight, cutBottom, top = group.paddingTop + dpi(STATUS_ROW_DP),
            statusTop = group.paddingTop))
        // While the section is up the status line ends short of the Record button at the top (its words cut short, its
        // action before the button); else it has the whole width.
        val (fromLeft, fromRight) = infoLine.recordReach(w)
        val pad = dpi(STATUS_PAD_DP)
        val start = max(pad, fromLeft + pad - group.paddingLeft)
        val end = max(pad, fromRight + pad - group.paddingRight)
        if (statusLine.paddingLeft != start || statusLine.paddingRight != end) statusLine.setPadding(start, 0, end, 0)
    }

    /**
     * The listener hears where the preview is (the picture is drawn there). Whatever moved it (another aspect ratio,
     * another screen, a frame of the [slide]), this runs after it: its place in the layout, and as far down as the
     * slide has it.
     */
    private fun placePreview() {
        val at = Rect(0, 0, preview.width, preview.height)
        offsetDescendantRectToMyCoords(preview, at)
        at.offset(0, body.translationY.roundToInt())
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
        body.translationY = dp(SLIDE_DP)
        placePreview()
        slide(1f, 0f, OPEN_MS, null)
    }

    /** The rail and the card go; the status line stays in its place while it has something to say. */
    fun close() {
        if (!isOpen) return
        isOpen = false        // before the peek ends: the listener hears of that with the menu already closed
        endPeek()
        isClickable = false   // a tap anywhere but on the line's action is a tap on the picture
        render(state)
        body.animate().cancel()
        slide(0f, dp(SLIDE_DP), CLOSE_MS) { body.visibility = View.INVISIBLE }   // not GONE: the preview keeps its place
    }

    /** The rail and the card fade and move to [alpha] and [y] px down; the picture follows the preview, every frame. */
    private fun slide(alpha: Float, y: Float, ms: Long, after: Runnable?) =
        body.animate().alpha(alpha).translationY(y).setDuration(ms).setInterpolator(DecelerateInterpolator(1.5f))
            .setUpdateListener { placePreview() }.withEndAction(after).start()

    // ------------------------------------------------------------------------------------------ rail
    private fun buildRail(): View {
        // The tabs at the top, the preview always at the bottom, in place of a Close button; should the tabs not
        // fit above it on some very short screen, they scroll.
        val whole = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        val rail = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        for ((i, which) in Tab.entries.withIndex()) {
            val t = label(context, str(which.title), TAB_SP, Skin.TEXT_2).apply {
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dpi(14f), 0, dpi(14f), 0)
                isClickable = true
                setOnClickListener { showTab(which) }
            }
            tabViews += t
            rail.addView(t, LinearLayout.LayoutParams(-1, dpi(TAB_DP)).apply { topMargin = if (i == 0) 0 else dpi(TAB_GAP_DP) })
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
        badge = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            // it grows from the preview's corner (fitRail), so that its distance from there grows with it
            pivotX = -dp(BADGE_SIDE_DP)
            pivotY = -dp(BADGE_TOP_DP)
        }
        dot.background = GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(Skin.TEXT_3) }
        badge.addView(dot, LinearLayout.LayoutParams(dpi(8f), dpi(8f)))
        badge.addView(statusTitle, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dpi(7f) })
        box.addView(badge, LayoutParams(-2, -2, Gravity.TOP or Gravity.START).apply {
            topMargin = dpi(BADGE_TOP_DP)
            marginStart = dpi(BADGE_SIDE_DP)
        })
        whole.addView(box, LinearLayout.LayoutParams(-1, dpi(PREVIEW_MIN_DP)).apply { topMargin = dpi(PREVIEW_GAP_DP) })
        return whole
    }

    /**
     * Makes the rail [width] px wide, and shares its [height] px between the tabs and the preview under them. The
     * preview takes the picture's own shape at the rail's width, and the tabs what that leaves: up to [TAB_DP] as on a
     * phone, or [tabScale] times that on a tablet, their words with them; and down to [TAB_MIN_DP]. Should that still
     * be too much, the preview gives way, down to [PREVIEW_MIN_DP]; then the tabs scroll. What lies over the preview is
     * as much larger than on a phone as the preview is.
     */
    private fun fitRail(width: Int, height: Int) {
        rail.layoutParams.width = width
        val padding = rail.paddingLeft + rail.paddingRight
        val across = width - padding
        val least = dpi(PREVIEW_MIN_DP)
        val shape = max(least, (across / s.aspect).roundToInt())
        val room = height - rail.paddingTop - rail.paddingBottom - dpi(PREVIEW_GAP_DP) -
            (tabViews.size - 1) * dpi(TAB_GAP_DP)   // the tabs' and the preview's
        val screen = resources.configuration
        val most = dpi(TAB_DP * tabScale(screen) / uiScale(screen))   // (dp are uiScale times larger already)
        val tab = ((room - shape) / tabViews.size).coerceIn(dpi(TAB_MIN_DP), most)
        val tile = (room - tabViews.size * tab).coerceIn(least, shape)
        val words = TAB_SP * max(1f, tab.toFloat() / dpi(TAB_DP))
        for (t in tabViews) {
            t.layoutParams.height = tab
            t.setTextSize(TypedValue.COMPLEX_UNIT_SP, words)   // (asks for a layout only if that is news)
        }
        previewBox.layoutParams.height = tile
        val scale = max(1f, across.toFloat() / (dpi(RAIL_DP) - padding))
        preview.signScale = scale
        badge.scaleX = scale
        badge.scaleY = scale
        badge.layoutParams.width = (across / scale - 2 * dp(BADGE_SIDE_DP)).roundToInt()   // a long headline ends in dots
    }

    fun showTab(to: Tab, animate: Boolean = true) {
        endPeek()
        val was = tab
        tab = to
        if (to == Tab.DVR) {
            dvrPage.sync()
            on.onDvrCount()
        }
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
        val systems = listOf(str(R.string.system_analog), str(R.string.system_hdzero))
        systemPicker = Segmented(context, systems, if (s.hdzero) 1 else 0) { i ->
            s.hdzero = i == 1
            syncChannel()
            if (s.channelMhz > 0) on.onTune()
        }.apply { label = str(R.string.picker_system) }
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
        scanButton = PillButton(context, str(R.string.scan)).apply { setOnClickListener { on.onScan() } }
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

    /** The hardware encoders the DVR can use, by picture format (DvrEncoders.byFormat), once the app has asked. */
    fun setDvrFormats(formats: Map<DvrFormat, List<DvrEncoder>>) {
        dvrPage.formats = formats
    }

    /** The clips in the DVR's folder, as the app last counted them, and the bytes [free] where they are (null: not
     * known). */
    fun setDvrClips(clips: DvrClips, free: Long?) = dvrPage.counted(clips, free)

    /** The DVR tab shows [Settings.dvrMic] as it is now. */
    fun syncDvr() = dvrPage.sync()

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
        p.addView(SettingRow(context, str(R.string.aspect_ratio), str(R.string.aspect_ratio_detail),
            Segmented(context, listOf("4:3", "16:9"), if (s.wide) 1 else 0) { i ->
                s.wide = i == 1
                requestLayout()   // the preview takes the picture's shape
                on.onView()
            }
                .sized(dpi(150f))))
        p.addView(divider(context))
        fitRow = SettingRow(context, str(R.string.scaling), fitWords[s.fit],
            Segmented(context, listOf(str(R.string.scaling_fit), str(R.string.scaling_stretch), str(R.string.scaling_crop)), s.fit) { i ->
                s.fit = i
                fitRow.detailView.text = fitWords[i]
                on.onView()
            }.sized(dpi(216f)))
        p.addView(fitRow)
        /** A slider for the picture's place, size or brightness: the picture is shown full while it is dragged (peek). */
        fun sliderRow(title: Int, words: () -> String, min: Float, max: Float, value: Float, detent: Float,
                      fromDetent: Boolean = false, set: (Float) -> Unit): SettingRow {
            lateinit var row: SettingRow
            row = SettingRow(context, str(title), words(),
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
        sizeRow = sliderRow(R.string.size, { str(R.string.size_detail, percent(s.scale)) }, Settings.SCALE_MIN, Settings.SCALE_MAX,
            s.scale, 1f) { s.scale = it }
        p.addView(sizeRow)
        p.addView(divider(context))
        // (the section is away while the menu is open: it comes with its figures as the menu closes)
        p.addView(SettingRow(context, str(R.string.info_detail), str(R.string.info_detail_detail),
            Segmented(context, InfoDetail.entries.map { str(it.label) }, s.infoDetail.ordinal) { i ->
                s.infoDetail = InfoDetail.entries[i]
            }.sized(dpi(240f))))
        p.addView(divider(context))
        // Set: the value's row under the choice
        val brightnessRows = listOf(divider(context),
            sliderRow(R.string.brightness_value, { str(R.string.percent, percent(s.brightness)) }, 0f, 1f, s.brightness, 1f) { s.brightness = it })
        p.addView(SettingRow(context, str(R.string.screen_brightness), str(R.string.screen_brightness_detail),
            Segmented(context, listOf(str(R.string.choice_auto), str(R.string.screen_brightness_set)), if (s.brightnessSet) 1 else 0) { i ->
                s.brightnessSet = i == 1
                showRows(s.brightnessSet, brightnessRows)
                on.onView()
            }.sized(dpi(170f))))
        for (v in brightnessRows) p.addView(v)
        showRows(s.brightnessSet, brightnessRows)
        p.addView(divider(context))
        p.addView(SettingRow(context, str(R.string.goggles), str(R.string.goggles_detail),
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
        eyeRow(sliderRow(R.string.size, { str(R.string.goggles_size_detail, percent(s.gogglesScale)) }, Settings.SCALE_MIN,
            Settings.SCALE_MAX, s.gogglesScale, 1f) { s.gogglesScale = it })
        eyeRow(sliderRow(R.string.eye_spacing, { str(R.string.eye_spacing_detail) }, -1f, 1f, s.eyeSpacing, 0f,
            fromDetent = true) { s.eyeSpacing = it })
        eyeRow(sliderRow(R.string.horizontal_offset, { str(R.string.horizontal_offset_detail) }, -1f, 1f, s.eyeOffsetX, 0f,
            fromDetent = true) { s.eyeOffsetX = it })
        eyeRow(sliderRow(R.string.vertical_offset, { str(R.string.vertical_offset_detail) }, -1f, 1f, s.eyeOffsetY, 0f,
            fromDetent = true) { s.eyeOffsetY = it })
        showEyeRows()
        return p
    }

    private fun percent(scale: Float) = (scale * 100).roundToInt()

    /** The text [id] as it stands; with [args], filled in (which reads its % signs: not for text without any to fill). */
    private fun str(id: Int): String = context.getString(id)
    private fun str(id: Int, vararg args: Any): String = context.getString(id, *args)

    /**
     * With goggles on, their rows show (the last brought into view as they appear) and the screen's own Size row
     * gives way to theirs.
     */
    private fun showEyeRows() {
        showRows(s.goggles, eyeViews)
        showRows(!s.goggles, listOf(sizeDivider, sizeRow))
    }

    // ------------------------------------------------------------------------------------------ picture
    /** Vsync was set from outside the menu (the debug extra): its switch follows [Settings]. */
    fun syncVsync() = picturePage.syncVsync()

    /** The screen's refresh rate for the Picture tab ([PicturePage.showScreenHz]). */
    fun showScreenHz(now: Float, flying: Float) = picturePage.showScreenHz(now, flying)

    // ------------------------------------------------------------------------------------------ signal
    private fun buildSignalPage(): View {
        val p = page()
        p.addView(SettingRow(context, str(R.string.sample_rate), str(R.string.sample_rate_detail),
            Segmented(context, SampleRate.entries.map { str(it.label) }, s.sampleRate.ordinal) { i ->
                s.sampleRate = SampleRate.entries[i]
                offsetRow.setAvailable(s.sampleRate.tunesBeside)
                on.onSignal()
            }.sized(dpi(216f))))
        p.addView(divider(context))
        p.addView(SettingRow(context, str(R.string.diversity), str(R.string.diversity_detail),
            Segmented(context, Diversity.entries.map { str(it.label) }, s.diversity.ordinal) { i ->
                s.diversity = Diversity.entries[i]
                on.onSignal()
            }.sized(dpi(184f))))
        p.addView(divider(context))
        // at 20 MS/s the stream is too narrow to sit beside the channel, and the radio stays centred whatever this says
        offsetRow = SettingRow(context, str(R.string.offset_tune), str(R.string.offset_tune_detail),
            Toggle(context, s.offsetTune) { v -> s.offsetTune = v; on.onSignal() })
        offsetRow.setAvailable(s.sampleRate.tunesBeside)
        p.addView(offsetRow)
        p.addView(divider(context))
        // where the radio is not beside the channel (20 MS/s, the switch above off): the same stripes, undone in the
        // samples. It costs processing, which a slower phone may rather keep.
        p.addView(SettingRow(context, str(R.string.blind_spot_repair), str(R.string.blind_spot_repair_detail),
            Toggle(context, s.blindSpotRepair) { v -> s.blindSpotRepair = v; on.onSignal() }))
        p.addView(divider(context))
        gainPicker = Segmented(context, listOf(str(R.string.choice_auto), str(R.string.gain_manual)), if (s.gainAuto) 0 else 1) { i ->
            s.gainAuto = i == 0
            showGainRow()
            on.onSignal()
        }.sized(dpi(170f))
        p.addView(SettingRow(context, str(R.string.gain), str(R.string.gain_detail),
            gainPicker))
        gainDivider = divider(context)
        p.addView(gainDivider)
        gainRow = SettingRow(context, str(R.string.manual_gain), gainWords(),
            Slider(context, 0f, Settings.GAIN_MAX, s.gainDb, 30f) { v, done ->
                s.gainDb = v.roundToInt().toFloat()
                gainRow.detailView.text = gainWords()
                // a new gain interrupts the picture: told once, when the finger lifts, and only for a new value
                if (done && s.gainDb != gainApplied) {
                    gainApplied = s.gainDb
                    on.onSignal()
                }
            }.apply { spoken = { str(R.string.db, it.roundToInt()) } }.sized(dpi(216f)))
        p.addView(gainRow)
        showGainRow()
        p.addView(divider(context))
        stats.setLineSpacing(dp(3f), 1f)
        p.addView(stats, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dpi(12f) })
        devOptions = DevOptions(p, s, on)
        return p
    }

    private fun gainWords() = str(R.string.db, s.gainDb.roundToInt())

    /** The gain was set from outside the menu (the debug extra): its controls follow [Settings]. */
    fun syncGain() {
        gainApplied = s.gainDb
        (gainRow.control as Slider).set(s.gainDb)
        gainRow.detailView.text = gainWords()
        gainPicker.select(if (s.gainAuto) 0 else 1, animate = false)
        showGainRow()
    }

    private fun showGainRow() = showRows(!s.gainAuto, listOf(gainDivider, gainRow))

    companion object {
        const val RAIL_DP = 204f
        /** The badge's distance (dp) from the preview's sides and from its top. */
        const val BADGE_SIDE_DP = 11f
        const val BADGE_TOP_DP = 10f
        /** A screen lower than this is short: most phones held sideways are, by a little. */
        const val SHORT_DP = 400f
        const val PEEK_MS = 150L
        const val OPEN_MS = 240L
        const val CLOSE_MS = 200L
        /** How far down (dp) the rail and the card come from as the menu opens, and go as it closes. */
        const val SLIDE_DP = 10f
        /** A tab's height (dp) and its words' (sp), the least it takes when the preview wants the room, and the gap
         * between two. */
        const val TAB_DP = 42f
        const val TAB_SP = 15f
        const val TAB_MIN_DP = 30f
        const val TAB_GAP_DP = 2f
        /** The preview is no lower than this (dp), and sits at least this far below the tabs. */
        const val PREVIEW_MIN_DP = 64f
        const val PREVIEW_GAP_DP = 8f
        /** Along the top, the whole width: one line of the status's words, with a gap under it (dp), in from either end
         * as far as the tabs' and the card's words are. */
        const val STATUS_ROW_DP = 24f
        const val STATUS_PAD_DP = 22f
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
        val standardChanged = new.record.std != state.record.std
        state = new.copy(found = new.found.filter { it.mhz.isFinite() && it.mhz > 0 })   // nothing to tune otherwise
        if (standardChanged && tab == Tab.DVR) dvrPage.sync()
        statusLine.render(state, isOpen)
        infoLine.render(state, isOpen, s.goggles, s.infoDetail, devOptions.overPicture(state.dev, state.usbCheck))
        if (isOpen) renderBody(state)   // closed, the rest is not on screen: open() catches it up
    }

    /** The rail (the dot and the headline over the preview) and the card's pages. */
    private fun renderBody(st: MenuState) {
        val tone = when (st.tone) {
            Tone.LIVE -> Skin.ACCENT
            Tone.BUSY -> Color.WHITE
            Tone.WARN -> Skin.WARN
            Tone.ERROR -> Skin.ERROR
            Tone.IDLE -> Skin.TEXT_3
        }
        val disc = dot.background as GradientDrawable
        if (disc.color?.defaultColor != tone) disc.setColor(tone)   // (the same one set again is drawn again)
        // a locked picture speaks for itself: over it only the dot
        statusTitle.sayOrGo(st.headline.takeUnless { st.locked })

        scanButton.isEnabled = st.radioReady && !st.scanning
        scanButton.say(str(if (st.scanning) R.string.scan_running else R.string.scan))
        scanText.sayOrGo(when {
            st.scanning -> str(R.string.scan_progress, st.scanStep, st.scanSteps)
            !st.radioReady -> ""
            st.scanFoundNothing -> str(R.string.scan_found_nothing)
            st.found.isEmpty() -> str(R.string.scan_hint)
            else -> ""
        })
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
        stats.say(st.stats)
        devOptions.render(st.dev, st.usbCheck)
        spectrumPage.render(st)
    }
}
