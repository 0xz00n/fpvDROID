package com.fpvdroid.app

import android.os.Handler
import android.os.SystemClock

/**
 * The screen's count of transitions between live rows and the card ([Engine.pictureGeneration]). Odd counts
 * mean live rows, which can include noise. A different count can reveal a break between polls even if both
 * polls found live rows. The decoder reports signal loss separately.
 */
@JvmInline
value class PictureFeed(private val generation: Long) {
    val live: Boolean get() = generation % 2 == 1L

    companion object {
        /** No channel watched on screen. */
        val NONE = PictureFeed(0)
    }
}

/** The Record button, as [DvrControl.state] has it; [std]: what a clip would be, or is, recorded in. */
sealed interface RecordState {
    val std: VideoStd? get() = null

    /** No clip under way and no locked picture ready to record. */
    data object Off : RecordState
    data class Ready(override val std: VideoStd) : RecordState
    /** [since]: when the clip was started (SystemClock.elapsedRealtime), for how long it has run. */
    data class Recording(override val std: VideoStd, val since: Long) : RecordState
    /** The clip takes no more pictures and is being saved. */
    data class Saving(override val std: VideoStd) : RecordState
}

/** The shape a picture in [std] is shown at, and so its clip's: 16:9 (else 4:3), as View sets it for an analog
 * camera, or as an HDZero VTX last said ([Settings.hdzWide]). */
internal fun Settings.wideFor(std: VideoStd) = if (std.hdzero) hdzWide else wide

/**
 * Recording by hand and with Auto-record, one clip at a time, made by the
 * [Recorder]. The activity tells it at each status poll what the decoder has locked to (an analog standard or an
 * HDZero mode: [VideoStd]) and whether a channel is watched on screen ([update]), and when a channel is tuned
 * ([tuned]). The clip ends by itself when the radio sends the picture elsewhere (another channel, a scan, the radio
 * closed: [Engine]). Auto-record ends a reception when the watch ends, the picture or signal stays away for
 * [OUTAGE_MS], or another format locks. A change of dimensions can also end input between polls. [DvrControl] asks the
 * [Recorder] for the DVR tab's figures, off the UI thread: the encoders ([findEncoders]) and the clips
 * ([keepAndCountClips]).
 */
