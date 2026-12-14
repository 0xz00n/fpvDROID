package com.fpvdroid.app

import android.os.SystemClock
import android.view.Surface
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.math.abs

/**
 * The native side, faked: records every call in order, answers [open] / [usb3Switch] / [superspeed] as the test
 * scripts, and keeps a small model of the radio from which [status] builds the same JSON keys as
 * native/radio/radio.cpp (Radio::status_json).
 *
 * Mimics the real radio where the app depends on it: [watch] and [scan] take effect at once (the JNI calls set the
 * mode under the lock before returning) and only while open; [open] resets the bank counter and the dead flag and
 * leaves the mode idle; [close] marks it closed and idle; a scan ends (when the test says [finishScan]) on the
 * preferred channel if it was found, else on the strongest found, else on the preferred one, else idle. A [sweep]
 * goes on until the next mode call; [spectrum] draws [carriers] and lists [wifi].
 *
 * Called from the main thread (status, settings, tuning) and from UsbLink's worker (usb3Switch, open, close): every
 * method is synchronized, except that a held [open] waits outside the lock.
 */
class FakeEngine : Engine, Recorder {
    // ------------------------------------------------------------------------------------- the DVR's side
    // (in one fake with the radio's: the radio's calls that send the picture elsewhere end the clip, as the native
    // side does)
    var clipDone: ((String) -> Unit)? = null
    @Volatile var clipStopped = false
    var screenGeneration = 1L
    override fun pictureGeneration() = screenGeneration
    var clipWide = false
    var clipBitrate = 0
    override fun formats() = DvrFormat.all
        .associateWith { listOf(DvrEncoder("test", 1_000_000..25_000_000, "video/hevc")) }
    var clips = DvrClips(0, 0, 0)
    override fun clips() = clips
    override fun start(std: AnalogStd, wide: Boolean, bitrate: DvrBitrate, done: (String) -> Unit): Clip {
        clipWide = wide
        clipBitrate = DvrEncoders.candidates(formats(), std, wide, bitrate).first().bitrate
        clipStopped = false
        clipDone = done
        return object : Clip {
            override fun stop() = endClip()
            override val stopping get() = clipStopped
        }
    }
    private fun endClip() {
        if (clipDone != null) clipStopped = true
    }
    data class Call(val name: String, val args: List<Any?>) {
        override fun toString() = "$name(${args.joinToString()})"
    }

    data class Pilot(val mhz: Double, val name: String, val snr: Double, val std: String = "NTSC", val hdz: Boolean = false)

    /** A picture's standard as the status says it: its name ("std") and its fields or frames a second ("rate"). */
    data class Std(val name: String, val rate: Double)

    private val log = ArrayList<Call>()

    // ------------------------------------------------------------------------------------- scripting
    /** What successive [open] calls return ("" = success); once used up, [openResult]. */
    val openResults = ArrayDeque<String>()
    @Volatile var openResult = ""
    /** What successive [usb3Switch] calls return; once used up, [switchResult]. */
    val switchResults = ArrayDeque<String>()
    @Volatile var switchResult = "not_needed"
    @Volatile var superspeed = true
    /** Raw strings [status] returns first, one per call (a malformed status). */
    val rawStatus = ArrayDeque<String>()

    /** While set, [open] waits for [release] before doing anything. */
    @Volatile private var gate: CountDownLatch? = null
    @Volatile var insideOpen = 0
        private set

    fun hold() { gate = CountDownLatch(1) }
    fun release() { gate?.countDown(); gate = null }

