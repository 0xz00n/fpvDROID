package com.fpvdroid.app

import android.os.Handler
import android.os.SystemClock

/**
 * The picture on screen as the DVR reads it ([Engine.pictureGeneration]): whether there is one ([live]; else the
 * colour bars), and which stretch of picture or of bars this is. Two looks that find the same feed have seen one
 * unbroken stretch between them, even when the picture went and came back in between.
 */
@JvmInline
value class PictureFeed(private val generation: Long) {
    val live: Boolean get() = generation % 2 == 1L

    companion object {
        /** No analog channel watched on screen. */
        val NONE = PictureFeed(0)
    }
}

/** The Record button, as [DvrControl.state] has it; [std]: what a clip would be, or is, recorded in. */
sealed interface RecordState {
    val std: AnalogStd? get() = null

    /** Nothing to record: no button. */
    data object Off : RecordState
    data class Ready(override val std: AnalogStd) : RecordState
    data class Recording(override val std: AnalogStd) : RecordState
    /** The clip takes no more pictures and is being saved. */
    data class Saving(override val std: AnalogStd) : RecordState
}

/**
 * When the DVR records: the Record button and Auto-record (README's Recording), a clip at a time, made by the
 * [Recorder]. The activity tells it at each status poll the analog standard the decoder has locked to and whether an
 * analog channel is watched on screen ([update]), and when a channel is tuned ([tuned]). The clip ends by itself when
 * the radio sends the picture elsewhere (another channel, a scan, the radio closed: [Engine]); Auto-record also ends
 * it when the picture is lost, by the [PictureFeed], also when it came back between two polls. It also asks the
 * [Recorder] for the DVR tab's figures, off the UI thread: the encoders ([findEncoders]) and the clips ([countClips]).
 */
internal class DvrControl(
    private val engine: Engine,
    private val recorder: Recorder,
    private val settings: Settings,
    private val ui: Handler,
    /** A clip has been saved, or has failed while it was made: what to say (already in the log). */
    private val finished: (String) -> Unit,
    /** No clip could be started: what to say. */
    private val refused: (String) -> Unit,
    private val encodersFound: (Map<DvrFormat, List<DvrEncoder>>) -> Unit,
    private val clipsCounted: (DvrClips) -> Unit,
) {
    private class Making(val clip: Clip, val std: AnalogStd, val feed: PictureFeed)

    private var std: AnalogStd? = null        // what a clip would be recorded in now (null: Record is not offered)
    private var making: Making? = null
    private var feed = PictureFeed.NONE       // at the last poll
    private var lockSince = 0L
    // One automatic attempt per feed and standard, including encoder failures and clips stopped by hand. A channel
    // switch re-arms it ([tuned]) even when the new picture replaces the old between screen draws.
    private var attempted: Pair<PictureFeed, AnalogStd>? = null
    private var closed = false

    val state: RecordState
        get() {
            val m = making ?: return std?.let { RecordState.Ready(it) } ?: RecordState.Off
            return if (m.clip.stopping) RecordState.Saving(m.std) else RecordState.Recording(m.std)
        }

    /** The Record button. [watching]: an analog channel is watched on screen. */
    fun toggle(watching: Boolean) {
        val m = making
        if (m != null) {
            // The operator may have kept one clip running across several outages with Auto-record off.
            // Suppress a restart on the feed they actually stopped, even if the clip began on an earlier one.
            attempted = PictureFeed(engine.pictureGeneration()) to (std ?: m.std)
            m.clip.stop()
        } else if (watching) {
            val s = std ?: return
            if (PictureFeed(engine.pictureGeneration()) == feed) start(s)
        }
    }

    /** At each status poll: [locked], the analog standard of a watched picture the decoder has locked to. */
    fun update(locked: AnalogStd?, watching: Boolean) {
        val feed = if (watching) PictureFeed(engine.pictureGeneration()) else PictureFeed.NONE
        val eligible = locked.takeIf { feed.live }
        val now = SystemClock.elapsedRealtime()
        if (feed != this.feed || eligible != std || !settings.autoRecord) lockSince = 0L
        this.feed = feed
        std = eligible
        val m = making
        if (watching && m != null && settings.autoRecord && m.feed != feed) m.clip.stop()
        if (!settings.autoRecord || eligible == null) return
        if (lockSince == 0L) lockSince = now
        if (m == null && attempted != (feed to eligible) && now - lockSince >= 1000L) start(eligible)
    }

    /** A tune: after a new channel (or an HDZero one) Auto-record may start a clip on the new feed; after any tune,
     * Record waits for the next poll to say what is there. (The radio has ended a clip of the old one.) */
    fun tuned(newFeed: Boolean) {
        if (newFeed) {
            attempted = null
            lockSince = 0L
        }
        std = null
    }

    /** The hardware encoders, asked of the phone once. */
    fun findEncoders() = offUi("DVR formats", recorder::formats, {
        engine.log("DVR: encoder discovery failed ($it)")
        emptyMap()
    }, encodersFound)

    /** The clips counted again: when the app comes back (the file app may have deleted some), when the DVR tab
     * opens, when a clip has been saved. */
    fun countClips() = offUi("DVR clips", recorder::clips, {
        engine.log("DVR: clips not counted ($it)")
        null
    }) { clips -> clips?.let(clipsCounted) }

    /** The activity has gone: nothing more is said of what comes back. */
    fun close() {
        closed = true
    }

    private fun start(s: AnalogStd) {
        attempted = feed to s
        try {
            making = Making(recorder.start(s, settings.wide, settings.recordingBitrate) { result ->
                making = null
                engine.log(result)
                if (!closed) {
                    finished(result)
                    countClips()
                }
            }, s, feed)
        } catch (e: Exception) {
            refused(e.message ?: "Cannot start DVR")
        }
    }

    private fun <T> offUi(name: String, ask: () -> T, failed: (RuntimeException) -> T, then: (T) -> Unit) {
        Thread({
            val answer = try { ask() } catch (e: RuntimeException) { failed(e) }
            ui.post { if (!closed) then(answer) }
        }, name).start()
    }
}
