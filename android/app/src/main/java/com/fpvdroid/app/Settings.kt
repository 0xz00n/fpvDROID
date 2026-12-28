package com.fpvdroid.app

import android.content.Context
import android.content.SharedPreferences
import android.view.WindowManager
import kotlin.math.abs
import kotlin.math.exp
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

/**
 * What a watch does with the adapter's two antennas (native Radio::set_diversity, by [code]): the cleaner one at a
 * time, for less processing than combining, or both combined. In the Signal tab's order, [label] its choice there.
 */
enum class Diversity(val code: Int, val label: Int) {
    BEST(2, R.string.diversity_best), COMBINE(1, R.string.diversity_combine)
}

/**
 * How much of the info section the full-screen picture has ([InfoLine]): none of its figures (the Record button
 * still), the few that go last ([InfoLine.MINIMAL_RANK]), or all. In the View tab's order, [label] its choice there.
 */
enum class InfoDetail(val label: Int) {
    NONE(R.string.info_detail_none), MINIMAL(R.string.info_detail_minimal), FULL(R.string.info_detail_full)
}

/**
 * The sample rate a watch runs at, in the Signal tab's order, [label] its choice there: the radio's [rateSel] and
 * whether a watch at 40 MS/s [fallsBack] to 20 when it keeps dropping out (native Radio::set_watch_rate). Auto is 40
 * that falls back; 40 stays at 40 whatever happens.
 */
enum class SampleRate(val rateSel: Int, val fallsBack: Boolean, val msps: Int, val label: Int) {
    AUTO(1, true, 40, R.string.choice_auto), R40(1, false, 40, R.string.sample_rate_40),
    R20(2, true, 20, R.string.sample_rate_20);   // (20 has nothing to fall back to: the radio's default kept)

    /** Wide enough for the radio to sit beside the channel (Tune beside the channel): 20 MS/s is not. */
    val tunesBeside get() = msps == 40
}

/**
 * What the adapter is asked for when it is plugged in ([UsbLink]; it always comes up at USB 2), in the Signal tab's
 * order, [label] its choice there. Auto asks for USB 3 while it has a chance left ([Settings.usb3Chances]). USB 3 asks at
 * every plug-in, whatever came of the last. USB 2 never does.
 */
enum class UsbMode(val label: Int) {
    AUTO(R.string.choice_auto), USB3(R.string.usb_mode_3), USB2(R.string.usb_mode_2)
}

/** Everything the menu sets, kept across launches: each is read when this is made, and kept as soon as it is set. */
class Settings(private val prefs: SharedPreferences) {
    constructor(ctx: Context) : this(ctx.getSharedPreferences("settings", Context.MODE_PRIVATE))

    /** Every setting kept, by its key: for a bug report ([AppLogs]). */
    fun all(): Map<String, Any?> = prefs.all.toSortedMap()

    // channel
    var channelMhz by pref("channel_mhz", 0)                 // 0: none picked yet
    var band by pref("band", 'R')
    // dvr: Auto-record starts a clip when a picture locks and saves it when the picture stays away
    var autoRecord by pref("auto_record", false)
    var dvrOsd by pref("dvr_osd", true)                      // HDZero's OSD in the clips (else on screen only)
    // the phone's microphone in the clips: on only while Android allows it (MicSwitch)
    var dvrMic by pref("dvr_mic", false)
    var dvrBitrate by pref("dvr_bitrate_bps", DEFAULT_DVR_BITRATE)   // the Custom bitrate (bits/s)
    var dvrQuality by pref("dvr_quality", DvrQuality.BALANCED)
    val recordingBitrate get() = DvrBitrate(dvrQuality, dvrBitrate)
    var dvrKeepGb by pref("dvr_keep_gb", 0)                  // the clips kept to this many GB, the oldest deleted (0: all)
    val dvrKeepBytes get() = keepBytes(dvrKeepGb)
    var hdzero by pref("channel_hdz", false)                 // the channel is watched as HDZero (else analog)
    // view
    var wide by pref("wide", false)                          // an analog camera's shape: false 4:3, true 16:9
    var hdzWide by pref("hdz_wide", false)                   // an HDZero picture's, as its VTX last said it
    var fit by pref("fit", FIT)
    var scale by pref("scale", 1f)                           // SCALE_MIN..SCALE_MAX
    var goggles by pref("goggles", false)
    var infoDetail by pref("info_detail", InfoDetail.FULL)   // the full-screen picture's figures
    // goggles: their own size, in place of scale, and the pictures lined up with their lenses (-1..1, 0 in the middle)
    var gogglesScale by pref("goggles_scale", 1f)            // SCALE_MIN..SCALE_MAX
    var eyeSpacing by pref("eye_spacing", 0f)                // pictures apart .. together: ±EYE_SHIFT_MAX of the width
    var eyeOffsetX by pref("eye_offset_x", 0f)               // both left .. right: ±EYE_OFFSET_X_MAX of the width
    var eyeOffsetY by pref("eye_offset_y", 0f)               // both down .. up: ±EYE_OFFSET_Y_MAX of the height
    var brightnessSet by pref("brightness_set", false)       // false: the phone's own brightness
    var brightness by pref("brightness", 1f)                 // when it is not: 0..1 along the slider (pictureBrightness)
    // picture
    var comb by pref("luma_comb", true)                      // the comb filter ("luma_comb" is where installs have it)
    var smoothLines by pref("smooth_lines", true)
    // analog lines torn by interference: the frame before's, for so many frames in a row at most (0: off, to 2). Before,
    // a switch ("hold_torn", on by default): on was 2
    var holdFrames by pref("hold_frames", if (prefs.getBoolean("hold_torn", true)) 2 else 0)
    var autoLevels by pref("auto_levels", true)              // analog black and white at the camera's learned range
    var noiseFilter by pref("noise_filter", true)            // analog noise smoothed where the picture is level
    var weakSignal by pref("weak_signal", true)              // a weak analog signal's carrier followed
    var maxScreenHz by pref("max_screen_hz", true)           // the display asked for its fastest refresh rate
    var vsync by pref("vsync", false)                        // each picture shown whole; off: in strips as it is decoded
    var osd by pref("hdz_osd", true)                         // HDZero: the flight controller's OSD over the picture
    var hdzHide by pref("hdz_hide", true)                    // HDZero: blocks received badly repaired or kept
    // signal
    // before Auto, the rate was a switch ("rate40", on by default): on was 40 with the fallback, which is Auto
    var sampleRate by pref("sample_rate", if (prefs.getBoolean("rate40", true)) SampleRate.AUTO else SampleRate.R20)
    var usbMode by pref("usb_mode", UsbMode.AUTO)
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
    var djiModel by pref("dji_model", 0)                     // Plans.djiModels
    /**
     * USB mode Auto: how many more switches to USB 3 may lose the adapter before a plug-in goes without ([UsbLink]). One on
     * a phone that has not had it at USB 3: it would most likely lose it the same way again (a Galaxy S24 FE does every
     * time). Two ([UsbLink.USB3_CHANCES]) once it has, where a loss is a one-off. Kept, as the next plug-in may be another
     * launch's.
     */
    var usb3Chances by pref("usb3_chances", 1)
    // the newest release not to be told of again (UpdatePopup), as a versionCode (0: none)
    var updateSkipped by pref("update_skipped", 0)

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
    /** How the picture is laid out ([Engine.setView]): with goggles, at their own size and lined up with their lenses. */
    val view: ViewOpts get() {
        if (!goggles) return ViewOpts(aspect, fit, scale)
        val lenses = Goggles(eyeSpacing * EYE_SHIFT_MAX, eyeOffsetX * EYE_OFFSET_X_MAX, eyeOffsetY * EYE_OFFSET_Y_MAX)
        return ViewOpts(aspect, fit, gogglesScale, lenses)
    }