    // ------------------------------------------------------------------------------------- the radio's model
    var isOpen = false
    var mode = "idle"
    var watchHz = 0.0
    var watchHdz = false   // the watch is HDZero
    /** What an HDZero watch says it is: its VTX's mode. */
    var hdzStd = Std("HDZero 720p60", 59.9991)
    /**
     * HDZero: the mode the VTX says it is in ("1080p24"), where that is one the decoder does not take (its frames are
     * held back: no picture, whatever [locked] says); null: none such.
     */
    var hdzUndecoded: String? = null
    /** HDZero: the shape the VTX says its picture is ("16:9", "4:3"), in the status while a picture comes; null: not said. */
    var hdzAspect: String? = null
    /** HDZero's OSD drawn into the picture, as last set; null: never. */
    var osdShown: Boolean? = null
        private set
    /** HDZero's blocks received badly hidden, as last set; null: never. */
    var hdzHide: Boolean? = null
        private set
    var reqHz = 0.0
    var banks = 0L
    /** The bank counter stops (a stream that has silently stalled). */
    var freezeBanks = false
    var dead = false
    /** The radio stopped because the USB data path wedged ("wedged" in the status, with "dead"). Cleared by [open]. */
    var wedged = false
    /** null: "streaming" while open, else "closed". */
    var rxState: String? = null
    var rxError = ""
    var locked = false
    var videoStd = Std("NTSC", 59.94)
    var dropped = 0L
    /** Lost in the queues after the DSP thread ("decode_dropped"), either system's. */
    var decodeDropped = 0L
    /** Blocks lost on the USB link itself ("stream_dropped" in the status). */
    var streamDropped = 0L
    /** How many of those the radio holds against the watch now running ("late_busy": its last 5 s, lost while busy). */
    var lateBusy = 0L
    var dspLoad = 0.3
    /** The antennas in the status: "diversity" as Radio::status_json names it, and on "best" the one in use (0 A, 1 B). */
    var diversity = "off"
    var activeAntenna = 0
    val pilots = ArrayList<Pilot>()
    /**
     * When each pilot (by frequency) was last seen, on the fake clock, for "age_s": the whole seconds since the radio
     * last saw each. The fake keeps every pilot it has ever seen, where the real radio lists only its last scan's (from
     * when its thread takes a scan up): the harder case for the app, which leaves older ones out by their age itself.
     * A pilot added to [pilots] by hand has age 0 (always fresh). [agePilots] makes them all older at once.
     */
    val seenAt = HashMap<Double, Long>()

    @Synchronized
    fun agePilots(seconds: Long) {
        val now = SystemClock.elapsedRealtime()
        for (p in pilots) seenAt[p.mhz] = (seenAt[p.mhz] ?: now) - seconds * 1000
    }
    /** The stream test's result object ("test" in the status), null until a test has run. */
    var testResult: JSONObject? = null
    private var resumeHz = 0.0
    private var resumeHdz = false
    var statusCalls = 0
        private set

    // ------------------------------------------------------------------------------------- the log
    private fun rec(name: String, vararg args: Any?) = synchronized(this) { log += Call(name, args.toList()) }

    val calls: List<Call> get() = synchronized(this) { log.toList() }
    fun calls(name: String) = calls.filter { it.name == name }
    fun count(name: String) = calls(name).size
    fun last(name: String) = calls(name).lastOrNull()
    /** The calls that matter for the radio's state, without the status and spectrum polls and log lines. */
    fun radioCalls(): List<Call> = calls.filter { it.name !in setOf("status", "log", "spectrum") }
    fun clearCalls() = synchronized(this) { log.clear() }

    /** The scan in progress ends: the radio watches what the real one would choose, or goes idle. */
    @Synchronized
    fun finishScan(found: List<Pilot>) {
        check(mode == "scan") { "finishScan: the fake is not scanning (mode $mode)" }
        for (f in found) {
            pilots.removeAll { abs(it.mhz - f.mhz) < 4 }
            pilots += f
            seenAt[f.mhz] = SystemClock.elapsedRealtime()
        }
        pilots.sortByDescending { it.snr }
        var next = 0.0
        var hdz = resumeHdz
        // as the real one (Pilots::watch_after_scan): the channel asked for, of its system first; else the strongest
        if (resumeHz > 0) (found.firstOrNull { it.hdz == resumeHdz && abs(it.mhz * 1e6 - resumeHz) < 4e6 }
            ?: found.firstOrNull { abs(it.mhz * 1e6 - resumeHz) < 4e6 })?.let { next = it.mhz * 1e6; hdz = it.hdz }
        if (next == 0.0) found.maxByOrNull { it.snr }?.let { next = it.mhz * 1e6; hdz = it.hdz }
        if (next == 0.0 && resumeHz > 0) next = resumeHz
        if (next > 0) {
            watchHz = next
            watchHdz = hdz
            mode = "watch"
        } else {
            mode = "idle"
        }
    }

