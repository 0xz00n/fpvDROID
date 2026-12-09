package com.fpvdroid.app

import android.view.View
import android.widget.LinearLayout

/**
 * The band pickers at the right end of the row at the top of the Channel and the Spectrum tabs: an analog band's
 * letters (R F A B E L) and HDZero's two bands, as its goggles name them (the one [Settings.band] is in: [HdzBand]),
 * one shown at a time. Both tabs build theirs here, added to their row [head], so that they are as large and sit in
 * the same place on either. [pick]: the band to be in, when one is picked (the tab keeps it in [Settings]).
 */
internal class BandPickers(head: LinearLayout, private val s: Settings, pick: (Char) -> Unit) {
    private val analog = Segmented(head.context, Channels.bands.map { it.first.toString() }, Channels.indexOf(s.band)) { i ->
        pick(Channels.bands[i].first)
    }.apply { label = "Band" }
    private val hdz = Segmented(head.context, HdzBand.entries.map { it.title }, HdzBand.of(s.band).ordinal) { i ->
        pick(HdzBand.entries[i].pickedOn(s.band))
    }.apply { label = "HDZero band" }

    init {
        head.addView(analog, LinearLayout.LayoutParams(head.dpi(228f), head.dpi(ROW_DP)))
        head.addView(hdz, LinearLayout.LayoutParams(head.dpi(196f), head.dpi(ROW_DP)))
    }

    /** They follow [Settings.band]; the one for [system] shows (neither for DJI: it has no bands). */
    fun sync(system: ChannelSystem) {
        analog.select(Channels.indexOf(s.band))
        hdz.select(HdzBand.of(s.band).ordinal)
        analog.visibility = if (system == ChannelSystem.ANALOG) View.VISIBLE else View.GONE
        hdz.visibility = if (system == ChannelSystem.HDZERO) View.VISIBLE else View.GONE
    }

    companion object {
        /** The row's height (dp): every picker in it is as high. */
        const val ROW_DP = 34f
        /** A segment of the system picker at the row's left end (dp): the Spectrum tab's three, the Channel tab's two. */
        private const val SYSTEM_SEGMENT_DP = 72f

        /** Where the tab's system picker goes, at the left end of [head]: [segments] of it, each as wide on either tab. */
        fun systemParams(head: View, segments: Int) =
            LinearLayout.LayoutParams(head.dpi(SYSTEM_SEGMENT_DP * segments), head.dpi(ROW_DP))
    }
}
