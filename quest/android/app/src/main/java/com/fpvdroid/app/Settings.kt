package com.fpvdroid.app

import android.content.Context
import android.content.SharedPreferences
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.reflect.KProperty

/** A standard analog 5.8 GHz channel. The table matches native/dsp/spectrum.cpp (fpv_channels). */
data class Channel(val band: Char, val number: Int, val mhz: Int) {
    val name get() = "$band$number"
}

object Channels {
    /** A signal within this of a channel's frequency is on that channel (VTXs are a few MHz out at worst). */
    const val SAME_CHANNEL_MHZ = 4.0

    /** Band letter to long name, in the order the picker shows them (Raceband first: by far the most common). */
    val bands = listOf('R' to "Raceband", 'F' to "Fatshark", 'A' to "Boscam A", 'B' to "Boscam B", 'E' to "Boscam E", 'L' to "Lowband")

    private val table = mapOf(
        'A' to intArrayOf(5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725),
        'B' to intArrayOf(5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866),
        'E' to intArrayOf(5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945),
        'F' to intArrayOf(5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880),
        'R' to intArrayOf(5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917),
        'L' to intArrayOf(5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621),
    )

    fun of(band: Char): List<Channel> = table.getValue(band).mapIndexed { i, mhz -> Channel(band, i + 1, mhz) }

    /** Where [band] is in [bands] (the pickers' order). */
    fun indexOf(band: Char) = bands.indexOfFirst { it.first == band }.coerceAtLeast(0)

    /** Ignore a missing or obsolete band before looking up its channels. */
    fun savedBand(value: String?) = value?.singleOrNull()?.takeIf { it in table }

    /** The channel a frequency belongs to: within [maxOff] MHz, the nearest; [preferBand] wins a tie (F8 and R7 share 5880). */
    fun nearest(mhz: Double, preferBand: Char? = null, maxOff: Double = 6.0): Channel? {
        var best: Channel? = null
        var bestOff = maxOff
        val order = (listOfNotNull(preferBand) + bands.map { it.first }).distinct()
        for (b in order) for (c in of(b)) {
            val off = abs(c.mhz - mhz)
            if (off < bestOff - 0.01) { bestOff = off; best = c }
        }
        return best
    }
}

/** Native antenna selection codes in the order used by the Signal options. */
enum class Diversity(val code: Int) { BEST(2), COMBINE(1) }

/** Amount of flight data shown over the fullscreen picture. */
enum class InfoDetail { NONE, MINIMAL, FULL }

enum class UsbMode(val title: String) { AUTO("Auto"), USB3("USB 3"), USB2("USB 2") }

/** Native sample rate selector and fallback policy. Keep the order used by the Signal options. */
enum class SampleRate(val rateSel: Int, val fallsBack: Boolean, val msps: Int) {
    AUTO(1, true, 40), R40(1, false, 40), R20(2, true, 20);

    /** Offset tuning needs room beside the analog channel, available at 40 MS/s. */
    val tunesBeside get() = msps == 40
}

/** Saved receiver, picture and recording settings. The headset keeps its window and control preferences separately. */
class Settings(private val prefs: SharedPreferences) {
    constructor(ctx: Context) : this(ctx.getSharedPreferences("settings", Context.MODE_PRIVATE))

    /** The preferences in this store, by key, for [AppLogs]. */
    fun all(): Map<String, Any?> = prefs.all.toSortedMap()