    /** The stream test in progress has run its time: the radio goes idle and says so in "test", as the real one does. */
    @Synchronized
    fun finishStreamTest(rateMsps: Double) {
        check(mode == "test") { "finishStreamTest: the fake is not testing (mode $mode)" }
        testResult = JSONObject().put("rate_msps", rateMsps).put("seconds", 60.0).put("banks", 1000).put("expected", 1000)
            .put("seq_gaps", 0).put("stream_runs", 1).put("restarts", 0).put("queue_dropped", 0).put("done", true)
        mode = "idle"
    }

    // ------------------------------------------------------------------------------------- Engine
    override fun init(logPath: String) = rec("init", logPath)

    @Synchronized override fun usb3Switch(fd: Int): String {
        rec("usb3Switch", fd)
        return switchResults.removeFirstOrNull() ?: switchResult
    }

    override fun open(fd: Int): String {
        synchronized(this) { insideOpen++; rec("open", fd) }
        try {
            gate?.let { check(it.await(10, TimeUnit.SECONDS)) { "FakeEngine.open was held and never released" } }
        } finally {
            synchronized(this) { insideOpen-- }
        }
        synchronized(this) {
            val err = openResults.removeFirstOrNull() ?: openResult
            if (err.isEmpty()) {
                isOpen = true
                mode = "idle"
                banks = 0
                dead = false
                wedged = false
                rxState = null
            }
            return err
        }
    }

    @Synchronized override fun close() {
        rec("close")
        endClip()
        isOpen = false
        mode = "idle"
    }

    @Synchronized override fun superspeed(): Boolean { rec("superspeed"); return superspeed }

    // (as analog, recorded as before; HDZero with "hdzero" after the rest)
    @Synchronized override fun scan(preferHz: Double, hdzero: Boolean) {
        if (hdzero) rec("scan", preferHz, "hdzero") else rec("scan", preferHz)
        endClip()
        if (!isOpen) return
        resumeHz = if (preferHz > 0) preferHz else if (mode == "watch") watchHz else 0.0
        resumeHdz = if (preferHz > 0) hdzero else watchHdz
        mode = "scan"
    }

    @Synchronized override fun watch(hz: Double, fresh: Boolean, hdzero: Boolean) {
        if (hdzero) rec("watch", hz, fresh, "hdzero") else rec("watch", hz, fresh)
        if (fresh || hdzero) endClip()
        if (!isOpen) return
        watchHz = hz
        watchHdz = hdzero
        mode = "watch"
    }

    @Synchronized override fun idle() {
        rec("idle")
        endClip()
        if (isOpen) mode = "idle"
    }

    // ------------------------------------------------------------------------------------- the spectrum page
    /** What the band picture shows on the air (dB over the floor at their peak), for [spectrum]. */
    val carriers = ArrayList<Carrier>()
    /**
     * What the radio has recognised besides the carriers with a kind (each of which is on a signal of its own, unless it
     * is on one of these: a Wi-Fi network's).
     */
    val signals = ArrayList<Signal>()
    /** Passes the sweep has finished ("sweeps" in the spectrum). */
    var sweeps = 0

    @Synchronized override fun sweep(loHz: Double, hiHz: Double) {
        rec("sweep", loHz, hiHz)
        endClip()
        if (!isOpen) return
        sweeps = 0
        mode = "sweep"
    }

