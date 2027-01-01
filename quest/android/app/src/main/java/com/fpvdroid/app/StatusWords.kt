package com.fpvdroid.app

import android.content.Context

/** Between the figures on a line of the status, the Signal tab or the DVR tab. */
internal const val SEP = " · "

/** What the adapter and the radio are doing, put into the app's words (strings.xml): the lines made of several. */
internal class StatusWords(private val ctx: Context) {
    private fun str(id: Int): String = ctx.getString(id)

    /** The USB check includes the last link failure in its report. */
    data class LinkWords(val headline: String, val detail: String)

    fun link(link: UsbLink): LinkWords = when (link.state) {
        UsbLink.State.NO_ADAPTER -> LinkWords(str(R.string.status_no_adapter), str(R.string.status_no_adapter_detail))
        UsbLink.State.PERMISSION -> LinkWords(str(R.string.status_permission), str(R.string.status_permission_detail))
        UsbLink.State.DENIED -> LinkWords(str(R.string.status_denied), str(R.string.status_denied_detail))
        UsbLink.State.SWITCHING -> LinkWords(str(R.string.status_switching), str(R.string.status_switching_detail))
        UsbLink.State.OPENING ->
            LinkWords(str(R.string.status_opening), link.message.ifEmpty { str(R.string.status_opening_detail) })
        UsbLink.State.REOPENING ->
            LinkWords(str(R.string.status_reopening), link.message.ifEmpty { str(R.string.status_reopening_detail) })
        UsbLink.State.WAITING -> LinkWords(str(R.string.status_waiting), link.message)
        UsbLink.State.FAILED -> LinkWords(str(R.string.status_failed), link.message)
        UsbLink.State.RUNNING -> LinkWords("", "")
    }

    /** The figures at the foot of the Signal tab: the radio's line, [delay]'s where there is a picture, the antennas'. */
    fun figures(st: RadioStatus, delay: PictureDelay?): String {
        val streaming = st.watchMsps > 0
        val usb = listOfNotNull(
            str(if (st.usb3) R.string.stats_usb3 else R.string.stats_usb2),
            if (streaming) ctx.getString(R.string.stats_rate, st.watchMsps) else null,
        ).joinToString(SEP)
        val dropped = st.streamDropped + st.queueDropped + st.decodeDropped
        val radio = listOfNotNull(
            if (st.fallback) usb + " " + str(R.string.stats_fallback) else usb,
            if (streaming && st.gainAuto) ctx.getString(R.string.stats_gain, st.gainDb) else null,
            ctx.getString(R.string.stats_processing, st.load * 100),
            count(R.plurals.stats_dropped, dropped),
            count(R.plurals.stats_restarts, st.restarts),
        ).joinToString(SEP)
        return listOfNotNull(radio, delay?.let { pictureDelay(it) }, st.antennas?.let { antennas(it, st.hdzero) }).joinToString("\n")
    }

    // Only the plural selector takes an Int. Keep the full counter in the text.
    private fun count(id: Int, value: Long) =
        ctx.resources.getQuantityString(id, value.coerceAtMost(Int.MAX_VALUE.toLong()).toInt(), value)

    /** Both antennas and what is made of the two. */
    private fun antennas(a: RadioStatus.Antennas, hdzero: Boolean): String {
        val use = when (a.diversity) {
            // (HDZero combines carrier by carrier, in its decoder: there is no figure for the two together)
            Diversity.COMBINE -> if (hdzero) str(R.string.stats_combined) else ctx.getString(R.string.stats_together, a.snrC)
            Diversity.BEST -> str(if (a.active == 1) R.string.stats_using_b else R.string.stats_using_a)
        }
        return ctx.getString(R.string.stats_antennas, a.snrA, a.snrB) + SEP + use
    }

    private fun pictureDelay(d: PictureDelay): String? {
        if (d.topMs <= 0) return null
        return listOfNotNull(
            ctx.getString(R.string.picture_delay_queued, d.topMs,
                if (d.bottomMs > 0) ctx.getString(R.string.picture_delay_bottom, d.bottomMs)
                else str(R.string.picture_delay_bottom_unavailable)),
            if (d.slowMs > 0) ctx.getString(R.string.picture_delay_slow, d.slowMs) else null,
            if (d.refreshHz > 0) ctx.getString(R.string.picture_delay_display, d.refreshHz) else null,
        ).joinToString(SEP)
    }
}