    /**
     * The screen's brightness while the picture fills it (a window's screenBrightness): the phone's own unless one
     * is set, and then [brightness] by the curve of Android's own slider ([screenBrightness]).
     */
    val pictureBrightness: Float get() =
        if (brightnessSet) screenBrightness(brightness) else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE

    /** One setting: its value, and how it is written back when it is set. */
    private inner class Pref<T>(private var value: T, private val put: SharedPreferences.Editor.(T) -> Unit) {
        operator fun getValue(owner: Settings, property: KProperty<*>): T = value
        operator fun setValue(owner: Settings, property: KProperty<*>, to: T) {
            value = to
            prefs.edit().apply { put(to) }.apply()
        }
    }

    private fun pref(key: String, default: Boolean) = Pref(prefs.getBoolean(key, default)) { putBoolean(key, it) }
    private fun pref(key: String, default: Int) = Pref(prefs.getInt(key, default)) { putInt(key, it) }
    private fun pref(key: String, default: Float) = Pref(prefs.getFloat(key, default)) { putFloat(key, it) }
    /** A letter, kept as a string. */
    private fun pref(key: String, default: Char) =
        Pref(prefs.getString(key, default.toString())!!.first()) { putString(key, it.toString()) }
    /** One of an enum's values, kept by its name (a name it no longer has: the default). */
    private inline fun <reified E : Enum<E>> pref(key: String, default: E) =
        Pref(enumValues<E>().firstOrNull { it.name == prefs.getString(key, null) } ?: default) { putString(key, it.name) }

    companion object {
        const val FIT = 0
        const val STRETCH = 1
        const val CROP = 2
        const val SCALE_MIN = 0.2f
        const val SCALE_MAX = 1.5f
        const val EYE_SHIFT_MAX = 0.08f
        const val EYE_OFFSET_X_MAX = 0.1f
        const val EYE_OFFSET_Y_MAX = 0.2f
        const val GAIN_MAX = 45f

        /**
         * The window brightness (0..1, in light) for [level] along a brightness slider (0..1), by the curve Android's
         * own slider follows (SettingsLib's BrightnessUtils.convertGammaToLinear: the HLG curve, inverted). So 50%
         * here looks like 50% there, and the slider's lower half is not all lost in the dark: 50% is 1/12 of the light.
         */
        fun screenBrightness(level: Float): Float {
            val v = level.coerceIn(0f, 1f)
            val hlg = if (v <= HLG_R) (v / HLG_R).let { it * it } else exp((v - HLG_C) / HLG_A) + HLG_B
            return (hlg / 12f).coerceIn(0f, 1f)
        }

        // the HLG curve's constants (ITU-R BT.2100), as BrightnessUtils has them
        private const val HLG_R = 0.5f
        private const val HLG_A = 0.17883277f
        private const val HLG_B = 0.28466892f
        private const val HLG_C = 0.55991073f
    }
}