    /**
     * As Radio::spectrum_json: half-MHz bins over the span, the floor at 0 dB and each of [carriers] a hump as wide
     * as it says; "at_mhz" the middle of the span while sweeping. A carrier with a kind is on a signal of that kind as
     * wide as it is, listed in "signals" before [signals] (what has no carrier). Nothing seen (every bin null) until open.
     */
    @Synchronized override fun spectrum(loHz: Double, hiHz: Double): String {
        rec("spectrum", loHz, hiHz)
        val lo = loHz / 1e6
        val n = ((hiHz - loHz) / 0.5e6).toInt() + 1
        return JSONObject().apply {
            put("first_mhz", lo); put("bin_mhz", 0.5); put("at_mhz", if (mode == "sweep") (loHz + hiHz) / 2e6 else 0.0)
            put("at_width_mhz", 33.0); put("sweeps", if (mode == "sweep") sweeps else 0)
            put("db", JSONArray().apply {
                for (i in 0 until n) {
                    if (!isOpen) { put(JSONObject.NULL); continue }
                    val f = lo + i * 0.5
                    var v = 0.0
                    for (c in carriers) {
                        val off = abs(f - c.mhz) / (c.widthMhz / 2)
                        if (off < 1.4) v = maxOf(v, c.snrDb * (1 - off * off / 2))
                    }
                    put(v)
                }
            })
            put("carriers", JSONArray().apply {
                if (isOpen) for (c in carriers) put(JSONObject().put("mhz", c.mhz).put("width", c.widthMhz).put("snr", c.snrDb.toDouble())
                    .apply { c.kind?.let { put("kind", it.code) } })
            })
            put("signals", JSONArray().apply {
                if (!isOpen) return@apply
                // a carrier on one of [signals] (a busy Wi-Fi network's) is that one
                val all = carriers.filter { c -> signals.none { it.kind == c.kind && c.mhz in it.loMhz..it.hiMhz } }
                    .mapNotNull { c -> c.kind?.let { Signal(c.mhz - c.widthMhz / 2, c.mhz + c.widthMhz / 2, it, it.label) } } + signals
                for (s in all) put(JSONObject().put("lo_mhz", s.loMhz).put("hi_mhz", s.hiMhz).put("kind", s.kind.code)
                    .put("label", s.label).put("active", s.active))
            })
        }.toString()
    }

    @Synchronized override fun streamTest(rateSel: Int, seconds: Double) {
        rec("streamTest", rateSel, seconds)
        endClip()
        if (isOpen) mode = "test"
    }

    // what a watch takes only when it starts, as the real radio has it at first: each setter says whether it changed
    private var watchRate = 1
    private var gain = -1.0
    private var offset = false

    @Synchronized override fun setWatchRate(rateSel: Int): Boolean {
        rec("setWatchRate", rateSel)
        return (watchRate != rateSel).also { watchRate = rateSel }
    }

    @Synchronized override fun setGain(db: Double): Boolean {
        rec("setGain", db)
        return (gain != db).also { gain = db }
    }

    @Synchronized override fun setDiversity(mode: Int) = rec("setDiversity", mode)

    @Synchronized override fun setBlindSpotRepair(on: Boolean) = rec("setBlindSpotRepair", on)

    @Synchronized override fun setOffsetTuning(on: Boolean): Boolean {
        rec("setOffsetTuning", on)
        return (offset != on).also { offset = on }
    }

    @Synchronized override fun setPicture(comb: Boolean, smoothLines: Boolean, strips: Boolean) =
        rec("setPicture", comb, smoothLines, strips)

    // HDZero's OSD is kept apart from the calls: the switch is sent again with every picture setting, and the font
    // comes from a thread of its own at launch
    @Synchronized override fun setOsd(on: Boolean) { osdShown = on }
    // (the same for hiding HDZero's bad blocks)
    @Synchronized override fun setHdzHide(on: Boolean) { hdzHide = on }

    override fun setOsdFont(argb: IntArray, w: Int, h: Int) = true

    @Synchronized override fun setView(view: ViewOpts) = rec("setView", view)

