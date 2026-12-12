package com.fpvdroid.app

import android.content.Context
import android.os.SystemClock

/**
 * When the DVR records: the Record button, Auto-record and Auto-stop (README's Recording), a clip at a time. The
 * activity tells it, at each status poll, the analog standard the decoder has locked to and whether an analog channel
 * is being watched on screen ([update]); it stops the clip before the picture goes elsewhere ([stop], [tuned]).
 * Clips are made by [Engine.startDvr]. The renderer's picture generation (odd: a picture, even: the colour bars) tells
 * it the picture was lost, also when it came back between two polls.
 */
internal class DvrControl(
    private val context: Context,
    private val engine: Engine,
    private val settings: Settings,
    /** A clip has been saved, or has failed while it was made: what to say (already in the log). */
    private val finished: (String) -> Unit,
    /** No clip could be started: what to say. */
    private val refused: (String) -> Unit,
) {
    /** The analog standard a clip would be recorded in now ("PAL", "NTSC"), or "" (none: Record is not offered). */
    var std = ""
        private set
    /** A clip is being saved; [recording] stays true until it is. */
    var saving = false
        private set
    val recording: Boolean get() = finish != null

    private var finish: (() -> Unit)? = null
    private var generation = 0L        // the picture generation at the last poll
    private var clipGeneration = 0L    // ... when the clip started
    private var lockSince = 0L
    // One automatic attempt per uninterrupted feed, including encoder failures and clips stopped by hand.
    // A channel switch explicitly re-arms it even when the new picture replaces the old between screen draws.
    private var attemptedGeneration = -1L
    private var attemptedStandard = ""

    /** The Record button. [watching]: an analog channel is watched on screen. */
    fun toggle(watching: Boolean) {
        if (finish != null) {
            // The operator may have kept one clip running across several outages with Auto-stop off.
            // Suppress a restart on the feed they actually stopped, even if the clip began on an earlier one.
            attemptedGeneration = engine.pictureGeneration()
            if (std.isNotEmpty()) attemptedStandard = std
            stop()
        } else if (watching && std.isNotEmpty()) {
            if (engine.pictureGeneration() == generation) start()
        }
    }

    /** Called by the status poll. Decoder lock identifies a recordable standard ([standard]). The renderer
     * identifies a loss of picture, including a fade followed by reacquisition between successive polls. */
    fun update(standard: String, watching: Boolean) {
        val generation = if (watching) engine.pictureGeneration() else 0L
        val eligible = if (generation % 2 == 1L) standard else ""
        val now = SystemClock.elapsedRealtime()
        if (generation != this.generation || eligible != std || !settings.autoRecord) lockSince = 0L
        this.generation = generation
        std = eligible
        if (watching && finish != null && settings.autoStop && generation != clipGeneration) stop()
        if (!settings.autoRecord || eligible.isEmpty()) return
        if (lockSince == 0L) lockSince = now
        if (finish == null && (attemptedGeneration != generation || attemptedStandard != eligible) &&
            now - lockSince >= 1000L) start()
    }

    /** Stop accepting strips before a mode change. The button shows Saving until MP4 finalization finishes. */
    fun stop() {
        val finish = finish ?: return
        if (saving) return
        saving = true
        finish()
    }

    /** A tune: a new channel (or an HDZero one) ends the clip and lets Auto-record start one on the new feed; after
     * any tune, Record waits for the next poll to say what is there. */
    fun tuned(newFeed: Boolean) {
        if (newFeed) {
            stop()
            attemptedGeneration = -1L
            lockSince = 0L
        }
        std = ""
    }

    private fun start() {
        attemptedGeneration = generation
        attemptedStandard = std
        clipGeneration = generation
        try {
            finish = engine.startDvr(context, std == "PAL", settings.wide, settings.recordingBitrate) { result ->
                finish = null
                saving = false
                engine.log(result)
                finished(result)
            }
        } catch (e: Exception) {
            refused(e.message ?: "Cannot start DVR")
        }
    }
}
