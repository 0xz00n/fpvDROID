package com.fpvdroid.app

import android.os.ParcelFileDescriptor
import android.view.Surface

/**
 * What the app asks of its native side: the radio and the screen. In the app this is [Native]; a test, which
 * cannot load the library, puts a stand-in in [Engine.standIn] before the activity starts.
 */
interface Engine {
    // The calls that send the picture elsewhere end a DVR clip being made ([Clip.stopping]) before they do: close,
    // scan, watch of another channel or as HDZero, idle, sweep, streamTest.
    fun init(logPath: String)
    /** USB 2 -> 3 switch on this fd: "requested" means the adapter is re-enumerating now. */
    fun usb3Switch(fd: Int): String
    /** Blocking (~2 s). Returns "" on success, else a message. */
    fun open(fd: Int): String
    fun close()
    fun superspeed(): Boolean
    /**
     * Sweep the bands for video (analog, then HDZero on its channels where something wide is on the air); then watch
     * [preferHz] if it was found (0: the channel watched before), as HDZero if [hdzero] says so and it was found as
     * that; else the strongest.
     */
    fun scan(preferHz: Double, hdzero: Boolean)
    /**
     * [fresh]: another channel (the old picture goes at once), not the same one again after a settings change.
     * [hdzero]: decoded as HDZero, else as analog video.
     */
    fun watch(hz: Double, fresh: Boolean, hdzero: Boolean)
    /** Stop decoding (the adapter stays open). */
    fun idle()
    /** Sweep [loHz]..[hiHz] over and over for the spectrum page, until the next mode call. No picture meanwhile. */
    fun sweep(loHz: Double, hiHz: Double)
    /** What sweeps and scans have seen of [loHz]..[hiHz], as JSON (native/radio/radio.h, Radio::spectrum_json). */
    fun spectrum(loHz: Double, hiHz: Double): String
    fun streamTest(rateSel: Int, seconds: Double)
    // A setter that returns a Boolean sets something a watch only takes when it starts: true when that changed,
    // so that a channel being watched has to be watched again ([watch], not fresh) to have it.
    /**
     * The rate watch uses (1 = 40 MS/s, 2 = 20 MS/s), and whether a watch at 40 [fallsBack] to 20 when it keeps
     * dropping out ([SampleRate]). A change of either also clears a 20 MS/s fallback.
     */
    fun setWatchRate(rateSel: Int, fallsBack: Boolean): Boolean
    /** Gain: fixed, in dB; below 0, chosen by the radio (it goes down while the stream is clipped). Never the chip's own. */
    fun setGain(db: Double): Boolean
    /** What a watch does with the two antennas ([Diversity.code]: 1 combined, 2 the cleaner). At once. */
    fun setDiversity(mode: Int)
    /**
     * HDZero's OSD: the goggles' font (BTFL_000.bmp as [android.graphics.Bitmap.getPixels] gives it, [w] x [h]), which
     * the radio draws the flight controller's characters with, over the picture (native/dsp/hdz/osd_draw.h). False: it
     * did not take it.
     */
    fun setOsdFont(argb: IntArray, w: Int, h: Int): Boolean
    /** HDZero's OSD drawn over the picture (on by default, once there is a font). At once. */
    fun setOsd(on: Boolean)
    /**
     * HDZero: blocks received badly are read again to fit the picture around them, or keep the picture before, instead
     * of flashing (on by default: native/dsp/hdz/blocks.h Hide). At once.
     */
    fun setHdzHide(on: Boolean)
    /** Hardware centre beside the channel (off the chip's DC point). */
    fun setOffsetTuning(on: Boolean): Boolean
    /**
     * What the chip's DC filter does to a picture with the DC point in it, undone in the samples
     * (native/dsp/dc_restore.h). At once. Off: the samples as they came, and the work saved.
     */
    fun setBlindSpotRepair(on: Boolean)
    /** The decoder's picture switches. At once. */
    fun setPicture(picture: PictureOpts)
    /**
     * How old the picture is on screen, over the last second, as JSON (native/render/latency.h, Screen::latency_json):
     * from the adapter taking the picture's top / bottom line to the screen. "{}" or zeros: nothing measured.
     */
    fun latency(): String = "{}"
    /**
     * How many times the picture has come up on screen or gone (to the colour bars): odd while there is one. The
     * DVR reads it as a [PictureFeed].
     */
    fun pictureGeneration(): Long
    /**
     * The display's refresh rate, each time it changes: [latency] takes it where the display's own timing is out of
     * date (front-buffer drawing).
     */
    fun setDisplayRefresh(hz: Float) {}
    /** How the picture is laid out on the Surface. At once. */
    fun setView(view: ViewOpts)
    /**
     * The menu's backdrop: black, with the picture moved into the menu's preview ([setPreview]). The picture moves
     * there and back over a moment, unless [now]. Where there is no picture, NO SIGNAL takes its place.
     */
    fun setBackdrop(on: Boolean, now: Boolean)
    /** Where the menu's preview is on the Surface, in pixels, and its corner radius: where [setBackdrop] puts the picture. */
    fun setPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float)
    /** What the card shown where there is no picture says: the chosen channel ("R8"), or "" for NO SIGNAL. */
    fun setCardLabel(label: String)
    /**
     * Save the next [seconds] of watched IQ as [prefix].pk48, .json and .seq (native/radio/recording.h). [samples]: a
     * file that takes the .pk48 instead, from where it stands ([CaptureZip]); this one may be closed at once.
     */
    fun record(seconds: Double, prefix: String, samples: ParcelFileDescriptor? = null)
    /**
     * How [record]'s recordings stand, as JSON ([RecordingProgress] reads it; native Radio::recording_json): the
     * radio open or not.
     */
    fun recording(): String
    /** What the radio says of itself, as JSON: [RadioStatus.parse] reads it. */
    fun status(): String
    /** The Surface to draw on (null: it is going away; returns once nothing draws on the old one). */
    fun setSurface(surface: Surface?)
    /** Draw again (the Surface changed size). */
    fun redraw()
    /** Debug: a moving test picture in place of video (no adapter needed), for looking at the screen side alone. */
    fun testCard(on: Boolean) {}
    /**
     * Debug: a switch by name. KP_CONCEAL, KP_FAST_CPUS and the decoder's helps (kDecoderHelps in
     * native/radio/decoder_helps.h) are the radio's own ("0" turns one off); KP_FRONT_BUFFER ("0": no front-buffer
     * drawing), KP_PRESENT_ALIGN and KP_PRESENT_MARGIN_US (how strips go up without it) the screen's
     * (native/render/screen.h). Any other is an environment variable for wifi-sdr / devourer, in place from the next
     * open ("" removes it).
     */
    fun setDebugEnv(key: String, value: String) {}
    /** Keep the picture on screen, dimmed once stale, for up to [ms] (through a close and reopen); the next frame ends it. */
    fun holdPicture(ms: Int) {}
    fun log(msg: String)

    companion object {
        @Volatile var standIn: Engine? = null
        fun get(): Engine = standIn ?: Native
    }
}

