package com.fpvdroid.app

import android.content.Context
import android.os.Handler
import android.os.SystemClock
import com.fpvdroid.app.RecordingProgress.End
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.roundToInt

/** The IQ capture, as [DevTools.state] has it; [name]: its files' name without their endings ("rec-20261217-134602"). */
sealed interface CaptureState {
    data object Idle : CaptureState
    /** Asked for: it begins with the next samples of a watched channel (none come while scanning or sweeping). */
    data class Waiting(val name: String) : CaptureState
    /** [doneS] of [totalS] seconds of the stream taken. */
    data class Capturing(val name: String, val doneS: Double, val totalS: Double) : CaptureState
    /**
     * All of it taken (or cut short), the rest, held in memory where the phone stores it more slowly than it came,
     * being written out: [share] of it so far (0..1; native/radio/recording.h).
     */
    data class WritingOut(val name: String, val share: Double) : CaptureState
    /** All of its samples are in its .zip in [DevFolder.PATH]: the rest of the zip is being written behind them. */
    data class Saving(val name: String) : CaptureState
    /**
     * [name] (its .zip) in [DevFolder.PATH], [bytes] long. [whole] false: cut short (the adapter was closed).
     * [leftOutPercent]: the share of its banks the radio left out, the phone not storing them as fast as they came
     * (native/radio/recording.h); 0: none, 1 at least where any were.
     */
    data class Saved(val name: String, val bytes: Long, val whole: Boolean, val leftOutPercent: Int = 0) : CaptureState
    /** Not captured, or not saved: why, in words. */
    data class Failed(val why: String) : CaptureState
}

/** Save logs, as [DevTools.state] has it. */
sealed interface LogsState {
    data object Idle : LogsState
    data object Saving : LogsState
    data class Saved(val name: String) : LogsState
    data class Failed(val why: String) : LogsState
}

/** What the Signal tab's Developer options say of their work. */
data class DevState(
    val capture: CaptureState = CaptureState.Idle,
    val logs: LogsState = LogsState.Idle,
    /** The series [capture] is of; null: it is on its own. */
    val series: Series? = null,
    /** The rate the next capture's size is reckoned at, MS/s. */
    val msps: Int = 40,
    /** [capture] was over within the last [DevTools.SAID_S]. */
    val justOver: Boolean = false,
) {
    /** Another capture follows [capture]. */
    val more get() = series?.goesOn == true
    /** A capture is asked for, under way or being saved, or another follows: nothing else is begun until it is over. */
    val capturing get() = more || capture.let {
        it is CaptureState.Waiting || it is CaptureState.Capturing || it is CaptureState.WritingOut || it is CaptureState.Saving
    }
}

/**
 * Captures of [seconds], one after another: [nth] is the last asked for, from 1, and while the series [goesOn] another
 * follows it, [DevTools.PAUSE_S] after it is saved.
 */
data class Series(val seconds: Double, val nth: Int = 1, val goesOn: Boolean = true)

/**
 * The radio's IQ recordings as [Engine.recording] says them (native/radio/recording.h, Recording::Progress), each by
 * its prefix (a path without endings; "": none): the request [waiting] for a watch's samples, the one under way
 * ([busy]) [doneS] of [totalS] seconds in, or [writingOut] the rest of it with [written] of it (0..1) written, and the
 * last one to end ([last]) and how ([lastEnd]).
 */
class RecordingProgress(o: JSONObject) {
    enum class End { NONE, WHOLE, CUT, FAILED }

    val waiting: String = o.optString("waiting")
    val busy: String = o.optString("busy")
    val doneS = o.optDouble("done_s", 0.0)
    val totalS = o.optDouble("total_s", 0.0)
    val writingOut = o.optBoolean("writing_out")
    val written = o.optDouble("written", 0.0)
    val last: String = o.optString("last")
    val lastEnd = End.entries.firstOrNull { it.name.equals(o.optString("last_end"), ignoreCase = true) } ?: End.NONE
}

