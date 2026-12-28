package com.fpvdroid.app

import android.os.SystemClock
import android.os.ParcelFileDescriptor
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
    var clipStd: VideoStd? = null
    var clipWide = false
    var clipOsd = false
    var clipMic = false
    var clipBitrate = 0
    override fun formats() = DvrFormat.all
        .associateWith { listOf(DvrEncoder("test", 1_000_000..25_000_000, "video/hevc")) }
    /** The clips in the DVR's folder; [delete] takes them out, and [deleted] lists the ids it took, in order. */
    @Volatile var clips = emptyList<SavedClip>()
    val deleted = java.util.concurrent.CopyOnWriteArrayList<Long>()
    @Volatile var free: Long? = null
    override fun clips() = clips
    @Synchronized override fun delete(clip: SavedClip): Boolean {
        clips = clips - clip
        deleted += clip.id
        return true
    }
    override fun free() = free
    override fun start(std: VideoStd, wide: Boolean, osd: Boolean, mic: Boolean, bitrate: DvrBitrate,
                       done: (String) -> Unit): Clip {
        clipStd = std
        clipWide = wide
        clipOsd = osd
        clipMic = mic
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
    /** While set, [usb3Switch] waits for [letSwitchReturn] with its answer. */
    @Volatile private var switchGate: CountDownLatch? = null
    fun holdSwitch() { switchGate = CountDownLatch(1) }
    fun letSwitchReturn() { switchGate?.countDown(); switchGate = null }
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
    /**
     * HDZero: the watch's picture blocks so far, all decoded and those received corrupt ("blocks", "bad_blocks" under
     * "hdz"); null: not said (hiding off).
     */
    var hdzBlocks: Pair<Long, Long>? = null
    /** HDZero's OSD drawn over the picture, as last set; null: never. */
    var osdShown: Boolean? = null
        private set
    /** HDZero's blocks received badly hidden, as last set; null: never. */
    var hdzHide: Boolean? = null
        private set
    var reqHz = 0.0
    var banks = 0L
    /** The bank counter stops (a stream that has silently stalled). */
    var freezeBanks = false
    /** The radio stopped ("stopped" in the status: "other"). Cleared by [open], as are the two below. */
    var dead = false
    /** ... because the USB data path wedged ("wedged"). */
    var wedged = false
    /** ... because the USB 2 link is too slow ("usb2_too_slow"): the MB/s it carries ("usb2_mb_s"). */
    var usb2TooSlowMBs = 0.0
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
    var demodLoad = 0.0   // the thread that demodulates an analog watch
    /** Where the radio measures the VTX watched, MHz ("carrier_mhz"); null: not measured. */
    var carrierMhz: Double? = null
    /** 40 MS/s kept dropping out: the watch fell back to 20 ("fallback", "watch_msps"). */
    var fallback = false
    /** The gain left to the app ("gain_auto"), and the one the adapter has ("gain_db"). */
    var gainAuto = false
    var gainDb = 30.0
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
            mode = if (hdz && !superspeed) "idle" else "watch"
        } else {
            mode = "idle"
        }
    }

    /** The stream test in progress has run its time: the radio goes idle and says so in "test", as the real one does. */
    @Synchronized
    fun finishStreamTest(rateMsps: Double, seconds: Double = 60.0, badSeconds: Int = 0, lost: Int = 0, also: JSONObject.() -> Unit = {}) {
        streamTestRuns(rateMsps, seconds, badSeconds, lost, also)
        testResult!!.put("done", true)
        mode = "idle"
    }

    /** ... or is [seconds] in, with [lost] blocks lost in [badSeconds] of them, and what [also] puts. */
    @Synchronized
    fun streamTestRuns(rateMsps: Double, seconds: Double, badSeconds: Int = 0, lost: Int = 0, also: JSONObject.() -> Unit = {}) {
        check(mode == "test") { "a stream test: the fake is not testing (mode $mode)" }
        testResult = testFigures(rateMsps, seconds, badSeconds, lost, also)
    }

    // ------------------------------------------------------------------------------------- Engine
    override fun init(logPath: String) = rec("init", logPath)

    override fun usb3Switch(fd: Int): String {
        val answer = synchronized(this) {
            rec("usb3Switch", fd)
            switchResults.removeFirstOrNull() ?: switchResult
        }
        switchGate?.let { check(it.await(10, TimeUnit.SECONDS)) { "FakeEngine.usb3Switch was held and never let go" } }
        return answer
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
                usb2TooSlowMBs = 0.0
                rxState = null
            }
            return err
        }
    }

    @Synchronized override fun close() {
        rec("close")
        if (recBusy.isNotEmpty()) recordingEnds("cut")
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
        if (fresh) endClip()
        if (!isOpen) return
        watchHz = hz
        watchHdz = hdzero
        mode = if (hdzero && !superspeed) "idle" else "watch"   // (USB 2 carries no HDZero: the radio waits)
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
        if (!isOpen) return
        mode = "test"
        streamTestRuns(if (rateSel == 1) 40.0 else 20.0, 0.0)
    }

    // what a watch takes only when it starts, as the real radio has it at first: each setter says whether it changed
    private var watchRate = SampleRate.AUTO.let { it.rateSel to it.fallsBack }
    private var gain = -1.0
    private var offset = false

    @Synchronized override fun setWatchRate(rateSel: Int, fallsBack: Boolean): Boolean {
        rec("setWatchRate", rateSel, fallsBack)
        val asked = rateSel to fallsBack
        return (watchRate != asked).also { watchRate = asked }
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

    @Synchronized override fun setPicture(picture: PictureOpts) = rec("setPicture", picture)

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
    // ------------------------------------------------------------------------------------- the IQ recording
    // (native/radio/recording.h, as [recording] says it: a request waits until the test takes it up, which writes its
    // samples' files, and ends it; [close] cuts it short, as the radio's closing does)
    private var recAsked: Pair<Double, String>? = null   // seconds, prefix
    private var recInto: ParcelFileDescriptor? = null    // the file its samples go into (null: PREFIX.pk48)
    private var recSamples = ByteArray(0)                // ... those of the recording under way
    /** The prefix of the request waiting for samples (null: none). */
    val recordingAsked: String? @Synchronized get() = recAsked?.second
    private var recBusy = ""
    private var recDoneS = 0.0
    private var recWritingOut = false
    private var recWritten = 0.0
    private var recTotalS = 0.0
    private var recLast = ""
    private var recLastEnd = "none"

    @Synchronized override fun record(seconds: Double, prefix: String, samples: ParcelFileDescriptor?) {
        rec("record", seconds, prefix)
        recAsked = if (seconds > 0) seconds to prefix else null
        recInto = samples
    }

    /** The request waiting is taken up by a watch's banks, and [doneS] of it written: its samples and .seq, [bytes] each. */
    @Synchronized fun recordingRuns(doneS: Double, bytes: Int = 1000) {
        val (secs, prefix) = checkNotNull(recAsked) { "recordingRuns: nothing asked for" }
        recAsked = null
        recBusy = prefix
        recTotalS = secs
        recDoneS = doneS
        val b = ByteArray(bytes) { it.toByte() }
        java.io.File("$prefix.seq").writeBytes(b)
        // (into the file it was given from where that stands, as the radio does)
        recInto?.let { java.io.FileOutputStream(it.fileDescriptor).write(b) } ?: java.io.File("$prefix.pk48").writeBytes(b)
        recSamples = b
    }

    /**
     * The recording under way has taken all of its seconds ([cutShort]: as many as it had when the radio cut it
     * short), and [share] of them is written out (the rest held).
     */
    @Synchronized fun recordingWritesOut(share: Double, cutShort: Boolean = false) {
        check(recBusy.isNotEmpty()) { "recordingWritesOut: none under way" }
        if (!cutShort) recDoneS = recTotalS
        recWritingOut = true
        recWritten = share
    }

    /**
     * The recording under way ends: [end] "whole" or "cut" (the radio closed: [close]), its .json written as
     * recording.h writes it: [samples] in it, in banks of 4096, and [leftOut] banks left out.
     */
    @Synchronized fun recordingEnds(end: String = "whole", samples: Long = 250, leftOut: Long = 0) {
        check(recBusy.isNotEmpty()) { "recordingEnds: none under way" }
        val name = java.io.File(recBusy).name
        java.io.File("$recBusy.json").writeText("{\"format\":\"pk48\",\"sample_rate\":40000000," +
            "\"centre_hz\":5770000000,\"shift_hz\":-1000000,\"samples\":$samples,\"source\":\"fpvDROID watch\"," +
            "\"gain_db\":30,\"pk48\":\"$name.pk48\",\"pk48_bytes\":${recSamples.size}," +
            "\"pk48_crc32\":${java.util.zip.CRC32().apply { update(recSamples) }.value},\"path\":\"ab\",\"dma\":4,\"seq\":\"$name.seq\"," +
            "\"bank_samples\":4096,\"left_out\":$leftOut" + (if (end == "cut") ",\"cut_short\":true" else "") + "}\n")
        recLast = recBusy
        recLastEnd = end
        recBusy = ""
        recDoneS = 0.0
        recTotalS = 0.0
        recWritingOut = false
        recWritten = 0.0
    }

    /** The request waiting cannot be taken up: its file cannot be opened. */
    @Synchronized fun recordingFails() {
        recLast = checkNotNull(recAsked) { "recordingFails: nothing asked for" }.second
        recLastEnd = "failed"
        recAsked = null
    }

    @Synchronized override fun recording(): String = JSONObject().apply {
        put("waiting", recAsked?.second ?: ""); put("busy", recBusy); put("done_s", recDoneS); put("total_s", recTotalS)
        put("writing_out", recWritingOut); put("written", recWritten)
        put("last", recLast); put("last_end", recLastEnd)
    }.toString()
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
        o.put("decode_load", maxOf(dspLoad, demodLoad))
        o.put("demod_load", demodLoad)
        o.put("watch_msps", if (mode == "watch") (if (fallback) 20 else 40) else 0)
        o.put("fallback", fallback)
        o.put("gain_auto", gainAuto)
        o.put("gain_db", gainDb)
        if (mode == "watch") carrierMhz?.let { o.put("carrier_mhz", it) }
        o.put("stopped", if (wedged) "wedged" else if (usb2TooSlowMBs > 0) "usb2_too_slow" else if (dead) "other" else "")
        o.put("usb2_mb_s", usb2TooSlowMBs)
        o.put("offset_tuning", offset)
        // (a phone's fallback holds for the channels after it too)
        o.put("tunes_beside", offset && superspeed && watchRate.first == 1 && !fallback)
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
            hdzBlocks?.let { (all, bad) -> put("blocks", all); put("bad_blocks", bad) }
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

    companion object {
        /** A stream test's figures as the status has them, [seconds] in, [lost] blocks lost in [badSeconds] of them, and what [also] puts. */
        fun testFigures(rateMsps: Double, seconds: Double, badSeconds: Int = 0, lost: Int = 0, also: JSONObject.() -> Unit = {}): JSONObject {
            val expected = (seconds * rateMsps * 1e6 / 8192).toLong()
            return JSONObject().put("rate_msps", rateMsps).put("tuned", true).put("seconds", seconds)
                .put("banks", expected - lost).put("expected", expected).put("lost", lost).put("reset_lost", 0)
                .put("bad_seconds", badSeconds).put("picture_s", seconds.toInt()).put("auto_leaves_s", -1)
                .put("seq_gaps", badSeconds).put("missing", lost)
                .put("stream_runs", 1).put("longest_ms", if (lost > 0) 34 else 2).put("stale", 0).put("holed", 0)
                .put("unwedged", 0).put("restarts", 0).put("port_resets", 0).put("queue_dropped", 0).put("decode_dropped", 0)
                .put("usb_core", 1).put("done", false).apply(also)
        }
    }
}
