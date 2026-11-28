package com.fpvdroid.app

/**
 * Is the phone keeping up with the watch: what brings up [MainActivity.OVERLOAD_ADVICE], from one status poll to the
 * next.
 *
 * The phone's own processing says no at once, and for [HOLD_MS] after: a block lost in the queue behind the USB link
 * or before the decoder, or a processing thread over [FULL_LOAD] of its time. Blocks the adapter's stream gave up on
 * say no while the radio counts [LATE_BLOCKS] of them lost lately with a processing thread busy
 * ([RadioStatus.lateBusy]: the radio sees every block and every load). Ones lost with the processing idle are the
 * adapter's link stalling by itself, which nothing the advice names would help: they are only counted on the Signal
 * tab.
 *
 * Each change of the answer goes to [log], with the figures it went by.
 */
class KeepingUp(private val log: (String) -> Unit) {
    private var queuedSeen = 0L   // the queues' count of lost blocks at the last poll
    private var heldUntil = 0L
    private var behind = false    // the answer at the last poll

    /** The radio was opened anew: its queues count from 0 again. */
    fun radioUp() {
        queuedSeen = 0
    }

    /** Whether the phone is falling behind, after the radio said [st]. [now]: ms of the uptime clock. */
    fun update(st: RadioStatus, watching: Boolean, now: Long): Boolean {
        val queued = st.queueDropped + st.decodeDropped
        if (watching && (queued > queuedSeen || st.load > FULL_LOAD)) heldUntil = now + HOLD_MS
        queuedSeen = queued
        val b = watching && (now < heldUntil || st.lateBusy >= LATE_BLOCKS)
        if (b != behind) {
            behind = b
            log("app: can't keep up: advice %s (busier thread %.0f%%, lost in the app's queues %d, by the adapter's stream while busy lately %d)"
                .format(if (b) "up" else "down", st.load * 100, queued, st.lateBusy))
        }
        return b
    }

    companion object {
        const val LATE_BLOCKS = 3
        const val FULL_LOAD = 0.95
        const val HOLD_MS = 5000L
    }
}
