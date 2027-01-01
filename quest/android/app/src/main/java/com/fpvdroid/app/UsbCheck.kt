package com.fpvdroid.app

import android.content.Context
import android.os.Handler
import android.os.PowerManager
import android.os.SystemClock
import java.io.ByteArrayOutputStream
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.FutureTask

/** The battery and thermal readings from the shared [PhoneState] sampler during a USB check. */
data class PhoneReading(val batteryPct: Int?, val batteryC: Double?, val thermal: Int = PowerManager.THERMAL_STATUS_NONE)

/** The USB check, as [UsbCheck.state] has it. */
sealed interface UsbCheckState {
    data object Idle : UsbCheckState
    /** [doneS] seconds of [RateRun.SECONDS] in at [msps] MS/s. */
    data class Measuring(val msps: Int, val doneS: Int) : UsbCheckState
    /** The adapter is away in the middle of it. */
    data class Waiting(val msps: Int) : UsbCheckState
    data object Saving : UsbCheckState
    /** Over, and the report [name] in [DevFolder.PATH]: what it says, in [words]. */
    data class Saved(val words: String, val name: String) : UsbCheckState
    /** Over without a report: why, in words. */
    data class Failed(val why: String, val verdict: String? = null) : UsbCheckState
}

/**
 * The USB check in Developer options runs the radio's stream test at 40 and then 20 MS/s ([RateRun]).
 * [UsbVerdict] explains how well the headset kept up. [UsbReport] records the measurements and events,
 * and in [DevFolder.PATH] the app saves the report with its diagnostics.
 *
 * The check continues when [UsbLink] opens the adapter again after a loss. It counts the interruption
 * and limits the wait. A rate ends [RateRun.SECONDS] after its first block, or
 * [RateRun.NO_DATA_MS] after it was begun if none came (a little later where one may be near), and all of it is over once
 * the adapter is away and the link has given up on it for [GONE_MS]. With the link given up before it began, or the adapter
 * on a USB 2 link, which has room for neither rate, the report says that at once.
 *
 * The activity reports link changes and status on the UI thread. A worker saves the report.
 */