/**
 * The decoder's picture switches (PictureOpts in native/dsp/video.h). [comb]: the picture's colour told from its
 * brightness by a comb over three lines (sharper, no rainbow fringes). [holdFrames]: a line torn by interference, or
 * lost in a dropout, shown as the picture before had it, for 1 or 2 frames in a row at most (0: not at all; a little
 * more decode CPU).
 * [noiseFilter]: a signal's noise taken out of the picture's level parts, colour and brightness (with the comb filter;
 * more decode CPU while the signal is noisy). [weakSignal]: a weak signal's carrier followed ahead of the discriminator
 * (native/dsp/carrier_track.h): shapes come out of the static, some fine detail goes (more CPU while the signal is
 * weak).
 * [strips]: low latency, each part of the picture on screen as soon as its lines are decoded instead of a whole
 * picture at a time (from the next field), and drawn straight into the buffer the display shows where the phone
 * can (native/render/front_buffer.h). [autoLevels]: black and white at the camera's own range, learned from the
 * picture (native/dsp/picture_levels.h); off, the standard's levels.
 */
data class PictureOpts(
    val comb: Boolean, val smoothLines: Boolean, val holdFrames: Int, val strips: Boolean, val autoLevels: Boolean,
    val noiseFilter: Boolean, val weakSignal: Boolean,
)

