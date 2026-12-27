package com.fpvdroid.app

import android.os.SystemClock
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The menu's Channel tab, in [page]: what the channel is watched as (analog video, HDZero) and the band, a tile for each of
 * the band's channels, marked by how good it is to use ([InTheWay]), what the marks say, and at the foot Scan with what it
 * found. Like the rest of the menu it changes [Settings] itself and tells the [MenuView.Listener] what it did; it knows
 * nothing of the radio. [syncChannel]: the menu's own, for a change the Spectrum tab shows too (the band, the channel).
 */
internal class ChannelPage(
    private val page: LinearLayout,
    private val s: Settings,
    private val on: MenuView.Listener,
    private val syncChannel: () -> Unit,
) {
    private val ctx = page.context
    private val system: Segmented
    private val bands: BandPickers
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
    // under them, what the marks on them say, and of the channel chosen what is in its way
    private val lastSweep = LastSweep()
    private val bestLabel = MarkLabel(ctx, Rating.BEST, "")
    private val takenLabel = MarkLabel(ctx, Rating.TAKEN, str(R.string.channel_taken))
    private val wayText = label(ctx, "", 12.5f, Skin.TEXT_3).apply {
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }
    private val scanButton = PillButton(ctx, str(R.string.scan)).apply { setOnClickListener { on.onScan() } }
    private val scanText = label(ctx, "", 12.5f, Skin.TEXT_2)
    private val foundRow = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
    private var foundShown: List<Found>? = null
    private var state = MenuState()

    init {
        // the system on the left, the band on the right, as on the Spectrum tab (BandPickers)
        val head = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        // what the channel is watched as: analog video, or HDZero (its VTX on some of the same channels: with it, the
        // band picker offers HDZero's two bands, HdzBand, and the tiles their channels)
        val systems = listOf(str(R.string.system_analog), str(R.string.system_hdzero))
        system = Segmented(ctx, systems, if (s.hdzero) 1 else 0) { i ->
            s.hdzero = i == 1
            syncChannel()
            if (s.channelMhz > 0) on.onTune()
        }.apply { label = str(R.string.picker_system) }
        head.addView(system, BandPickers.systemParams(head, systems.size))
        head.addView(bandName, LinearLayout.LayoutParams(0, -2, 1f).apply { marginEnd = dpi(12f) })
        bands = BandPickers(head, s) { band ->
            s.band = band
            syncChannel()
        }
        page.addView(head)
        for (r in 0 until tiles.size / TILES_PER_ROW) {
            val line = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL }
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
            page.addView(line, LinearLayout.LayoutParams(-1, dpi(60f)).apply { topMargin = dpi(if (r == 0) TILES_TOP_DP else TILE_GAP_DP) })
        }
        val marks = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        marks.addView(bestLabel, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(16f) })
        marks.addView(takenLabel, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(16f) })
        marks.addView(wayText, LinearLayout.LayoutParams(0, -2, 1f))
        page.addView(marks, LinearLayout.LayoutParams(-1, dpi(MARKS_ROW_DP)).apply { topMargin = dpi(MARKS_TOP_DP) })
        val scan = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        scan.addView(scanButton, LinearLayout.LayoutParams(-2, dpi(SCAN_ROW_DP)))
        scan.addView(scanText, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dpi(14f) })
        val chips = HorizontalScrollView(ctx).apply {
            isHorizontalScrollBarEnabled = false
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(foundRow)
        }
        scan.addView(chips, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = dpi(12f) })
        page.addView(scan, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dpi(SCAN_TOP_DP) })
    }

    private fun dpi(v: Float) = page.dpi(v)
    private fun str(id: Int): String = ctx.getString(id)
    private fun str(id: Int, vararg args: Any): String = ctx.getString(id, *args)

    /**
     * The tiles share the height of a card [cardHeight] px high, up to [tileMax] px each: in two rows, or three for
     * HDZero's Raceband (lower, down to [TILE_MIN_DP], so that the scan row still fits). Set in the layout parameters as
     * they stand: the menu calls this as it is measured (MenuView.onMeasure).
     */
    fun fit(cardHeight: Int, tileMax: Int) {
        val rows = tileRows.count { it.visibility == View.VISIBLE }
        val height = ((cardHeight - dpi(REST_DP) - (rows - 1) * dpi(TILE_GAP_DP)) / rows)
            .coerceIn(dpi(if (rows > 2) TILE_MIN_DP else 56f), tileMax)
        for (r in tileRows) r.layoutParams.height = height
    }

    /** The channels the tiles are for: with HDZero its band's, else the analog band's. */
    private fun channels() = if (s.hdzero) HdzBand.of(s.band).channels else Channels.of(s.band)

    /** The tab follows [Settings]: the system, the band and its channels, the channel being watched. */
    fun sync() {
        system.select(if (s.hdzero) 1 else 0)
        bands.sync(if (s.hdzero) ChannelSystem.HDZERO else ChannelSystem.ANALOG)
        bandName.text = if (s.hdzero) "" else Channels.bands[Channels.indexOf(s.band)].second
        val list = channels()
        for ((i, tile) in tiles.withIndex()) {
            val ch = list.getOrNull(i)
            tile.channel = ch
            tile.chosen = ch?.mhz == s.channelMhz
            tile.bars = ch?.let { barsOn(it) } ?: 0
        }
        // a row with no channel goes, and the rows left share the height (fit)
        for ((r, row) in tileRows.withIndex()) row.visibility = if (r * TILES_PER_ROW < list.size) View.VISIBLE else View.GONE
        showMarks()
    }

    /** The tiles' marks, and the words under them: by the adapter's own habits and what the last sweep found ([InTheWay]). */
    private fun showMarks() {
        val heard = lastSweep.over(channels(), SystemClock.elapsedRealtime())
        var words = if (heard == null) str(R.string.channel_sweep_hint) else ""
        for (tile in tiles) {
            val ch = tile.channel ?: continue
            val way = InTheWay.on(ch.mhz, s.hdzero, state.tunesBeside, heard.orEmpty())
            tile.rating = InTheWay.rating(way)
            if (tile.chosen && way != null) words = wordsOf(way, ch)
        }
        bestLabel.say(str(if (heard == null) R.string.channel_best_adapter else R.string.channel_best))
        takenLabel.visibility = if (tiles.any { it.channel != null && it.rating == Rating.TAKEN }) View.VISIBLE else View.GONE
        wayText.say(words)
    }

    private fun wordsOf(way: InTheWay, ch: Channel): String = when (way) {
        is InTheWay.OnAir -> str(if (way.signal.active) R.string.channel_on_air else R.string.channel_on_air_idle, ch.name, way.signal.label)
        is InTheWay.ClockLine -> str(if (s.hdzero) R.string.channel_clock_line_hdzero else R.string.channel_clock_line, ch.name, way.mhz)
        InTheWay.BlindSpot -> str(if (s.hdzero) R.string.channel_blind_spot_hdzero else R.string.channel_blind_spot, ch.name)
    }

    private fun barsOn(ch: Channel): Int {
        val f = state.found.filter { abs(it.mhz - ch.mhz) < Channels.SAME_CHANNEL_MHZ }.maxByOrNull { it.snrDb } ?: return 0
        return barsFor(f.snrDb).coerceAtLeast(1)
    }

    fun render(st: MenuState) {
        state = st
        st.spectrum?.let { lastSweep.note(it, SystemClock.elapsedRealtime()) }   // (there only while the Spectrum tab shows)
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
            showFound(st.found)
            for (tile in tiles) tile.bars = tile.channel?.let { barsOn(it) } ?: 0
        }
        showMarks()
    }

    /** A chip for each of [found], the strongest first. */
    private fun showFound(found: List<Found>) {
        foundRow.removeAllViews()
        for (f in found.sortedByDescending { it.snrDb }) {
            // a signal further than that from any channel is shown, saved and tuned by its own frequency; HDZero
            // found is on one of HDZero's own channels (R7, not F8)
            val ch = if (f.hdz) HdzBand.channelAt(f.mhz, Channels.SAME_CHANNEL_MHZ)
                else Channels.nearest(f.mhz, s.band, Channels.SAME_CHANNEL_MHZ)
            val name = ch?.name ?: "${f.mhz.roundToInt()}"
            val chip = FoundChip(ctx, if (f.hdz) "HDZ $name" else name, barsFor(f.snrDb).coerceAtLeast(1))
            chip.setOnClickListener {
                s.choose(ch, f.mhz, f.hdz)
                syncChannel()
                on.onTune()
            }
            foundRow.addView(chip, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(8f) })
        }
    }

    companion object {
        /** The channel tiles: so many to a row, so far apart (dp), and no lower than this (dp) in a third row. */
        private const val TILES_PER_ROW = 4
        private const val TILE_GAP_DP = 8f
        const val TILE_MIN_DP = 42f
        /** From the top down (dp): the gap above the tiles; the gap above what their marks say, and its height; the gap
         * above the scan row, and its height. */
        private const val TILES_TOP_DP = 12f
        private const val MARKS_TOP_DP = 10f
        private const val MARKS_ROW_DP = 18f
        private const val SCAN_TOP_DP = 14f
        private const val SCAN_ROW_DP = 40f
        /** The height (dp) of everything on the page but its rows of tiles and the gaps between them. */
        private const val REST_DP = 2 * MenuView.PAGE_PAD_DP + BandPickers.ROW_DP + TILES_TOP_DP + MARKS_TOP_DP + MARKS_ROW_DP +
            SCAN_TOP_DP + SCAN_ROW_DP
    }
}