    // channel
    var channelMhz by pref("channel_mhz", 0)                 // 0: none picked yet
    var band by Pref(Channels.savedBand(prefs.getString("band", null)) ?: 'R') { putString("band", it.toString()) }
    // dvr: Auto-record starts a clip when a picture locks and saves it when the picture stays away
    var autoRecord by pref("auto_record", false)
    var dvrOsd by pref("dvr_osd", true)                      // HDZero's OSD in the clips (else on screen only)
    // the headset's microphone in the clips: on only while Android allows it (MicSwitch)
    var dvrMic by pref("dvr_mic", false)
    var dvrBitrate by pref("dvr_bitrate_bps", DEFAULT_DVR_BITRATE)   // the Custom bitrate (bits/s)
    var dvrQuality by pref("dvr_quality", DvrQuality.BALANCED)
    val recordingBitrate get() = DvrBitrate(dvrQuality, dvrBitrate)
    // An invalid saved limit must never authorize automatic clip deletion.
    var dvrKeepGb by pref("dvr_keep_gb", 0, DVR_LIMIT_GB)
    val dvrKeepBytes get() = keepBytes(dvrKeepGb)
    var hdzero by pref("channel_hdz", false)                 // the channel is watched as HDZero (else analog)
    // view
    var wide by pref("wide", false)                          // an analog camera's shape: false 4:3, true 16:9
    var hdzWide by pref("hdz_wide", false)                   // an HDZero picture's, as its VTX last said it
    var fit by pref("fit", FIT, FIT..CROP)
    var scale by pref("scale", 1f)                           // SCALE_MIN..SCALE_MAX
    var infoDetail by pref("info_detail", InfoDetail.NONE)
    var brightnessSet by pref("brightness_set", false)
    var brightness by pref("brightness", 1f)                 // video only, 5% to 100% in the Quest menu
    // picture
    var comb by pref("luma_comb", true)                      // the comb filter ("luma_comb" is where installs have it)
    var smoothLines by pref("smooth_lines", true)
    // analog lines torn by interference: the frame before's, for so many frames in a row at most (0: off, to 2). Before,
    // the old "hold_torn" switch meant two frames when on. Quest defaults to zero if neither key exists.
    var holdFrames by pref("hold_frames", if (prefs.getBoolean("hold_torn", false)) 2 else 0, 0..2)
    var autoLevels by pref("auto_levels", true)              // analog black and white at the camera's learned range
    var noiseFilter by pref("noise_filter", true)            // analog noise smoothed where the picture is level
    var weakSignal by pref("weak_signal", true)              // a weak analog signal's carrier followed
    var vsync by pref("vsync", false)                        // each picture shown whole; off: in strips as it is decoded
    var framePacing by pref("frame_pacing", false)           // saved even when the current mode cannot use it
    var osd by pref("hdz_osd", true)                         // HDZero: the flight controller's OSD over the picture
    var hdzHide by pref("hdz_hide", true)                    // HDZero: blocks received badly repaired or kept
    // signal
    // before Auto, the rate was a switch ("rate40", on by default): on was 40 with the fallback, which is Auto
    var sampleRate by pref("sample_rate", if (prefs.getBoolean("rate40", true)) SampleRate.AUTO else SampleRate.R20)
    var usbMode by pref("usb_mode", UsbMode.AUTO)
    // Remaining USB 3 switch attempts in Auto, kept across unplugging and app restarts.
    var usb3Chances by pref("usb3_chances", 1)
    // a saved Off (antenna A alone) is Best, the cheap one now; before Off, Diversity was a switch ("diversity", on
    // by default): on is Combine, off Best
    var diversity by pref("diversity_mode",
        if (prefs.getString("diversity_mode", null) == "OFF" || !prefs.getBoolean("diversity", true)) Diversity.BEST
        else Diversity.COMBINE)
    var offsetTune by pref("offset_tune", true)
    /**
     * Analog is tuned beside its channel, by the settings alone: with an adapter plugged in, its link and what the radio
     * has fallen back to have a say too ([RadioStatus.tunesBeside]).
     */
    val tunesBeside get() = offsetTune && sampleRate.tunesBeside
    var blindSpotRepair by pref("blind_spot_repair", true) // what the chip's blind spot does, undone in the samples
    var gainAuto by pref("gain_auto", true)                  // the gain left to the radio (native/radio/gain_control.h)
    var gainDb by pref("gain_db", 30f)                       // when it is not: 0..GAIN_MAX
    var captureButton by pref("capture_button", false)       // the IQ capture's button over the full-screen picture
    // spectrum: whose channels it marks (Plans)
    var spectrumSystem by pref("spectrum_marks", ChannelSystem.ANALOG)
    var djiModel by pref("dji_model", 0)                     // index in Plans.dji

    /** The channel picked is [ch]; on none, the frequency [mhz] itself (a transmitter off every channel); as HDZero or not. */
    fun choose(ch: Channel?, mhz: Double, hdz: Boolean) {
        channelMhz = ch?.mhz ?: mhz.roundToInt()
        if (ch != null) band = ch.band
        hdzero = hdz
    }

    /**
     * The picture is shown at 16:9: on an HDZero channel as its VTX last said ([hdzWide]: a 16:9 camera squeezes its
     * picture into the frame a 4:3 one fills, and the VTX tells which it has), else as set for the analog camera.
     */
    private val widePicture get() = if (hdzero) hdzWide else wide
    /** The picture's shape. */
    val aspect get() = if (widePicture) 16f / 9f else 4f / 3f
    /** The decoder's picture switches ([Engine.setPicture]): without Vsync the picture goes up in strips. */
    val picture get() =
        PictureOpts(comb, smoothLines, holdFrames, strips = !vsync, autoLevels = autoLevels, noiseFilter = noiseFilter,
            weakSignal = weakSignal)
    val view get() = ViewOpts(aspect, fit, scale)

    /** One setting: its value, and how it is written back when it is set. */
    private inner class Pref<T>(private var value: T, private val put: SharedPreferences.Editor.(T) -> Unit) {
        operator fun getValue(owner: Settings, property: KProperty<*>): T = value
        operator fun setValue(owner: Settings, property: KProperty<*>, to: T) {
            value = to
            prefs.edit().apply { put(to) }.apply()
        }
    }

    private fun pref(key: String, default: Boolean) = Pref(prefs.getBoolean(key, default)) { putBoolean(key, it) }
    private fun pref(key: String, default: Int, choices: IntRange? = null) =
        Pref(prefs.getInt(key, default).takeIf { choices == null || it in choices } ?: default) { putInt(key, it) }
    private fun pref(key: String, default: Float) = Pref(prefs.getFloat(key, default)) { putFloat(key, it) }
    /** One of an enum's values, kept by its name (a name it no longer has: the default). */
    private inline fun <reified E : Enum<E>> pref(key: String, default: E) =
        Pref(enumValues<E>().firstOrNull { it.name == prefs.getString(key, null) } ?: default) { putString(key, it.name) }

    companion object {
        val DVR_LIMIT_GB = 0..10000  // 0 keeps all clips
        const val FIT = 0
        const val STRETCH = 1
        const val CROP = 2
        const val SCALE_MIN = 0.2f
        const val SCALE_MAX = 1.5f
        const val GAIN_MAX = 45f
    }
}
