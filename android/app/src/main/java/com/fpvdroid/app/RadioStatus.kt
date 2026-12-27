package com.fpvdroid.app

import org.json.JSONObject

/**
 * What the decoder has locked to, as the status's "std" names it ([names]): an analog standard, or the HDZero modes
 * of one raster and rate (native/dsp/hdz/mode.h). [width] x [height]: the pictures the decoder draws of it (analog:
 * its 720 samples a line by PictureWindow::frame_lines), [fps] of them a second (analog: its fields, each drawn as a
 * picture). [title] is how the menu says it.
 */
enum class VideoStd(val title: String, val hdzero: Boolean, val width: Int, val height: Int, val fps: Int,
                    private vararg val names: String) {
    NTSC("NTSC", false, 720, 484, 60, "NTSC"),
    PAL("PAL", false, 720, 576, 50, "PAL"),
    HDZERO_720P60("HDZero 720p60", true, 960, 720, 60, "HDZero 720p60", "HDZero 960x720p60"),
    HDZERO_540P90("HDZero 540p90", true, 720, 536, 90, "HDZero 540p90", "HDZero 540p90 crop"),
    HDZERO_540P60("HDZero 540p60", true, 720, 536, 60, "HDZero 540p60"),
    HDZERO_1080P30("HDZero 1080p30", true, 1440, 1080, 30, "HDZero 1080p30");

    companion object {
        /** What the status's "std" names; null: none of these (or nothing locked). */
        fun named(std: String) = entries.firstOrNull { std in it.names }
        /** A channel's: HDZero's modes, or the analog standards. */
        fun of(hdzero: Boolean) = entries.filter { it.hdzero == hdzero }
    }
}

/**
 * What the radio said at one status poll: the JSON of Radio::status_json (native/radio/radio.cpp), read once.
 * Its keys are named here and nowhere else in the app.
 *
 * The native side prints doubles as they come, and Android's JSON reader takes a bare nan or inf for a string
 * without complaint: a number that is missing or not finite reads as 0 here.
 */
class RadioStatus private constructor(s: JSONObject) {
    /** What the radio is doing. */
    enum class Mode { IDLE, SCAN, WATCH, TEST, SWEEP }

    /** What ended the receiver: the chip's USB data path wedged, a USB 2 link too slow for video, or anything else. */
    enum class Stopped { WEDGED, USB2_TOO_SLOW, OTHER }

    /** The decoder's view of the picture. */
    class Video(o: JSONObject) {
        val locked = o.optBoolean("locked")
        /** Analog: the share of the last two fields' lines that found their own sync, 0..1. HDZero: 1 with a picture, else 0. */
        val lock = o.num("lock")
        // "NTSC" / "PAL"; "HDZero 720p60" / "HDZero 540p90 crop" / "HDZero 1080p30" (the VTX's mode)
        val std: String = o.optString("std")
        /** [std], where it is one the app knows the pictures of (null: it is not, or nothing is locked). */
        val videoStd: VideoStd? = VideoStd.named(std)
        // that standard's fields (analog) or that mode's frames (HDZero) a second: 59.94, 59.9991 (0: none)
        val rate = o.num("rate")
        val colour = o.optBoolean("colour")
        val fps = o.num("fps")
        /**
         * The picture is to be shown at 16:9 (false: at 4:3), where the radio knows its shape: an HDZero VTX's, as the
         * goggles would show it ("aspect": native/dsp/hdz/mode.h picture_aspect). null: not known, or analog (its View
         * setting gives it).
         */
        val wide: Boolean? = when (o.optString("aspect")) {
            "16:9" -> true
            "4:3" -> false
            else -> null
        }
    }

    /** The two antennas, each alone and in the stream out (dB), as [diversity] has them; on Best, [active] is the one in use (0 A, 1 B). */
    class Antennas(o: JSONObject, val diversity: Diversity) {
        val active = o.optInt("active")
        val snrA = o.num("snr_a")
        val snrB = o.num("snr_b")
        val snrC = o.num("snr_c")
    }

    /**
     * An HDZero watch's picture blocks since it began, with hiding on: all decoded ([all]), and those received corrupt
     * ([bad]: native/dsp/hdz/blocks.h HideCount).
     */
    class Blocks(val all: Long, val bad: Long)

