package com.fpvdroid.app

import android.os.SystemClock
import android.view.Gravity
import android.view.View
import android.widget.HorizontalScrollView
import android.widget.LinearLayout

/**
 * The menu's Spectrum tab, in [page]: whose channels are marked along the top (an analog band, a DJI model or
 * HDZero's band), the graph ([SpectrumView]) under it, and at the foot Sweep and a chip for each thing on the air and each
 * Wi-Fi network. Like the rest of the menu it changes [Settings] itself and tells the [MenuView.Listener] what it did;
 * it knows nothing of the radio. [syncChannel]: the menu's own, for a change the Channel tab shows too (the band, the
 * channel).
 */
internal class SpectrumPage(
    private val page: LinearLayout,
    private val s: Settings,
    private val on: MenuView.Listener,
    private val syncChannel: () -> Unit,
) {
    private val ctx = page.context
    private val system: Segmented
    private val band: Segmented
    private val dji: Segmented
    private val hdzBand: Segmented
    private val graph = SpectrumView(ctx).apply { onPick = { pick(it) } }
    private val sweepButton = PillButton(ctx, "Sweep").apply { setOnClickListener { on.onSweep(true) } }
    private val sweepText = label(ctx, "", 12.5f, Skin.TEXT_2)
    private val chipRow = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
    private var chipsShown: List<Pair<String, Int>>? = null   // name, bars
    private var wifiShown: List<Signal>? = null
    private var analogOnlyAt = -ANALOG_ONLY_MS                // when a digital channel was last picked (uptimeMillis)
    private var state = MenuState()

    init {
        val head = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        system = Segmented(ctx, ChannelSystem.entries.map { it.label }, s.spectrumSystem.ordinal) { i ->
            replan { s.spectrumSystem = ChannelSystem.entries[i] }
            sync()
        }.apply { label = "Channels" }
        head.addView(system, LinearLayout.LayoutParams(dpi(216f), dpi(34f)))
        head.addView(View(ctx), LinearLayout.LayoutParams(0, 1, 1f))
        // the same band as the Channel tab's: which channels are marked, and (the low band or not) which span is swept
        band = Segmented(ctx, Channels.bands.map { it.first.toString() }, Channels.indexOf(s.band)) { i ->
            replan { s.band = Channels.bands[i].first }
            syncChannel()
        }.apply { label = "Band" }
        head.addView(band, LinearLayout.LayoutParams(dpi(228f), dpi(34f)))
        dji = Segmented(ctx, Plans.djiModels, s.djiModel) { i ->
            replan { s.djiModel = i }
            sync()
        }.apply { label = "DJI" }
        head.addView(dji, LinearLayout.LayoutParams(dpi(186f), dpi(34f)))
        // HDZero's band, as its goggles name it: the one the band is in, as on the Channel tab (HdzBand)
        hdzBand = Segmented(ctx, HdzBand.entries.map { it.title }, HdzBand.of(s.band).ordinal) { i ->
            replan { s.band = HdzBand.entries[i].pickedOn(s.band) }
            syncChannel()
        }.apply { label = "HDZero band" }
        head.addView(hdzBand, LinearLayout.LayoutParams(dpi(196f), dpi(34f)))
        page.addView(head)
        // the graph takes whatever height the card has left (the page fills the card: MenuView.scrolling)
        page.addView(graph, LinearLayout.LayoutParams(-1, 0, 1f).apply { topMargin = dpi(10f) })
        val foot = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        foot.addView(sweepButton, LinearLayout.LayoutParams(-2, dpi(40f)))
        foot.addView(sweepText, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dpi(14f) })
        val chips = HorizontalScrollView(ctx).apply {
            isHorizontalScrollBarEnabled = false
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(chipRow)
        }
        foot.addView(chips, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = dpi(12f) })
        page.addView(foot, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dpi(12f) })
    }

    private fun dpi(v: Float) = page.dpi(v)

    /** The tab follows [Settings]: whose channels it marks, the band, the channel being watched. */
    fun sync() {
        val plan = Plans.of(s)
        system.select(s.spectrumSystem.ordinal)
        band.select(Channels.indexOf(s.band))
        dji.select(s.djiModel)
        hdzBand.select(HdzBand.of(s.band).ordinal)
        band.visibility = if (s.spectrumSystem == ChannelSystem.ANALOG) View.VISIBLE else View.GONE
        dji.visibility = if (s.spectrumSystem == ChannelSystem.DJI) View.VISIBLE else View.GONE
        hdzBand.visibility = if (s.spectrumSystem == ChannelSystem.HDZERO) View.VISIBLE else View.GONE
        graph.plan = plan
        graph.band = s.band
        graph.chosenMhz = if (plan.analog) s.channelMhz.toDouble() else 0.0
        showChips()
    }

    /** Whose channels are marked changes ([change] keeps it in [Settings]); the listener hears if the span moved. */
    private fun replan(change: () -> Unit) {
        val was = Plans.of(s).span
        change()
        if (Plans.of(s).span != was) on.onSpectrumSpan()
    }

    /**
     * Something picked on the tab (a carrier, a channel's name, a chip): tuned as it is named, unless it is digital. HDZero
     * is watched too: a signal the radio judged HDZero (in either band: the radio tells the narrow band's 540p60 from the
     * samples), or one of HDZero's channels on its plan, on that channel.
     */
    private fun pick(spot: Spot) {
        val hdz = spot.kind == SignalKind.HDZERO || spot.kind == SignalKind.HDZERO_NARROW ||
            (spot.kind == null && spot.digital && s.spectrumSystem == ChannelSystem.HDZERO)
        // HDZero's channel the signal is on: its block's middle as a sweep measures it, within HDZ_SNAP_MHZ
        val ch = if (hdz) HdzBand.channelAt(spot.mhz, HDZ_SNAP_MHZ) else null
        when {
            ch != null -> s.choose(ch, ch.mhz.toDouble(), hdz = true)
            spot.digital -> {
                analogOnlyAt = SystemClock.uptimeMillis()
                render(state)
                return
            }
            else -> s.choose(spot.channel, spot.mhz, hdz = false)
        }
        syncChannel()
        on.onTune()
    }

    /**
     * The chips under the graph: what is on the air, left to right as in the graph, each named where it puts it (after
     * the digital system the radio judged it to be, if any: [Spot.name]); then the Wi-Fi networks, each saying whether
     * it is in use. A busy network is on the air too, as a carrier the radio tags as the network's: it has no chip of
     * its own beside the network's, which already says that it is in use.
     */
    private fun showChips() {
        val chips = graph.onAir.filter { it.carrier.kind != SignalKind.WIFI }
            .map { it.spot.name to barsFor(it.carrier.snrDb).coerceAtLeast(1) }
        val wifi = graph.wifi
        if (chips == chipsShown && wifi == wifiShown) return
        chipsShown = chips
        wifiShown = wifi
        chipRow.removeAllViews()
        for ((name, bars) in chips) {
            val chip = FoundChip(ctx, name, bars)
            // what is on the air under that name when the chip is tapped (the chips stay while only the numbers move)
            chip.setOnClickListener { graph.onAir.firstOrNull { it.spot.name == name }?.let { pick(it.spot) } }
            chipRow.addView(chip, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(8f) })
        }
        for (n in wifi) {
            val chip = FoundChip(ctx, n.label, note = if (n.active) "in use" else "idle",
                edge = Skin.alpha(Skin.WIFI, if (n.active) 150 else 80))
            // there is no picture to be had from a network either
            chip.setOnClickListener {
                analogOnlyAt = SystemClock.uptimeMillis()
                render(state)
            }
            chipRow.addView(chip, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dpi(8f) })
        }
    }

    fun render(st: MenuState) {
        state = st
        val sp = st.spectrum
        graph.spectrum = sp
        graph.emptyText = when {
            !st.radioReady -> "The spectrum shows once the radio is running"
            st.sweeping || st.scanning -> "Sweeping…"
            else -> "Press Sweep to look at the band"
        }
        sweepButton.isEnabled = st.radioReady && !st.sweeping && !st.scanning
        sweepButton.text = if (st.sweeping) "Sweeping" else "Sweep"
        val (lo, hi) = graph.plan.span
        val words = when {
            SystemClock.uptimeMillis() - analogOnlyAt < ANALOG_ONLY_MS -> "Only analog and HDZero video can be shown"
            !st.radioReady -> ""
            !sp?.carriers.isNullOrEmpty() || graph.wifi.any { it.active } -> "In use"
            graph.wifi.isNotEmpty() -> "Only idle Wi-Fi"
            st.scanning -> "Waiting for the scan"
            st.sweeping && (sp == null || sp.sweeps == 0) -> "$lo–$hi MHz"
            sp != null && !sp.empty -> "No signals"
            else -> ""
        }
        if (sweepText.text.toString() != words) sweepText.text = words
        sweepText.visibility = if (words.isEmpty()) View.GONE else View.VISIBLE
        showChips()
    }

    companion object {
        /** How long the tab says that a digital channel cannot be watched. */
        const val ANALOG_ONLY_MS = 3000L
        /** An HDZero block's middle, as a sweep measures it, this close to one of its channels is on that channel. */
        const val HDZ_SNAP_MHZ = 6.0
    }
}
