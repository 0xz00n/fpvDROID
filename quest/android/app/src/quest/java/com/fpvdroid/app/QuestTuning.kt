package com.fpvdroid.app

import kotlin.math.abs
import kotlin.math.roundToInt

/** A frequency for the menu, to the nearest 0.1 MHz. The radio gets the full measurement. */
internal fun questMHz(mhz: Double): String {
    val tenths = (mhz * 10).roundToInt()
    val whole = tenths / 10
    return if (tenths % 10 == 0) "$whole" else "$whole.${tenths % 10}"
}

/** The USB link and, during a watch, the video frequency and any offset RF centre shown on USB 3. */
internal fun receiverLine(usb2: Boolean, live: RadioStatus?): String {
    val link = if (usb2) "USB 2   /   Limited bandwidth" else "USB 3"
    if (live?.mode != RadioStatus.Mode.WATCH || live.watchHz <= 0) return link
    val video = questMHz(live.watchHz / 1e6)
    val centre = live.centreHz?.let { questMHz(it / 1e6) }
    val offset = if (!usb2 && centre != null && centre != video) "   /   RF center $centre MHz" else ""
    return "$link   /   Video $video MHz$offset"
}

/**
 * The activity's choice of what to watch. [Settings] keeps the channel in whole MHz. A scan can put
 * the transmitter between channels, so keep its measured frequency for this session in [watchHz].
 */
internal class QuestTuning(private val s: Settings) {
    var scanning = false
        private set

    var pilots: List<RadioStatus.Pilot> = emptyList()
        private set
    private val resultNames = mutableMapOf<RadioStatus.Pilot, String>()
    private var namedBand = s.band

    /** Refresh rate reported by the headset in Hz, zero until the first report. A request can go unfulfilled. */
    var displayHz = 0f

    /** What keeps the saved frame pacing setting from taking effect, or null if the renderer can try it. */
    val pacingRequirement: String? get() = when {
        scanning -> "Scanning"
        s.hdzero -> "Analog only"
        !s.vsync -> "Needs Vsync"
        displayHz != 120f -> "Needs 120 Hz"
        else -> null
    }

    fun applyFramePacing(engine: Engine) {
        engine.setFramePacing(s.framePacing && pacingRequirement == null)
    }

    /**
     * With Vsync, prepare a known analog picture in strips and hand it to the screen whole. During a scan
     * either decoder can win and the radio has one strip switch for both.
     */
    val picture get() = s.picture.copy(prepareAnalog = !scanning && !s.hdzero && s.vsync)

    fun toggleFramePacing(engine: Engine) {
        s.framePacing = !s.framePacing
        applyFramePacing(engine)
    }

    // A specific result (including the radio's pick) wins over a stronger nearby transmitter.
    private class Pick(val hz: Double, val channelMhz: Int, val hdzero: Boolean)
    private var picked: Pick? = null

    /** Video frequency in Hz. Prefer the chosen result, then the strongest match, then the saved channel. */
    val watchHz: Double get() {
        val channel = s.channelMhz
        val hd = s.hdzero
        val pick = picked
        if (pick != null && channel == pick.channelMhz && hd == pick.hdzero) return pick.hz
        var seen: RadioStatus.Pilot? = null
        for (i in pilots.indices) {
            val pilot = pilots[i]
            if (pilot.hdz != hd || abs(pilot.mhz - channel) >= Channels.SAME_CHANNEL_MHZ) continue
            // On equal strength keep the first result in scan order.
            val best = seen
            if (best == null || pilot.snrDb.compareTo(best.snrDb) > 0) seen = pilot
        }
        return (seen?.mhz ?: channel.toDouble()) * 1e6
    }

    private fun liveStatus(engine: Engine): RadioStatus? =
        try {
            RadioStatus.parse(engine.status())
        } catch (_: org.json.JSONException) {
            null
        }