internal class UsbCheck(private val context: Context, private val engine: Engine, private val settings: Settings,
                        private val phone: PhoneState, private val link: () -> UsbLink, ui: Handler, private val logFile: File,
                        /** The radio is the app's again. */
                        private val over: () -> Unit) {
    private val offUi = OffUi(ui)
    private var run: Run? = null   // the one under way

    var state: UsbCheckState = UsbCheckState.Idle
        private set
    /** The radio is this check's, or would be if it were there. */
    val running get() = run != null

    /** What happened, [atMs] into the check. */
    class Event(val atMs: Long, val what: String)

    /** Begin. False: not while one is [running] or being saved. */
    fun start(): Boolean {
        if (offUi.closed || running || state == UsbCheckState.Saving) return false
        Run().also { run = it }.begin()
        return true
    }

    /** Taken back: nothing is saved. */
    fun stop() = end(UsbCheckState.Idle)

    /** The app is no longer on the screen: Android slows it down there, and the figures would be of that. */
    fun left() = end(UsbCheckState.Failed(context.getString(R.string.usb_check_left)))

    private fun end(how: UsbCheckState) {
        if (!running) return
        run = null
        state = how
        over()
    }

    /** The radio is up, at the start or again: on with the rate, for what is left of its time. */
    fun radioUp() { run?.radioUp() }

    /** The link has changed, and there is no radio for now. */
    fun linkChanged() { run?.linkChanged() }

    /** The radio's figures, before anything is made of them: the link may be about to close it over this status. */
    fun note(st: RadioStatus) { run?.note(st) }

    /** At each refresh, with the radio up or not, after [note]. It may end here ([running]). */
    fun poll() { run?.poll() }

    /** The activity has gone. */
    fun close() {
        run = null
        offUi.close()
    }

    private fun now() = SystemClock.elapsedRealtime()

    /** One check, from its start to its report. */
    private inner class Run {
        private val startedAt = now()
        private val events = ArrayList<Event>()
        private val readings = ArrayList<FutureTask<Event>>()
        private val rates = ArrayList<RateCheck>()   // those over
        private lateinit var rate: RateRun           // the one under way
        private var goneAt: Long? = null             // the link gave up
        private var wasUp = false                    // there has been a radio
        private var hot = false                      // Android reported thermal pressure during the check
        private var trouble: Pair<UsbLink.State, String>? = null   // what was last wrong with the link, and in words

        fun begin() {
            beginRate()
            state = rate.state(now())
            if (link().state == UsbLink.State.RUNNING) return radioUp()
            linkChanged()
            if (goneAt != null) finish()   // (nothing to wait for)
        }

        private fun beginRate() {
            val (sel, msps) = RATES[rates.size]
            rate = RateRun(sel, msps, now())
            say("$msps MS/s")
            val t = now() - startedAt
            // A check can finish before the next UI tick, for example on USB 2.
            // Only the report worker waits for the temperature and clock readings.
            val reading = FutureTask { Event(t, "headset: ${phone.text()}") }
            readings += reading
            Thread(reading, "USB check headset").start()
        }

        fun radioUp() {
            if (link().usb2) {
                say("the adapter: on USB 2")
                trouble = UsbLink.State.RUNNING to context.getString(R.string.usb_check_usb2)
                return finish()
            }
            if (wasUp) say("the adapter is open again")
            goneAt = null
            val more = rate.stream(engine, now(), again = wasUp)
            wasUp = true
            if (!more) rateOver()
        }

        fun linkChanged() {
            val l = link()
            rate.lost(unplugged = l.state == UsbLink.State.NO_ADAPTER)
            say(listOf("the adapter: " + l.state.name.lowercase(Locale.US).replace('_', ' '), l.message, l.cause)
                .filter { it.isNotEmpty() }.joinToString("; "))
            if (l.state in TROUBLE) trouble = l.state to StatusWords(context).link(l).let {
                if (l.state == UsbLink.State.DENIED) "${it.headline}. ${it.detail}" else it.detail
            } else if (trouble?.first == UsbLink.State.PERMISSION) trouble = null   // (answered)
            goneAt = if (l.state in GIVEN_UP) now() else null
        }

        fun note(st: RadioStatus) {
            if (st.fallback && rates.isEmpty() && !rate.said) say("(Auto had gone to 20 MS/s before this check)")
            rate.note(st, now())
        }

        fun poll() {
            val t = now()
            // (the first reading may be from long before)
            if ((phone.reading(t)?.thermal ?: 0) > 0 && t - startedAt > PhoneState.READ_EVERY_MS) hot = true
            val gone = goneAt
            val opening = link().state.let { it == UsbLink.State.OPENING || it == UsbLink.State.REOPENING }
            when {
                gone != null -> if (t - gone >= GONE_MS) finish(gone)   // (measured until then: what followed is a wait)
                rate.over(t, opening) -> if (wasUp) rateOver() else finish()
            }
            if (run === this) state = rate.state(t)
        }

        private fun rateOver() {
            if (rates.size == RATES.size - 1) return finish()
            rates += rate.result(now())
            beginRate()
            if (link().state == UsbLink.State.RUNNING) rate.stream(engine, now(), again = false)   // (else radioUp does)
        }

        private fun say(what: String) {
            events += Event(now() - startedAt, what)
        }

        /** Over, the last rate measured [until] then, and its report to be saved. */
        private fun finish(until: Long = now()) {
            rates += rate.result(until)
            run = null
            if (wasUp) save(UsbVerdict(context.resources, rates, hot, settings.diversity == Diversity.COMBINE, linkNow()).words(), rates)
            else save(withoutRadio(), emptyList())
            over()
        }

        /** What is wrong with the link as the check ends, if anything is. */
        private fun linkNow(): String? = when (link().state) {
            UsbLink.State.NO_ADAPTER -> context.getString(R.string.usb_check_gone)
            trouble?.first -> trouble?.second
            else -> null
        }

        /** There was no radio at all: what the link said, or what is plugged in instead of an adapter. */
        private fun withoutRadio(): String {
            val other = if (link().state == UsbLink.State.NO_ADAPTER) UsbReport.others(context).firstOrNull() else null
            return if (other != null) context.getString(R.string.usb_check_unknown, other)
            else trouble?.second ?: context.getString(R.string.usb_check_no_start, (RateRun.NO_DATA_MS / 1000).toInt())
        }

        private fun save(words: String, rates: List<RateCheck>) {
            state = UsbCheckState.Saving
            val name = "fpvdroid-usb-check-${SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())}.txt"
            val soFar = events.toList()
            val t = now() - startedAt
            offUi.run<UsbCheckState>("USB check save", {
                val last = Event(t, "headset: ${phone.text()}")
                val report = UsbReport(words, rates, soFar + readings.map { it.get() } + last)
                DevFolder.get(context).put(name, "text/plain") { out ->
                    out.write(report.headsetText().toByteArray())
                    AppLogs.write(context, settings, logFile, out)
                }
                UsbCheckState.Saved(words, name)
            }, { e ->
                val error = context.getString(R.string.dev_capture_not_saved, e.message ?: e.toString())
                UsbCheckState.Failed(error, words)
            }) { state = it }
        }
    }

    /** Adapt only the shared report's labels. Keep device names, events and the radio's JSON intact. */
    private fun UsbReport.headsetText(): String {
        val report = ByteArrayOutputStream()
        write(context, report)
        val unknown = " (not an adapter fpvDROID knows)"
        return report.toString(Charsets.UTF_8.name()).lineSequence().mapIndexed { index, line ->
            when {
                index == 0 -> line.replaceFirst("fpvDROID USB check, ", "${context.getString(R.string.app_name)} USB check, ")
                line.startsWith("Plugged in: ") && line.endsWith(unknown) ->
                    line.removeSuffix(unknown) + " (unrecognized USB device)"
                line.startsWith("Please say in your report ") && line.endsWith("another phone.") ->
                    line.removeSuffix("another phone.") + "another device."
                else -> line
            }
        }.joinToString("\n")
    }

    companion object {
        /** The rates, in order: the radio's number for each, and its MS/s. */
        val RATES = listOf(1 to 40, 2 to 20)
        /** The link has given up on the adapter for so long: so does the check. */
        const val GONE_MS = 10_000L
        /** The link's states that nothing but the user ends, or Android giving the adapter back. */
        private val GIVEN_UP = setOf(UsbLink.State.NO_ADAPTER, UsbLink.State.DENIED, UsbLink.State.FAILED)
        /** Link states whose messages can explain a failed check. */
        private val TROUBLE = GIVEN_UP + setOf(UsbLink.State.PERMISSION, UsbLink.State.WAITING)
    }
}