/**
 * The Signal tab's Developer options, the app's side: an IQ capture, and the logs, each saved to [DevFolder.PATH].
 *
 * A capture is the radio's debug recording ([Engine.record]: its samples, NAME.seq and NAME.json): the next
 * seconds of the watched channel's samples, both antennas, as they come off the adapter, packed losslessly as
 * wifi-sdr's pk48 while they come (1.6 to 3.3 times smaller than the 320 MB a second of them at 40 MS/s; zip's own
 * deflate took 20 to 28 s for 5 s of capture and left it a fifth bigger). The radio writes the samples straight into
 * the capture's one file, NAME.zip in [DevFolder.PATH] ([CaptureZip]), which other apps do not see before it is
 * whole, and its .seq and .json into the app's own folder ([dataDir]); it leaves out of the recording what the phone
 * cannot store as fast as it comes (native/radio/recording.h), the live picture going on. The activity has this follow
 * the radio's recording at each refresh ([poll]), whatever the adapter is doing: one is cut short by the adapter
 * closing. Once it has ended, a worker ends the zip ([CaptureFiles.save]): behind the samples the .json (in
 * wifi-sdr's keys for pk48: kp_replay and hdz_replay read it, and wifi-sdr's tools), the .seq and the logs
 * ([AppLogs]). One at a time; or a series of them, one after another until [stopCapture], each asked for [PAUSE_S]
 * after the one before is wholly saved, so that none is taken while the phone is still storing another. A series also
 * ends with a capture that could not be made or saved (no room left, say); one cut short by the adapter closing is
 * saved and the series goes on, the next waiting for the adapter to be back.
 *
 * Saving the logs puts one text file there ([AppLogs]): the app's log, Android's log of the app, and what phone,
 * version and settings they are of.
 */