/**
 * How the picture is laid out on the Surface (ViewOpts in native/render/video_renderer.h): [aspect] the shape it is
 * shown at, [fit] Settings.FIT, STRETCH or CROP, [scale] its size against what [fit] gives. With [goggles], twice,
 * side by side; without, once.
 */
data class ViewOpts(val aspect: Float, val fit: Int, val scale: Float, val goggles: Goggles? = null)

/** The two pictures lined up with the goggles' lenses, in fractions of the screen's width (offsetY: of its height). */
data class Goggles(
    val eyeShift: Float,   // each picture moved toward the middle (+) or away (-)
    val offsetX: Float,    // both moved right (+) or left (-)
    val offsetY: Float,    // both moved up (+) or down (-)
)

/** The native radio and screen (native/jni/fpvdroid_jni.cpp). */
object Native : Engine {
    init { System.loadLibrary("fpvdroid") }

    external override fun init(logPath: String)
    external override fun usb3Switch(fd: Int): String
    external override fun open(fd: Int): String
    external override fun close()
    external override fun superspeed(): Boolean
    external override fun scan(preferHz: Double, hdzero: Boolean)
    external override fun watch(hz: Double, fresh: Boolean, hdzero: Boolean)
    external override fun idle()
    external override fun sweep(loHz: Double, hiHz: Double)
    external override fun spectrum(loHz: Double, hiHz: Double): String
    external override fun streamTest(rateSel: Int, seconds: Double)
    external override fun setWatchRate(rateSel: Int, fallsBack: Boolean): Boolean
    external override fun setGain(db: Double): Boolean
    external override fun setDiversity(mode: Int)
    external override fun setOsdFont(argb: IntArray, w: Int, h: Int): Boolean
    external override fun setOsd(on: Boolean)
    external override fun setHdzHide(on: Boolean)
    external override fun setOffsetTuning(on: Boolean): Boolean
    external override fun setBlindSpotRepair(on: Boolean)
    override fun setPicture(picture: PictureOpts) =
        setPicture(picture.comb, picture.smoothLines, picture.holdFrames, picture.strips, picture.autoLevels,
            picture.noiseFilter, picture.weakSignal)
    /** [setPicture] as JNI takes it. */
    private external fun setPicture(
        comb: Boolean, smoothLines: Boolean, holdFrames: Int, strips: Boolean, autoLevels: Boolean,
        noiseFilter: Boolean, weakSignal: Boolean,
    )
    external override fun latency(): String
    external override fun pictureGeneration(): Long
    external override fun setDisplayRefresh(hz: Float)
    override fun setView(view: ViewOpts) {
        val g = view.goggles
        setView(view.aspect, view.fit, view.scale, g != null, g?.eyeShift ?: 0f, g?.offsetX ?: 0f, g?.offsetY ?: 0f)
    }
    /** [setView] as JNI takes it: [stereo] for goggles, the rest of them 0 without. */
    private external fun setView(aspect: Float, fit: Int, scale: Float, stereo: Boolean, eyeShift: Float, offsetX: Float,
                                 offsetY: Float)
    external override fun setBackdrop(on: Boolean, now: Boolean)
    external override fun setPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float)
    external override fun setCardLabel(label: String)
    override fun record(seconds: Double, prefix: String, samples: ParcelFileDescriptor?) =
        record(seconds, prefix, samples?.fd ?: -1)
    /** [record] as JNI takes it: [fd] -1 for none. */
    private external fun record(seconds: Double, prefix: String, fd: Int)
    external override fun recording(): String
    external override fun status(): String
    external override fun setSurface(surface: Surface?)
    external override fun redraw()
    external override fun testCard(on: Boolean)
    external override fun setDebugEnv(key: String, value: String)
    external override fun holdPicture(ms: Int)
    external override fun log(msg: String)
}