    /** A stream test: how far it has got, or with [done] its result. */
    class Test(o: JSONObject) {
        val done = o.optBoolean("done")
        val rateMsps = o.num("rate_msps")
        val seconds = o.num("seconds")
        val banks = o.optLong("banks")
        val expected = o.optLong("expected")
        /** The radio is at the test's rate (it is only once it has let go of what it did before). */
        val tuned = o.optBoolean("tuned")
        /** Blocks lost, or come without their samples; and those of them that Android's resets of the port cost. */
        val lost = o.optLong("lost")
        val resetLost = o.optLong("reset_lost")
        /** When a watch on Auto would have left 40 MS/s for 20, s (-1: not, or this is not 40). */
        val autoLeavesS = o.optDouble("auto_leaves_s", -1.0)
        val seqGaps = o.optLong("seq_gaps")
        val restarts = o.optLong("restarts")
        /** How many of its seconds something was lost in, and the longest it waited for a block (ms). */
        val badSeconds = o.optInt("bad_seconds")
        /** For so many seconds there was a picture. */
        val pictureS = o.optInt("picture_s")
        val longestMs = o.optLong("longest_ms")
        /** Of the receiver's counts (wsdr::RxStatus), what the test added to them. */
        val stale = o.optLong("stale")
        val holed = o.optLong("holed")
        val unwedged = o.optLong("unwedged")
        val portResets = o.optLong("port_resets")
        /** Blocks that came, but that one of the app's threads was too slow for. */
        val appDropped = o.optLong("queue_dropped") + o.optLong("decode_dropped")
        /** The core that serves the USB's interrupts (-1: not found). */
        val usbCore = o.optInt("usb_core", -1)
        /** All of it as the radio wrote it, for the log. */
        val json: String = o.toString()
    }

    /** A signal a scan has seen, and how many whole seconds ago the radio last saw it. */
    class Pilot(o: JSONObject) {
        val mhz = o.num("mhz")
        /** HDZero (on its channel); else analog. */
        val hdz = o.optString("kind") == "hdzero"
        val name: String = o.optString("name")
        val snrDb = o.num("snr").toFloat()
        val std: String = o.optString("std")
        val ageS = o.optLong("age_s")
    }

    /** null: the status does not say (a status cut down to a few keys). */
    val mode: Mode? = when (s.optString("mode")) {
        "idle" -> Mode.IDLE
        "scan" -> Mode.SCAN
        "watch" -> Mode.WATCH
        "test" -> Mode.TEST
        "sweep" -> Mode.SWEEP
        else -> null
    }

    // the adapter and its stream
    val open = s.optBoolean("open", true)
    val usb3 = s.optBoolean("usb3")
    /** Why the receiver has ended: nothing more will come until the adapter is opened again. null: it has not. */
    val stopped: Stopped? = when (s.optString("stopped")) {
        "" -> null
        "wedged" -> Stopped.WEDGED
        "usb2_too_slow" -> Stopped.USB2_TOO_SLOW
        else -> Stopped.OTHER
    }
    /** What the USB 2 link carries, MB/s, as measured at the open (0: USB 3, or not measured). */
    val usb2MBs = s.num("usb2_mb_s")
    val rxState: String = s.optString("rx_state")
    val rxError: String = s.optString("rx_error")
    val lastFault: String = s.optString("last_fault")
    /** What went wrong last, in the radio's own terms. */
    val fault get() = rxError.ifEmpty { lastFault }
    /** Blocks of samples received since the open; -1: the status does not say. */
    val banks = s.optLong("banks", -1)
    val restarts = s.optLong("restarts")

    // blocks lost on the way: ones the adapter's stream gave up on (collected too late), ones dropped in the
    // queue behind the USB link, and ones dropped before the decoder (HDZero: in its queues after the DSP thread)
    val streamDropped = s.optLong("stream_dropped")
    val queueDropped = s.optLong("dropped")
    val decodeDropped = s.optLong("decode_dropped")
    /**
     * How many of [streamDropped] the watch now running lost in its last few seconds while a processing thread was
     * busy: the radio's measure of the phone not keeping up (0 when not watching).
     */
    val lateBusy = s.optLong("late_busy")
    /** The busiest of the processing threads, 0..1 of its time. */
    val load = maxOf(s.num("dsp_load"), s.num("decode_load"))
    /** ... and whether that is the one that demodulates, which Weak signal recovery alone keeps busy. */
    val demodBusiest = s.num("demod_load").let { it > 0 && it >= load }