internal class DvrControl(
    private val engine: Engine,
    private val recorder: Recorder,
    private val settings: Settings,
    ui: Handler,
    /** What to tell the pilot when a clip has been saved or has failed. */
    private val finished: (String) -> Unit,
    /** No clip could be started: what to say (null: the failure did not say why). */
    private val refused: (String?) -> Unit,
    private val encodersFound: (Map<DvrFormat, List<DvrEncoder>>) -> Unit,
    /** The clips in the folder and the bytes free there, if known. */
    private val clipsCounted: (clips: DvrClips?, free: Long?) -> Unit,
    /** The oldest clips deleted to keep the rest within [Settings.dvrKeepGb]. */
    private val oldestDeleted: (gone: DvrClips, keepGb: Int) -> Unit,
) {
    private class Making(val clip: Clip, val std: VideoStd, val since: Long = SystemClock.elapsedRealtime()) {
        var manualStop = false
    }
    /** What [keepAndCountClips] found: the clips left, the bytes free, and the oldest deleted. */
    private class Counted(val clips: DvrClips?, val free: Long?, val gone: DvrClips)

    private var std: VideoStd? = null         // what a clip would be recorded in now (null: Record is not offered)
    private var feed = PictureFeed.NONE       // at the last poll
    private var signalAbsent = false           // sustained signal loss at the last poll
    private var since = 0L                   // start of the outage or current live feed and standard
    private var making: Making? = null
    // The format already recorded or attempted in this reception. A manual stop or a failed start
    // prevents another automatic start until a new reception. A native size change can rearm it too.
    private var recorded: VideoStd? = null
    private val offUi = OffUi(ui)
    private var counting = false
    @Volatile private var recount = false

    val state: RecordState
        get() {
            val m = making ?: return std?.let { RecordState.Ready(it) } ?: RecordState.Off
            return if (m.clip.stopping) RecordState.Saving(m.std) else RecordState.Recording(m.std, m.since)
        }

    /** The Record button. [watching]: a channel is watched on screen. */
    fun toggle(watching: Boolean) {
        val m = making
        if (m != null) {
            m.manualStop = true
            m.clip.stop()
        } else if (watching) {
            val s = std ?: return
            if (PictureFeed(engine.pictureGeneration()) == feed) start(s)
        }
    }

    /** Live video can return before lock. Count sustained RF loss even while the renderer still shows live static. */
    fun update(video: RadioStatus.Video?, watching: Boolean) {
        val feed = if (watching) PictureFeed(engine.pictureGeneration()) else PictureFeed.NONE
        val absent = watching && video?.signalAbsent == true
        val away = !feed.live || absent
        val wasAway = !this.feed.live || signalAbsent
        val eligible = video?.takeIf { !away && it.locked }?.videoStd
        val now = SystemClock.elapsedRealtime()
        // Preserve generation changes between polls, except when switching between live static and the No Signal card.
        val changedFeed = feed != this.feed && !absent && !signalAbsent
        if (away != wasAway || changedFeed || eligible != std) since = now
        signalAbsent = absent
        this.feed = feed
        std = eligible
        if (!settings.autoRecord) {
            // start() already marked this reception. A previous clip still saving must not undo tuned(true).
            if (making == null) recorded = null
            return
        }
        if (recorded == null) {
            if (making == null && eligible != null && now - since >= LOCK_MS) start(eligible)
        } else if (!watching || eligible != null && eligible != recorded || away && now - since >= OUTAGE_MS) {
            recorded = null
            making?.clip?.stop()
        }
    }

    /** A tune: a new channel is a new reception, also when its picture replaces the old between two draws of the
     * screen; after any tune, Record waits for the next poll to say what is there. (The radio ends a clip of the old
     * channel.) */
    fun tuned(newFeed: Boolean) {
        if (newFeed) recorded = null
        std = null
    }

    /** The hardware encoders, asked of the headset once. */
    fun findEncoders() = offUi.run("DVR formats", recorder::formats, { emptyMap() }, encodersFound)

    /** The clips kept within the space set for them ([Settings.dvrKeepGb]: the oldest beyond it deleted), then
     * counted: when the app comes back (the file app may have deleted some), when the DVR tab opens, when a clip has
     * been saved, when that space changes. */
    fun keepAndCountClips() {
        if (offUi.closed) return
        // OffUi starts a thread per call. Never let two retention passes delete
        // from competing snapshots or post counts in reverse order.
        if (counting) {
            recount = true
            return
        }
        counting = true
        recount = false
        val keepGb = settings.dvrKeepGb
        val keepBytes = settings.dvrKeepBytes
        offUi.run("DVR clips", {
            val saved = recorder.clips()
            val gone = mutableSetOf<SavedClip>()
            var uncertain = false
            for (clip in oldestBeyond(saved, keepBytes)) {
                if (recount) break
                try {
                    if (recorder.delete(clip)) gone += clip else uncertain = true
                } catch (_: Exception) {
                    // The provider may have committed the deletion before losing the reply.
                    uncertain = true
                    break
                }
            }
            val remaining = if (!uncertain) saved - gone else try { recorder.clips() } catch (_: Exception) { null }
            val free = try { recorder.free() } catch (_: Exception) { null }
            Counted(remaining?.let { DvrClips.of(it) }, free, DvrClips.of(gone))
        }, { null }) { counted ->
            counting = false
            if (counted != null && counted.gone.count > 0) oldestDeleted(counted.gone, keepGb)
            if (recount) keepAndCountClips()
            else clipsCounted(counted?.clips, counted?.free)
        }
    }

    /** The activity has gone: nothing more is said of what comes back. */
    fun close() {
        recount = true // A pending query must no longer start deletions.
        offUi.close()
    }

    private fun start(s: VideoStd) {
        recorded = s
        try {
            making = Making(recorder.start(s, settings.wideFor(s), settings.dvrOsd, settings.dvrMic,
                settings.recordingBitrate) { result ->
                // A short format switch can end native input and disappear between status polls.
                // If no poll already rearmed the recorder, require fresh lock after saving.
                val ended = making
                if (recorded != null && ended != null && !ended.manualStop && ended.clip.formatChanged) {
                    recorded = null
                    since = SystemClock.elapsedRealtime()
                }
                // Auto-record can be enabled again before the next status poll.
                if (!settings.autoRecord) recorded = null
                making = null
                if (!offUi.closed) {
                    finished(result)
                    keepAndCountClips()
                }
            }, s)
        } catch (e: Exception) {
            refused(e.message)
        }
    }

    private companion object {
        /** How long a picture must have been locked for Auto-record to start a clip. */
        const val LOCK_MS = 1000L
        /** How long Auto-record waits for the picture or signal to return, in milliseconds. */
        const val OUTAGE_MS = 10_000L
    }
}