    /** Reuse a matching watch unless [force] is set. Call [beforeRetune] just before restarting the decoder. */
    fun tune(engine: Engine, force: Boolean, beforeRetune: () -> Unit) {
        // A selection supersedes the scan even if it finished between UI polls.
        cancelScan()
        engine.setPicture(picture)
        applyFramePacing(engine)
        val hz = watchHz
        val hd = s.hdzero
        if (!force) {
            // Even an identical watch restarts the decoder. Check the current video
            // target, since the last poll can predate a quick channel change.
            val live = liveStatus(engine)
            if (live?.mode == RadioStatus.Mode.WATCH && live.open && live.stopped == null &&
                live.rxState != "lost" && live.hdzero == hd && hz > 0 && abs(live.watchHz - hz) < 1) return
        }
        beforeRetune()
        engine.watch(hz, fresh = true, hdzero = hd)
    }

    /**
     * Apply the signal settings to the running watch. On opening the radio the caller leaves [beforeRetune]
     * unset and starts the first watch or scan itself.
     */
    fun applySignal(engine: Engine, beforeRetune: (() -> Unit)? = null) {
        val rate = s.sampleRate.let { engine.setWatchRate(it.rateSel, it.fallsBack) }
        val gain = engine.setGain(if (s.gainAuto) -1.0 else s.gainDb.toDouble())
        engine.setDiversity(s.diversity.code)
        engine.setBlindSpotRepair(s.blindSpotRepair)
        val offset = engine.setOffsetTuning(s.offsetTune)
        if (beforeRetune == null || !(rate || gain || offset)) return

        // A hotplug or scan can start a watch between UI polls. Read the target after
        // the setters so a scan still in progress will pick them up on its own.
        val live = liveStatus(engine) ?: return
        if (live.mode != RadioStatus.Mode.WATCH || live.watchHz <= 0) return
        beforeRetune()
        engine.watch(live.watchHz, fresh = false, hdzero = live.hdzero)
    }

    fun beginScan(recorder: RecordState): Boolean {
        if (scanning || recorder is RecordState.Recording || recorder is RecordState.Saving) return false
        scanning = true
        pilots = emptyList()
        resultNames.clear()
        picked = null
        return true
    }

    fun cancelScan() {
        scanning = false
    }

    /**
     * Take the results once the radio has left the scan, even on a miss. Until the DSP thread starts the
     * scan the radio can still list the previous pilots.
     */
    fun finishScan(status: RadioStatus): Boolean {
        if (!scanning || (status.mode != RadioStatus.Mode.WATCH && status.mode != RadioStatus.Mode.IDLE)) return false
        scanning = false
        pilots = status.pilots.filter { it.mhz.isFinite() && it.mhz > 0 }
        if (status.mode == RadioStatus.Mode.WATCH) choose(status.watchHz, status.hdzero)
        return true
    }

    /** Match a scan result in MHz. HDZero peaks on the spectrum use a wider tolerance in [QuestOptions.selectSpot]. */
    fun channelAt(mhz: Double, hd: Boolean) =
        if (hd) HdzBand.channelAt(mhz, Channels.SAME_CHANNEL_MHZ)
        else Channels.nearest(mhz, s.band, Channels.SAME_CHANNEL_MHZ)

    // Naming an analog result searches all six bands. Pilots stay fixed
    // until the next scan, but the preferred band breaks frequency ties.
    fun resultName(pilot: RadioStatus.Pilot): String {
        if (namedBand != s.band) {
            namedBand = s.band
            resultNames.clear()
        }
        return resultNames.getOrPut(pilot) { channelAt(pilot.mhz, pilot.hdz)?.name ?: "Video" }
    }

    fun selectResult(index: Int): Boolean {
        val p = pilots.getOrNull(index) ?: return false
        return choose(p.mhz * 1e6, p.hdz)
    }

    private fun choose(hz: Double, hd: Boolean): Boolean {
        if (!hz.isFinite() || hz <= 0) return false
        val mhz = hz / 1e6
        s.choose(channelAt(mhz, hd), mhz, hd)
        picked = Pick(hz, s.channelMhz, hd)
        return true
    }
}