    // the watch
    val watchHz = s.num("watch_hz")
    /** What the watch decodes (or would, idle): HDZero, else analog. */
    val hdzero = s.optString("kind") == "hdzero"
    val watchMsps = s.num("watch_msps")
    /** 40 MS/s kept dropping out: watching at 20. */
    val fallback = s.optBoolean("fallback")
    /** An analog watch begun now on another channel would be tuned beside that, clear of the adapter's blind spot. */
    val tunesBeside = s.optBoolean("tunes_beside")
    /** The gain is left to the app, and the one the adapter has now, dB (it goes down while the stream is clipped). */
    val gainAuto = s.optBoolean("gain_auto")
    val gainDb = s.num("gain_db")
    /** null: not measured (not watching, or not yet). */
    val snrDb: Double? = if (s.has("snr_db")) s.num("snr_db") else null
    /**
     * Where the VTX watched is, as the radio measures it (MHz): an HDZero VTX's by its carrier loop, an analog one's by
     * the middle of its power (native/dsp/spectrum.h carrier_centre). null: not measured (not watching, or too weak).
     */
    val carrierMhz: Double? = if (s.has("carrier_mhz")) s.num("carrier_mhz").takeIf { it > 0 } else null
    val video: Video? = s.optJSONObject("video")?.let { Video(it) }
    /**
     * An HDZero watch whose VTX says it is in a mode the decoder does not take: that mode ("1080p24"), of which no
     * picture comes (native/radio/hdz_watch.cpp: "hdz" with "decoded" false). null otherwise.
     */
    val undecodedMode: String? = s.optJSONObject("hdz")?.takeUnless { it.optBoolean("decoded", true) }?.optString("mode")
    /** null: not an HDZero watch (or its status does not count them). */
    val hdzBlocks: Blocks? = s.optJSONObject("hdz")?.takeIf { it.has("blocks") }
        ?.let { Blocks(it.optLong("blocks"), it.optLong("bad_blocks")) }
    /** null: none in the status, or antenna A alone (the radio's "off": an adapter with one path, or before a watch's first bank). */
    val antennas: Antennas? = s.optJSONObject("antennas")?.let { o ->
        val d = o.optString("diversity")
        Diversity.entries.firstOrNull { it.name.equals(d, ignoreCase = true) }?.let { Antennas(o, it) }
    }

    // the scan
    val scanStep = s.optInt("scan_step")
    val scanSteps = s.optInt("scan_steps")
    /** The signals the radio's scan under way, or its last one, has seen. */
    val pilots: List<Pilot> = s.optJSONArray("pilots")?.let { arr ->
        (0 until arr.length()).mapNotNull { i -> arr.optJSONObject(i)?.let { Pilot(it) } }
    } ?: emptyList()

    /** null until a stream test has run. */
    val test: Test? = s.optJSONObject("test")?.let { Test(it) }

    companion object {
        /** Throws [org.json.JSONException] for text that is not JSON at all (cut short, or something else). */
        fun parse(json: String) = RadioStatus(JSONObject(json))
    }
}

/**
 * How old the picture is on screen, over the last second or so: the JSON of latency_json
 * (native/render/latency.cpp), read once. Its keys are named here and nowhere else in the app.
 *
 * From the adapter taking a line to that line on the screen, measured as far along that way as the display lets it
 * be: each of the three is null where there is no such measurement.
 */
class PictureDelay private constructor(o: JSONObject) {
    /**
     * A delay at the two ends of the picture, its top line and its bottom line, and what one in twenty of its parts
     * (strips; with Vsync on, whole pictures) took longer than (0: not known).
     */
    class Ends(val topMs: Double, val bottomMs: Double, val slowMs: Double)

    /** To the display showing it, as the display itself says. */
    val shown: Ends? = o.ends("shown")
    /**
     * ... as the compositor expected to show it, where the display gives no time for each frame. With [front]: to
     * it being drawn, plus half a refresh.
     */
    val expected: Ends? = o.ends("expected")
    /** To the frame being handed to the display. */
    val queued: Ends? = o.ends("queued")
    /** The display's refresh rate; 0: not known. */
    val refreshHz = o.num("refresh_hz")
    /** Front-buffer drawing (Vsync off, where the phone can): the picture is drawn straight into what the display shows. */
    val front = o.optBoolean("front")

    companion object {
        /** Throws [org.json.JSONException] for text that is not JSON at all. */
        fun parse(json: String) = PictureDelay(JSONObject(json))
    }
}

private fun JSONObject.num(key: String): Double = optDouble(key, 0.0).let { if (it.isFinite()) it else 0.0 }

/** "<name>_top_ms", "<name>_bottom_ms" and "<name>_slow_ms"; null where there is no top (nothing measured). */
private fun JSONObject.ends(name: String): PictureDelay.Ends? =
    num("${name}_top_ms").takeIf { it > 0 }?.let { PictureDelay.Ends(it, num("${name}_bottom_ms"), num("${name}_slow_ms")) }
