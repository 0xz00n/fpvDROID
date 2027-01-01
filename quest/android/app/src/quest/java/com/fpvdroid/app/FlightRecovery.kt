package com.fpvdroid.app

import com.fpvdroid.app.UsbLink.State

/**
 * How long [QuestActivity] keeps the picture full screen while the adapter comes back. The radio can
 * reopen at once. Only the return to the menu waits.
 */
internal class FlightRecovery {
    /** Start of this interruption in ms since boot, including sleep. */
    private var start: Long? = null
    private var deadline = 0L

    fun clear() {
        start = null
    }

    fun expired(now: Long) = start != null && now >= deadline

    /** Whether the menu can stay closed during an interruption at [now] (ms since boot). */
    fun keepFullscreen(state: State, wasWatching: Boolean, now: Long): Boolean {
        val limit = when (state) {
            State.NO_ADAPTER -> 4000L
            State.SWITCHING, State.OPENING, State.REOPENING -> 10000L
            else -> return false // Show the controls for permission, retries and errors.
        }
        if (start == null && !wasWatching && state != State.REOPENING) return false
        val began = start ?: now
        start = began
        // The link state sets the allowance. A new USB address never restarts the clock.
        deadline = began + limit
        return !expired(now)
    }
}