internal class DevTools(
    private val context: Context,
    private val engine: Engine,
    private val settings: Settings,
    ui: Handler,
    /** The log file the engine writes ([Engine.init]). */
    private val logFile: File,
    /** The rate a capture's size and the room it needs are reckoned at, MS/s: the one a watch is asked to run at (one
     * that has fallen back to 20 takes half as much). */
    private val msps: () -> Int,
) {
    private val shelf get() = DevFolder.get(context)
    private val res get() = context.resources
    private val offUi = OffUi(ui)

    // ------------------------------------------------------------------------------------------ IQ capture
    private var making: CaptureFiles? = null  // the capture under way, until the radio's recording of it ends
    private var captureState: CaptureState = CaptureState.Idle
    private val names = HashSet<String>()  // the captures' so far
    private var overAt = 0L             // when the last capture was over, saved or not (elapsedRealtime)
    private var series: Series? = null  // the series the last capture asked for is of; null: it is on its own

    private var logs: LogsState = LogsState.Idle

    /** What the Developer options say of their work. */
    val state get() = DevState(captureState, logs, series, msps(), justOver = SystemClock.elapsedRealtime() < overAt + SAID_S * 1000)

    /** Capture the next [seconds] of the watched channel, and [again] and again until [stopCapture]. Not while [DevState.capturing]. */
    fun startCapture(seconds: Double, again: Boolean) {
        if (state.capturing) return
        series = if (again) Series(seconds) else null
        capture(seconds)
    }

    private fun capture(seconds: Double) {
        val dir = context.dataDir()   // (on the same storage as the shared folder)
        val need = captureBytes(seconds, msps()) + ROOM_SPARE   // (pk48 is never bigger than the words, but for a few bytes a bank)
        val free = dir.usableSpace
        if (free < need) {
            over(CaptureState.Failed(res.getString(R.string.dev_capture_no_room, sizeWords(res, need), sizeWords(res, free))))
            engine.log("dev: no room for an IQ capture of ${seconds.toInt()} s: ${free / 1_000_000} MB free")
            return
        }
        // its own name: with the phone's clock set back it may have this second's of one before it, which the radio
        // would say has ended (MediaStore gives a second file of a name another)
        val stamp = "rec-${stamp()}"
        val name = generateSequence(1) { it + 1 }.map { if (it == 1) stamp else "$stamp-$it" }.first { it !in names }
        names += name
        captureState = CaptureState.Waiting(name)
        engine.log("dev: IQ capture of ${seconds.toInt()} s -> $name" + (series?.let { ", number ${it.nth} of a series" } ?: ""))
        val m = CaptureFiles(shelf, dir, name)
        making = m
        offUi.run("IQ capture file", { Result.success(m.begin()) }, { Result.failure(it) }) { begun ->
            if (making === m) begun.fold({ samples ->
                m.asked = true
                engine.record(seconds, m.prefix, samples)
            }) { e -> drop(m, notSaved(name, e)) }
        }
    }

    /**
     * No more captures: a series ends with the one under way, which runs to its end and is saved. One still waiting for
     * samples is taken back: if the radio has been asked for it, [poll] says so, or that the radio had begun it already.
     */
    fun stopCapture() {
        series = series?.copy(goesOn = false)
        if (captureState !is CaptureState.Waiting) return
        engine.log("dev: IQ capture taken back")
        making?.let { if (it.asked) engine.record(0.0, "") else drop(it, CaptureState.Idle) }
    }

    /**
     * At each refresh, whatever the adapter is doing: the capture asked for, as the radio says of its recordings, or
     * the next of a series, once it is due.
     */
    fun poll() {
        val m = making ?: return goOn()
        if (!m.asked) return   // (its zip is being begun)
        val rec = try {
            RecordingProgress(JSONObject(engine.recording()))
        } catch (e: JSONException) {
            return
        }
        when (m.prefix) {
            rec.last ->
                if (rec.lastEnd == End.FAILED) drop(m, CaptureState.Failed(res.getString(R.string.dev_capture_not_written)))
                else save(m)
            rec.busy -> captureState =
                if (rec.writingOut) CaptureState.WritingOut(m.name, rec.written)
                else CaptureState.Capturing(m.name, rec.doneS, rec.totalS)
            rec.waiting -> {}
            else -> drop(m, CaptureState.Idle)   // taken back, or another asked for in its place
        }
    }

    /** The next capture of a series that goes on, once the last has been saved for [PAUSE_S]. */
    private fun goOn() {
        val s = series?.takeIf { it.goesOn } ?: return
        if (captureState !is CaptureState.Saved || SystemClock.elapsedRealtime() < overAt + PAUSE_S * 1000) return
        series = s.copy(nth = s.nth + 1)
        capture(s.seconds)
    }

    /** The capture is over, and [how]. One that was not saved ends its series. */
    private fun over(how: CaptureState) {
        captureState = how
        overAt = SystemClock.elapsedRealtime()
        if (how !is CaptureState.Saved) series = series?.copy(goesOn = false)
    }

    /** Nothing of [m] is kept, and that is [how] the capture is over. */
    private fun drop(m: CaptureFiles, how: CaptureState) {
        making = null
        over(how)
        offUi.run("IQ capture dropped", m::drop, { e -> engine.log("dev: ${m.name}.zip not deleted ($e)") }) {}
    }

    /** The radio has written all of [m]: it is saved, off the UI thread. */
    private fun save(m: CaptureFiles) {
        making = null
        captureState = CaptureState.Saving(m.name)
        offUi.run<CaptureState>("IQ capture save", {
            m.save { out -> AppLogs.write(context, settings, logFile, out) }.also {
                engine.log("dev: ${it.name} saved to ${DevFolder.PATH}, ${it.bytes / 1_000_000} MB" +
                    (if (it.whole) "" else ", cut short") + if (it.leftOutPercent > 0) ", ${it.leftOutPercent}% left out" else "")
            }
        }, { e -> notSaved(m.name, e) }) { over(it) }
    }

    private fun notSaved(name: String, e: Throwable): CaptureState {
        engine.log("dev: $name.zip not saved ($e)")
        return CaptureState.Failed(res.getString(R.string.dev_capture_not_saved, e.message ?: e.toString()))
    }

    // ------------------------------------------------------------------------------------------ logs
    /** Save the logs ([AppLogs]) as one text file. */
    fun saveLogs() {
        if (logs == LogsState.Saving) return
        logs = LogsState.Saving
        val name = "fpvdroid-log-${stamp()}.txt"
        engine.log("dev: saving the logs as $name")
        offUi.run<LogsState>("Save logs", {
            shelf.put(name, "text/plain") { out -> AppLogs.write(context, settings, logFile, out) }
            LogsState.Saved(name)
        }, { e ->
            engine.log("dev: logs not saved ($e)")
            LogsState.Failed(e.message ?: e.toString())
        }) { logs = it }
    }

    /** Whether there is anything of this install's in [DevFolder.PATH], asked off the UI thread; [then] on it. */
    fun anySaved(then: (Boolean) -> Unit) = offUi.run("Developer files", { shelf.count() > 0 }, { false }, then)

    /** The activity has gone: nothing more is said of what comes back, and a capture not yet all taken is not kept. */
    fun close() {
        if (captureState is CaptureState.Waiting) stopCapture()
        making?.let { drop(it, CaptureState.Idle) }
        offUi.close()
    }

    companion object {
        /** From one capture of a series being saved to the next being asked for (s). */
        const val PAUSE_S = 2

        /** How long the button over the picture says how a capture ended (s). */
        const val SAID_S = 5

        /** Spare room left on the phone after a capture, besides what [capture] works out it needs. */
        const val ROOM_SPARE = 200_000_000L

        /**
         * A capture's bytes before packing, the most its .pk48 can take: the adapter's 8-byte words (two antennas'
         * I/Q), [msps] million a second.
         */
        fun captureBytes(seconds: Double, msps: Int) = (seconds * msps * 1e6).toLong() * 8

        /**
         * The share of a recording's banks the radio left out, in percent, from its .json ([meta]: recording.h's
         * "left_out", and the banks its "samples" fill): 1 at least where any were.
         */
        fun leftOutPercent(meta: JSONObject): Int {
            val left = meta.optLong("left_out")
            if (left <= 0) return 0
            val bank = meta.optLong("bank_samples").coerceAtLeast(1)
            val kept = (meta.optLong("samples") + bank - 1) / bank
            return (100.0 * left / (kept + left)).roundToInt().coerceAtLeast(1)
        }

        private fun stamp() = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
    }
}