    @Synchronized override fun setBackdrop(on: Boolean, now: Boolean) = rec("setBackdrop", on, now)
    @Synchronized override fun setCardLabel(label: String) = rec("setCardLabel", label)
    @Synchronized override fun setPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float) =
        rec("setPreview", left, top, right, bottom, radius)
    @Synchronized override fun record(seconds: Double, prefix: String) = rec("record", seconds, prefix)
    @Synchronized override fun setSurface(surface: Surface?) = rec("setSurface", surface != null)
    @Synchronized override fun redraw() = rec("redraw")
    @Synchronized override fun setDisplayRefresh(hz: Float) = rec("setDisplayRefresh", hz)
    /** What [latency] says: the screen's picture-delay JSON (native/render/latency.cpp). */
    @Volatile var latencyJson = "{}"
    override fun latency(): String = latencyJson
    @Synchronized override fun testCard(on: Boolean) = rec("testCard", on)
    @Synchronized override fun log(msg: String) = rec("log", msg)
    @Synchronized override fun holdPicture(ms: Int) = rec("holdPicture", ms)

    @Synchronized override fun status(): String {
        rec("status")
        statusCalls++
        rawStatus.removeFirstOrNull()?.let { return it }
        if (isOpen && !freezeBanks) banks += 10
        val o = JSONObject()
        o.put("open", isOpen)
        o.put("usb3", superspeed)
        o.put("chip", "RTL8812BU")
        o.put("rx_state", rxState ?: if (isOpen) "streaming" else "closed")
        o.put("rx_error", rxError)
        o.put("last_fault", "")
        o.put("mode", mode)
        o.put("freq_hz", reqHz)
        o.put("watch_hz", watchHz)
        o.put("kind", if (watchHdz) "hdzero" else "analog")
        o.put("fs", 40e6)
        o.put("banks", banks)
        o.put("dropped", dropped)
        o.put("stream_dropped", streamDropped)
        o.put("late_busy", if (mode == "watch") lateBusy else 0)
        o.put("decode_dropped", decodeDropped)
        o.put("restarts", 0)
        o.put("dsp_load", dspLoad)
        o.put("decode_load", dspLoad)
        o.put("watch_msps", if (mode == "watch") 40 else 0)
        o.put("fallback", false)
        o.put("dead", dead || wedged)
        o.put("wedged", wedged)
        o.put("offset_tuning", offset)
        o.put("centre_hz", 0)
        if (mode == "watch" && locked) o.put("snr_db", 27.0)
        if (mode == "scan") { o.put("scan_step", 3); o.put("scan_steps", 29) }
        val undecoded = hdzUndecoded.takeIf { watchHdz }
        val pic = locked && undecoded == null
        o.put("video", JSONObject().apply {
            put("locked", pic); put("lock", if (pic) 0.95 else 0.0)
            // (a mode not decoded has no rate: no picture of it is shown)
            val std = if (undecoded != null) Std("HDZero $undecoded", 0.0) else if (!locked) Std("", 0.0)
                else if (watchHdz) hdzStd else videoStd
            put("std", std.name); put("rate", std.rate)
            put("fps", if (pic) 59.94 else 0.0); put("acquisitions", 0); put("losses", 0); put("rephases", 0)
            put("colour", pic)
            if (pic && watchHdz) hdzAspect?.let { put("aspect", it) }
        })
        // (of an HDZero watch's own keys, what the app reads)
        if (mode == "watch" && watchHdz) o.put("hdz", JSONObject().apply {
            put("mode", undecoded ?: hdzStd.name.removePrefix("HDZero ")); put("decoded", undecoded == null)
        })
        o.put("antennas", JSONObject().apply {
            put("diversity", diversity); put("active", activeAntenna); put("switches", 0)
            put("snr_a", 24); put("snr_b", 19); put("snr_c", 26); put("b_share", 0)
            put("a_fade", 0); put("rescued", 0); put("coherence", 0)
        })
        o.put("test", testResult ?: JSONObject.NULL)
        o.put("pilots", JSONArray().apply {
            for (p in pilots) put(JSONObject().apply {
                put("mhz", p.mhz); put("name", p.name); put("std", p.std); put("snr", p.snr); put("age_s", seenAt[p.mhz]?.let { (SystemClock.elapsedRealtime() - it) / 1000 } ?: 0L)
                put("kind", if (p.hdz) "hdzero" else "analog")
            })
        })
        return o.toString()
    }
}
