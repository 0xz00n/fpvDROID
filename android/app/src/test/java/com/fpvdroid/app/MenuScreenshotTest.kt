package com.fpvdroid.app

import android.app.Activity
import android.content.Context
import android.content.res.Configuration
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import android.os.Looper
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import org.robolectric.shadows.ShadowChoreographer
import java.io.File
import java.time.Duration
import kotlin.math.roundToInt

/**
 * Renders [MenuView] off screen to PNGs, for looking at the menu without a device.
 * The menu is laid over black, as the screen behind it is, with a stand-in for the picture where the preview is
 * (on the phone the native screen draws the real one there, through the hole in the rail's panel).
 *
 *   gradle testDebugUnitTest --tests com.fpvdroid.app.MenuScreenshotTest -Pshots=/some/dir
 *
 * Without -Pshots the PNGs go to app/build/menu-shots.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35])
class MenuScreenshotTest {
    private val outDir: File by lazy {
        File(System.getProperty("fpvdroid.shots") ?: "build/menu-shots").also { it.mkdirs() }
    }

    /** Hears where the preview is, and whether a slider has the picture full size, and nothing else. */
    private class Quiet : MenuView.Listener {
        val preview = RectF()
        var radius = 0f
        var peeking = false
        override fun onTune() {}
        override fun onScan() {}
        override fun onRecord() {}
        override fun onView() {}
        override fun onPicture() {}
        override fun onSignal() {}
        override fun onPeek(on: Boolean) { peeking = on }
        override fun onStatusAction() {}
        override fun onClose() {}
        override fun onPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float) {
            preview.set(left.toFloat(), top.toFloat(), right.toFloat(), bottom.toFloat())
            this.radius = radius
        }
    }

    /**
     * A sky over a field where the picture is, so that it can be told from the panels: in the preview, or the whole
     * screen while a slider is held (a peek), or with the menu closed where the view settings put it ([full]).
     */
    private fun standIn(c: Canvas, at: Quiet, whole: Boolean, full: Box? = null) {
        val where = if (full != null) RectF(full.left, full.top, full.right, full.bottom)
            else if (whole) RectF(0f, 0f, c.width.toFloat(), c.height.toFloat()) else at.preview
        if (where.isEmpty) return
        val p = Paint(Paint.ANTI_ALIAS_FLAG)
        p.shader = LinearGradient(0f, where.top, 0f, where.bottom, Color.rgb(70, 140, 200), Color.rgb(150, 110, 60),
            Shader.TileMode.CLAMP)
        val r = if (whole || full != null) 0f else at.radius
        c.drawRoundRect(where, r, r, p)
    }

    private val live = MenuState(
        tone = Tone.LIVE, headline = "R4 · 5769 MHz", detail = "NTSC · 60 fps · 27 dB", radioReady = true, locked = true,
        found = listOf(Found(5769.2, "R4", 31f, "NTSC"), Found(5843.0, "R6", 22f, "NTSC"), Found(5760.4, "F2", 12f, "PAL")),
        stats = "USB 3 · 40 MS/s · processing 46% · 0 dropped · 0 restarts",
        info = WatchInfo("R4", 5769, offsetMhz = 0.3, format = "NTSC", snrA = 27.0, reception = Reception.Lock(98),
            usb = 100, rateMsps = 40, gainDb = 30, load = 46, phone = PhoneReading(54, 36.4)),
    )
    /** The same watch with two antennas on Best (B in use), and an HDZero one on Combine with a little lost. */
    private val liveBest = live.copy(record = RecordState.Ready(VideoStd.NTSC),
        info = live.info!!.copy(snrA = 19.0, snrB = 24.0, using = 1))
    private val liveHdzero = live.copy(record = RecordState.Recording(VideoStd.HDZERO_720P60, since = -42_000),
        info = WatchInfo("F4", 5800, offsetMhz = 0.04, format = "HDZero 720p60", snrA = 21.0, snrB = 17.0,
            reception = Reception.Corrupt(37.0 / 21600), usb = 99, rateMsps = 40, gainDb = 27, load = 71, phone = PhoneReading(54, 36.4), hdzero = true))
    /** A weak, struggling watch: what is low in amber, what is bad in red. */
    private val liveWeak = live.copy(record = RecordState.Ready(VideoStd.NTSC), info = WatchInfo("R4", 5769, offsetMhz = -2.4,
        format = "NTSC", snrA = 9.0, snrB = 13.0, using = 1, reception = Reception.Lock(71), usb = 93,
        rateMsps = 20, fellBack = true, gainDb = 36, load = 96, phone = PhoneReading(15, 39.2)))

    /** A bare activity that draws larger on a tablet, as [MainActivity] does. */
    class MenuActivity : Activity() {
        override fun attachBaseContext(base: Context) {
            super.attachBaseContext(base)
            drawLargerOnATablet()
        }
    }

    private fun shoot(name: String, tab: Tab, state: MenuState, w: Int, h: Int, setup: Settings.() -> Unit = {},
                      then: (MenuView) -> Unit = {}) {
        val activity = Robolectric.buildActivity(MenuActivity::class.java).setup().get()
        val prefs = activity.getSharedPreferences("t-$name", Context.MODE_PRIVATE)
        prefs.edit().clear().commit()
        val settings = Settings(prefs).apply(setup)
        val quiet = Quiet()
        val menu = MenuView(activity, settings, quiet)
        activity.setContentView(menu)
        menu.render(state)
        menu.showTab(tab, animate = false)
        shadowOf(Looper.getMainLooper()).idle()
        layout(menu, w, h)
        shadowOf(Looper.getMainLooper()).idle()
        layout(menu, w, h)
        then(menu)
        shadowOf(Looper.getMainLooper()).idleFor(java.time.Duration.ofMillis(600))   // let a fade finish
        // the menu on its own, as the window has it (see-through in the rail panel's hole), then over the
        // black screen and the stand-in, as the compositor lays the window over the video
        val window = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        window.eraseColor(Color.TRANSPARENT)
        menu.draw(Canvas(window))
        val bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.BLACK)
        val canvas = Canvas(bitmap)
        // closed: the picture full, where the view settings put it on the screen
        standIn(canvas, quiet, whole = quiet.peeking, full = if (menu.isOpen) null
            else pictureBox(w.toFloat(), h.toFloat(), settings.view))
        canvas.drawBitmap(window, 0f, 0f, null)
        File(outDir, "$name.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
    }

    private fun layout(v: View, w: Int, h: Int) {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY))
        v.layout(0, 0, w, h)
    }

    private val tuned: Settings.() -> Unit = { band = 'R'; channelMhz = 5769 }
    private val hdzeroF4: Settings.() -> Unit = { band = 'F'; channelMhz = 5800; hdzero = true }

    // ---------------------------------------------------------------- phone, 2400 x 1080 at 420 dpi
    @Test @Config(qualifiers = PHONE)
    fun channelLive() = shoot("channel_live", Tab.CHANNEL, live, 2400, 1080, tuned)

    /** After a sweep that found a Wi-Fi network in use on R3 (chosen) and DJI on R6: their tiles have a dot. */
    @Test @Config(qualifiers = PHONE)
    fun channelSwept() = shoot("channel_swept", Tab.CHANNEL, live.copy(spectrum = sweptOver), 2400, 1080, { tuned(); channelMhz = 5732 })

    /** ... and the longest there is to say, on a small screen. */
    @Test @Config(qualifiers = SMALL)
    fun smallChannelBlindSpot() = shoot("small_channel_blind_spot", Tab.CHANNEL, live.copy(spectrum = sweptOver), 1600, 720,
        { hdzeroF4(); channelMhz = 5769 })

    private val sweptOver = Spectrum(5635.0, 1.0, FloatArray(320), emptyList(), atMhz = 5700.0, sweeps = 1, signals = listOf(
        Signal(5735.0, 5755.0, SignalKind.WIFI, "Wi-Fi 149"), Signal(5830.0, 5849.0, SignalKind.DJI, "DJI")))

    /** HDZero on the Channel tab: the band picker is its own, Raceband's twelve channels in three rows (F4 chosen). */
    @Test @Config(qualifiers = PHONE)
    fun channelHdzero() = shoot("channel_hdzero", Tab.CHANNEL, live, 2400, 1080, hdzeroF4)

    /** HDZero's Lowband on the Channel tab: L1-L8, two rows as an analog band's (L3 chosen). */
    @Test @Config(qualifiers = PHONE)
    fun channelHdzeroLowband() = shoot("channel_hdzero_lowband", Tab.CHANNEL, live, 2400, 1080,
        { band = 'L'; channelMhz = 5436; hdzero = true })

    @Test @Config(qualifiers = PHONE)
    fun channelScanning() = shoot("channel_scanning", Tab.CHANNEL, MenuState(
        tone = Tone.BUSY, headline = "Scanning", detail = "Looking for video on every channel.", radioReady = true,
        scanning = true, scanStep = 7, scanSteps = 29), 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun channelNoAdapter() = shoot("channel_noadapter", Tab.CHANNEL, MenuState(
        tone = Tone.IDLE, headline = "No adapter", detail = "Plug the Wi-Fi adapter into the phone's USB port."), 2400, 1080)

    @Test @Config(qualifiers = PHONE)
    fun channelError() = shoot("channel_error", Tab.CHANNEL, MenuState(
        tone = Tone.WARN, headline = "Trying again",
        detail = "The radio didn't start.", action = "Try now",
        stats = "The radio didn't start.\nbulk transfer timed out while loading firmware"), 2400, 1080)

    /** The same trouble on the Signal tab: the status line's words again, and the radio's own under them. */
    @Test @Config(qualifiers = PHONE)
    fun signalError() = shoot("signal_error", Tab.SIGNAL, MenuState(
        tone = Tone.WARN, headline = "Trying again", detail = "The radio didn't start.", action = "Try now",
        stats = "The radio didn't start.\nbulk transfer timed out while loading firmware"), 2400, 1080)

    /** Nothing to say along the top: the name of the app there instead. */
    @Test @Config(qualifiers = PHONE)
    fun channelQuiet() = shoot("channel_quiet", Tab.CHANNEL, MenuState(tone = Tone.BUSY, headline = "Working", radioReady = true),
        2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun view() = shoot("view", Tab.VIEW, live, 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun viewPeek() = shoot("view_peek", Tab.VIEW, live, 2400, 1080, { tuned(); scale = 0.8f }) { it.peekSizeRow(true) }

    /** The menu closed, the phone falling behind: its status line stays, over the picture. */
    @Test @Config(qualifiers = PHONE)
    fun closedOverloaded() = shoot("closed_overloaded", Tab.CHANNEL, live.copy(tone = Tone.WARN,
        detail = str(R.string.overload_advice)), 2400, 1080, tuned) { it.close() }

    /** The menu closed with something to do: the action is there too. */
    @Test @Config(qualifiers = PHONE)
    fun closedError() = shoot("closed_error", Tab.CHANNEL, MenuState(tone = Tone.ERROR, headline = "Adapter problem",
        detail = "The radio didn't start. ${str(R.string.link_replug)}", action = "Try again"), 2400, 1080, tuned) { it.close() }

    /** The menu closed (the info section comes with its layout), as on the phone after its fade. */
    private fun closed(w: Int, h: Int): (MenuView) -> Unit = {
        it.close()
        layout(it, w, h)
    }

    /** The menu closed, a 4:3 picture on a phone: the info section a column in the black bar on its left. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreen() = shoot("full_screen", Tab.CHANNEL, liveBest, 2400, 1080, tuned, closed(2400, 1080))

    /** A clip being recorded: the button's square. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenRecording() = shoot("full_screen_recording", Tab.CHANNEL,
        live.copy(record = RecordState.Recording(VideoStd.NTSC, since = 0)), 2400, 1080, tuned, closed(2400, 1080))

    /** Info Minimal: the channel, the antennas, the picture's share, the battery. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenMinimal() = shoot("full_screen_minimal", Tab.CHANNEL, liveBest, 2400, 1080,
        { tuned(); infoDetail = InfoDetail.MINIMAL }, closed(2400, 1080))

    /** Info None: the Record button alone. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenNoInfo() = shoot("full_screen_no_info", Tab.CHANNEL, liveBest, 2400, 1080,
        { tuned(); infoDetail = InfoDetail.NONE }, closed(2400, 1080))

    /** A 16:9 picture: half the bar, the column still in it. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenWide() = shoot("full_screen_wide", Tab.CHANNEL, liveBest, 2400, 1080, { tuned(); wide = true }, closed(2400, 1080))

    /** An HDZero watch recorded on a small phone at 16:9: the column at its longest words, in the narrowest bar. */
    @Test @Config(qualifiers = SMALL)
    fun smallFullScreenHdzero() = shoot("small_full_screen_hdzero", Tab.CHANNEL, liveHdzero, 1600, 720,
        { hdzeroF4(); hdzWide = true }, closed(1600, 720))

    /** A picture that fills the screen (Crop): no black to keep to, the section a line over its foot. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenCrop() = shoot("full_screen_crop", Tab.CHANNEL, liveBest, 2400, 1080, { tuned(); fit = Settings.CROP },
        closed(2400, 1080))

    /** A picture made smaller: black all round, the section a line under it. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenSmaller() = shoot("full_screen_smaller", Tab.CHANNEL, liveBest, 2400, 1080, { tuned(); scale = 0.8f },
        closed(2400, 1080))

    /** A weak signal on a phone falling behind: the advice along the top, the figures that are low in amber or red. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenWeak() = shoot("full_screen_weak", Tab.CHANNEL, liveWeak.copy(tone = Tone.WARN,
        detail = str(R.string.overload_advice)), 2400, 1080, tuned, closed(2400, 1080))

    /** The weak watch on a small phone at 16:9, the bars at their narrowest. */
    @Test @Config(qualifiers = SMALL)
    fun smallFullScreenWeakWide() = shoot("small_full_screen_weak_wide", Tab.CHANNEL, liveWeak, 1600, 720,
        { tuned(); wide = true }, closed(1600, 720))

    /** The phone falling behind: the advice along the top as before, the section beside the picture. */
    @Test @Config(qualifiers = PHONE)
    fun fullScreenOverloaded() = shoot("full_screen_overloaded", Tab.CHANNEL, liveBest.copy(tone = Tone.WARN,
        detail = str(R.string.overload_advice)), 2400, 1080, tuned, closed(2400, 1080))

    /** A tablet: beside a 4:3 picture a column, under a 16:9 one a line in a bar only just high enough. */
    @Test @Config(qualifiers = TABLET)
    fun tabletFullScreen() = shoot("tablet_full_screen", Tab.CHANNEL, liveBest, 2560, 1600, tuned, closed(2560, 1600))

    @Test @Config(qualifiers = TABLET)
    fun tabletFullScreenWide() = shoot("tablet_full_screen_wide", Tab.CHANNEL, liveHdzero, 2560, 1600,
        { hdzeroF4(); hdzWide = true }, closed(2560, 1600))

    /** An unfolded foldable: a line in the bar under the picture. */
    @Test @Config(qualifiers = FOLD)
    fun foldFullScreen() = shoot("fold_full_screen", Tab.CHANNEL, liveBest, 2152, 2076, tuned, closed(2152, 2076))

    /** The hint shown when the picture is tapped. */
    @Test @Config(qualifiers = PHONE)
    fun hint() {
        val activity = Robolectric.buildActivity(Activity::class.java).setup().get()
        val hint = PictureButton(activity, "MENU")
        hint.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED)
        hint.layout(0, 0, hint.measuredWidth, hint.measuredHeight)
        val bitmap = Bitmap.createBitmap(hint.measuredWidth, hint.measuredHeight, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.TRANSPARENT)
        hint.draw(Canvas(bitmap))
        File(outDir, "hint.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
    }

    @Test @Config(qualifiers = PHONE)
    fun viewGoggles() = shoot("view_goggles", Tab.VIEW, live, 2400, 1080, {
        tuned(); goggles = true; wide = true; fit = Settings.CROP; gogglesScale = 0.85f; eyeSpacing = 0.3f; eyeOffsetY = 0.2f
    })

    /** A brightness of the picture's own: its value's row under the choice. */
    @Test @Config(qualifiers = PHONE)
    fun viewBrightness() = shoot("view_brightness", Tab.VIEW, live, 2400, 1080, {
        tuned(); brightnessSet = true; brightness = 0.8f
    })

    @Test @Config(qualifiers = PHONE)
    fun picture() = shoot("picture", Tab.PICTURE, live, 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun pictureAnalog() = shoot("picture_analog", Tab.PICTURE, live, 2400, 1080, tuned) { section(it, R.string.system_analog) }

    @Test @Config(qualifiers = PHONE)
    fun pictureHdzero() = shoot("picture_hdzero", Tab.PICTURE, live, 2400, 1080, hdzeroF4) { section(it, R.string.system_hdzero) }

    /** The Picture tab's section [title] opened by a tap on its heading, and scrolled to as it then is. */
    private fun section(menu: MenuView, title: Int) {
        viewsIn(menu).filterIsInstance<SectionArrow>().first { it.contentDescription == menu.context.getString(title) }.performClick()
        layout(menu, 2400, 1080)
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600))   // the scroll
        layout(menu, 2400, 1080)
    }

    @Test @Config(qualifiers = PHONE)
    fun signal() = shoot("signal", Tab.SIGNAL, live, 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun dvr() = shoot("dvr", Tab.DVR, live, 2400, 1080, { tuned(); dvrMic = true })

    @Test @Config(qualifiers = PHONE)
    fun signalDiversity() = shoot("signal_diversity", Tab.SIGNAL, live.copy(
        stats = "USB 3 · 40 MS/s · processing 58% · 0 dropped · 0 restarts\nAntenna A 24 dB · B 19 dB · together 26 dB"),
        2400, 1080, { tuned(); diversity = Diversity.COMBINE })

    @Test @Config(qualifiers = PHONE)
    fun signalDiversityBest() = shoot("signal_diversity_best", Tab.SIGNAL, live.copy(
        stats = "USB 3 · 40 MS/s · processing 41% · 0 dropped · 0 restarts\nAntenna A 24 dB · B 19 dB · using A"),
        2400, 1080, { tuned(); diversity = Diversity.BEST })

    @Test @Config(qualifiers = PHONE)
    fun signalManualGain() = shoot("signal_gain", Tab.SIGNAL, live, 2400, 1080, { tuned(); gainAuto = false; gainDb = 24f })

    @Test @Config(qualifiers = PHONE)
    fun signalDeveloperOptions() = shoot("signal_dev", Tab.SIGNAL, live, 2400, 1080, { tuned(); diversity = Diversity.COMBINE }) { menu ->
        devOptions(menu, 2400, 1080, live.copy(dev = DevState(CaptureState.Capturing("rec-20261217-134602", 1.2, 5.0),
            LogsState.Saved("fpvdroid-log-20261217-134540.txt"))))
    }

    @Test @Config(qualifiers = PHONE)
    fun signalUsbCheck() = shoot("signal_usb_check", Tab.SIGNAL, live, 2400, 1080, tuned) { menu ->
        devOptions(menu, 2400, 1080, live.copy(usbCheck = UsbCheckState.Saved("40 MS/s: drops in 7 of 60 s. " +
            "20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20), "fpvdroid-usb-check-20261223-134540.txt")), foot = false)
    }

    @Test @Config(qualifiers = SMALL)
    fun smallSignalUsbCheck() = shoot("small_signal_usb_check", Tab.SIGNAL, live, 1600, 720, tuned) { menu ->
        devOptions(menu, 1600, 720, MenuState(tone = Tone.BUSY, headline = "USB check", usbCheck = UsbCheckState.Measuring(40, 23)),
            foot = false)
    }

    @Test @Config(qualifiers = PHONE)
    fun signalDeveloperOptionsRepeating() = shoot("signal_dev_repeat", Tab.SIGNAL, live, 2400, 1080, tuned) { menu ->
        devOptions(menu, 2400, 1080, live.copy(dev = DevState(CaptureState.Saved("rec-20261217-134602.zip", 590_000_000, true),
            series = Series(5.0, nth = 3))))
    }

    /** The Signal tab's Developer options opened, saying what [state] has, and the page scrolled to its [foot], or the button at its top. */
    private fun devOptions(menu: MenuView, w: Int, h: Int, state: MenuState, foot: Boolean = true) {
        val button = viewsIn(menu).filterIsInstance<PillButton>().first { it.text.toString() == menu.context.getString(R.string.dev_options) }
        button.performClick()
        menu.render(state)
        layout(menu, w, h)
        shadowOf(Looper.getMainLooper()).idle()
        val page = button.parent.parent as View   // the button is in a row with the version
        val scroller = page.parent as android.widget.ScrollView
        scroller.scrollTo(0, if (foot) page.height - scroller.height else (button.parent as View).top)
    }

    /** A band picture as the radio draws it: the floor at 0 dB with a little noise, a hump for each carrier. */
    private fun spectrumOf(vararg carriers: Carrier, at: Double = 0.0, sweeps: Int = 2, lo: Int = 5635, hi: Int = 5955,
                           signals: List<Signal> = emptyList()): Spectrum {
        val rnd = java.util.Random(7)
        val db = FloatArray((hi - lo) * 2 + 1) { i ->
            val f = lo + i * 0.5
            var v = (rnd.nextGaussian() * 0.7).toFloat()
            for (c in carriers) {
                val off = (f - c.mhz) / (c.widthMhz / 2)
                // digital (18 MHz and wider): a flat top with steep sides; FM video: a broad hump with the sync tip's
                // shoulder on one side
                val hump = if (c.widthMhz >= 18) c.snrDb * Math.exp(-Math.pow(Math.abs(off), 8.0) * 1.2)
                else c.snrDb * Math.exp(-off * off * 1.6) + 0.25 * c.snrDb * Math.exp(-(off + 0.7) * (off + 0.7) * 6)
                v = maxOf(v, (hump + rnd.nextGaussian() * 0.6).toFloat())
            }
            v
        }
        return Spectrum(lo.toDouble(), 0.5, db, carriers.toList(), at, 33.0, sweeps, signals)
    }

    private val onAir = arrayOf(Carrier(5658.4, 11.0, 18f), Carrier(5712.0, 9.0, 9f), Carrier(5769.2, 13.0, 31f), Carrier(5880.6, 12.0, 24f))

    private val sweeping = MenuState(tone = Tone.BUSY, headline = "Spectrum", detail = "Picture paused while sweeping.",
        radioReady = true, sweeping = true, spectrum = spectrumOf(*onAir, at = 5805.0))

    @Test @Config(qualifiers = PHONE)
    fun spectrumSweeping() = shoot("spectrum_sweeping", Tab.SPECTRUM, sweeping, 2400, 1080, tuned)

    /** A channel picked on it: the sweep is over, the last one stays, the picked channel is marked. */
    @Test @Config(qualifiers = PHONE)
    fun spectrumPicked() = shoot("spectrum_picked", Tab.SPECTRUM, live.copy(spectrum = spectrumOf(*onAir)), 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun spectrumFirstPass() = shoot("spectrum_first_pass", Tab.SPECTRUM, sweeping.copy(spectrum = Spectrum(5635.0, 0.5,
        spectrumOf(*onAir).db.mapIndexed { i, v -> if (i < 260) v else Float.NaN }.toFloatArray(), emptyList(), 5770.0, 33.0, 0)),
        2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun spectrumNothing() = shoot("spectrum_nothing", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(at = 5700.0)), 2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun spectrumLowBand() = shoot("spectrum_lowband", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(
        Carrier(5473.3, 12.0, 22f), at = 5500.0, lo = 5340, hi = 5640)), 2400, 1080, { band = 'L'; channelMhz = 5436 })

    /** A field with everything flying: analog on R1, DJI V1/V2 on CH3 and CH8, HDZero on F4 (and R7), O4 on its CH1. */
    private val mixed = arrayOf(Carrier(5658.4, 11.0, 18f), Carrier(5735.1, 19.0, 26f), Carrier(5768.6, 19.0, 22f),
        Carrier(5800.3, 17.0, 29f), Carrier(5839.2, 19.0, 15f), Carrier(5880.4, 17.0, 24f))

    @Test @Config(qualifiers = PHONE)
    fun spectrumDji() = shoot("spectrum_dji", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(*mixed, at = 5700.0)),
        2400, 1080, { tuned(); spectrumSystem = ChannelSystem.DJI })

    /** DJI V1/V2 pilots, one of them at 50 Mbps (40 MHz wide, its CH2 on the 25 Mbps CH4's frequency). */
    @Test @Config(qualifiers = PHONE)
    fun spectrumDji50() = shoot("spectrum_dji_50", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(
        Carrier(5658.4, 11.0, 18f), Carrier(5735.1, 19.0, 26f), Carrier(5770.2, 39.0, 21f), Carrier(5878.3, 19.5, 24f), at = 5850.0)),
        2400, 1080, { tuned(); spectrumSystem = ChannelSystem.DJI })

    @Test @Config(qualifiers = PHONE)
    fun spectrumDjiO4() = shoot("spectrum_dji_o4", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(*mixed, at = 5700.0)),
        2400, 1080, { tuned(); spectrumSystem = ChannelSystem.DJI; djiModel = 2 })

    @Test @Config(qualifiers = PHONE)
    fun spectrumHdzero() = shoot("spectrum_hdzero", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(*mixed, at = 5700.0)),
        2400, 1080, { tuned(); spectrumSystem = ChannelSystem.HDZERO })

    /** The same field as the radio judges it by itself: DJI by its frame, HDZero in its narrow mode by its flat block. */
    private val judged = arrayOf(Carrier(5658.4, 11.0, 18f), Carrier(5735.1, 19.0, 26f, SignalKind.DJI),
        Carrier(5768.6, 19.0, 22f, SignalKind.DJI), Carrier(5800.3, 17.0, 29f, SignalKind.HDZERO_NARROW),
        Carrier(5839.2, 19.0, 15f, SignalKind.DJI), Carrier(5880.4, 17.0, 24f, SignalKind.HDZERO_NARROW))

    @Test @Config(qualifiers = PHONE)
    fun spectrumJudged() = shoot("spectrum_judged", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(*judged, at = 5700.0)),
        2400, 1080, tuned)

    @Test @Config(qualifiers = PHONE)
    fun spectrumJudgedHdzero() = shoot("spectrum_judged_hdzero", Tab.SPECTRUM,
        sweeping.copy(spectrum = spectrumOf(*judged, at = 5700.0)), 2400, 1080, { tuned(); spectrumSystem = ChannelSystem.HDZERO })

    @Test @Config(qualifiers = SMALL)
    fun smallSpectrumHdzero() = shoot("small_spectrum_hdzero", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(*mixed)),
        1600, 720, { tuned(); spectrumSystem = ChannelSystem.HDZERO })

    /** HDZero's Lowband marked on the low band: an HDZero VTX on L5 as the radio judges it, analog video on L3. */
    @Test @Config(qualifiers = PHONE)
    fun spectrumHdzeroLowband() = shoot("spectrum_hdzero_lowband", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(
        Carrier(5436.2, 12.0, 20f), Carrier(5510.3, 27.0, 24f, SignalKind.HDZERO), at = 5500.0, lo = 5340, hi = 5640)),
        2400, 1080, { band = 'L'; channelMhz = 5436; spectrumSystem = ChannelSystem.HDZERO })

    private fun wifi(lo: Double, hi: Double, label: String, active: Boolean) = Signal(lo, hi, SignalKind.WIFI, label, active)

    /**
     * Wi-Fi seen beside analog on R1 and R4: a network in use on 149 (on the air on A7 too, a carrier the radio tags as
     * the network's: no chip of its own), an idle one on 173+177.
     */
    @Test @Config(qualifiers = PHONE)
    fun spectrumWifi() = shoot("spectrum_wifi", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(
        Carrier(5658.4, 11.0, 18f), Carrier(5745.2, 17.5, 21f, SignalKind.WIFI), Carrier(5769.2, 13.0, 31f), at = 5805.0,
        signals = listOf(wifi(5735.0, 5755.0, "Wi-Fi 149", true), wifi(5855.0, 5895.0, "Wi-Fi 173\u2013177", false)))),
        2400, 1080, tuned)

    /** Two networks side by side on a small phone (80 MHz on 132-144, 20 on 149): the second name drops a row. */
    @Test @Config(qualifiers = SMALL)
    fun smallSpectrumWifi() = shoot("small_spectrum_wifi", Tab.SPECTRUM, sweeping.copy(spectrum = spectrumOf(
        Carrier(5690.1, 72.0, 24f, SignalKind.WIFI), Carrier(5769.2, 13.0, 31f),
        signals = listOf(wifi(5650.0, 5730.0, "Wi-Fi 132\u2013144", true), wifi(5735.0, 5755.0, "Wi-Fi 149", false)))),
        1600, 720, tuned)

    @Test @Config(qualifiers = PHONE)
    fun spectrumNoAdapter() = shoot("spectrum_noadapter", Tab.SPECTRUM, MenuState(
        tone = Tone.IDLE, headline = "No adapter", detail = "Plug the Wi-Fi adapter into the phone's USB port."), 2400, 1080)

    // ---------------------------------------------------------------- small phone, 1600 x 720 at 320 dpi
    @Test @Config(qualifiers = SMALL)
    fun smallSpectrum() = shoot("small_spectrum", Tab.SPECTRUM, sweeping, 1600, 720, { band = 'B'; channelMhz = 5771 })

    @Test @Config(qualifiers = SMALL)
    fun smallChannel() = shoot("small_channel", Tab.CHANNEL, live, 1600, 720, tuned)

    @Test @Config(qualifiers = SMALL)
    fun smallPicture() = shoot("small_picture", Tab.PICTURE, live, 1600, 720, tuned)

    /** HDZero on the Channel tab: its Raceband's twelve channels in three rows (F4 chosen), on a short screen. */
    @Test @Config(qualifiers = SMALL)
    fun smallChannelHdzero() = shoot("small_channel_hdzero", Tab.CHANNEL, live, 1600, 720, hdzeroF4)

    /** A short screen and a long status: the line of the status along the top, the tabs and the preview all fit. */
    @Test @Config(qualifiers = SMALL)
    fun smallNoAdapter() = shoot("small_noadapter", Tab.CHANNEL, MenuState(
        tone = Tone.IDLE, headline = "No adapter", detail = "Plug the Wi-Fi adapter into the phone's USB port."), 1600, 720)

    @Test @Config(qualifiers = SMALL)
    fun smallError() = shoot("small_error", Tab.VIEW, MenuState(
        tone = Tone.WARN, headline = "Trying again",
        detail = "The adapter stopped sending data. ${str(R.string.link_replug)}",
        action = "Try now"), 1600, 720)

    /** Narrower still: the same screen with a camera cutout taking 68 dp of its width. */
    @Test @Config(qualifiers = "w732dp-h360dp-land-xhdpi")
    fun narrowView() = shoot("narrow_view", Tab.VIEW, MenuState(
        tone = Tone.IDLE, headline = "No adapter", detail = "Plug the Wi-Fi adapter into the phone's USB port."), 1464, 720,
        { goggles = true })

    /** The narrow screen's Channel tab with HDZero's twelve tiles: four to a row, as on every screen. */
    @Test @Config(qualifiers = "w732dp-h360dp-land-xhdpi")
    fun narrowChannelHdzero() = shoot("narrow_channel_hdzero", Tab.CHANNEL, live, 1464, 720, hdzeroF4)

    // ---------------------------------------------------------------- tablet, 2560 x 1600 at 320 dpi
    @Test @Config(qualifiers = TABLET)
    fun tabletChannel() = shoot("tablet_channel", Tab.CHANNEL, live, 2560, 1600, tuned)

    @Test @Config(qualifiers = TABLET)
    fun tabletSignal() = shoot("tablet_signal", Tab.SIGNAL, live, 2560, 1600, tuned)

    // ---------------------------------------------------------------- an unfolded foldable, 2152 x 2076 at 390 dpi
    @Test @Config(qualifiers = FOLD)
    fun foldChannel() = shoot("fold_channel", Tab.CHANNEL, live, 2152, 2076, tuned)

    @Test @Config(qualifiers = FOLD)
    fun foldSignal() = shoot("fold_signal", Tab.SIGNAL, live, 2152, 2076, tuned)

    /** The smallest tablets there are: 4:3, and wider. */
    @Test @Config(qualifiers = TABLET_600)
    fun smallTabletChannel() = shoot("small_tablet_channel", Tab.CHANNEL, live, 1600, 1200, tuned)

    @Test @Config(qualifiers = TABLET_600)
    fun smallTabletView() = shoot("small_tablet_view", Tab.VIEW, live, 1600, 1200, tuned)

    @Test @Config(qualifiers = SMALL_TABLET)
    fun smallTabletWideChannel() = shoot("small_tablet_wide_channel", Tab.CHANNEL, live, 1920, 1200, tuned)

    @Test @Config(qualifiers = SMALL_TABLET)
    fun smallTabletWidePicture() = shoot("small_tablet_wide_picture", Tab.PICTURE, live, 1920, 1200, tuned)

    /** A phone draws at the sizes given; a tablet a little larger, and the rail's tabs as much as they have room for. */
    @Test
    fun scaleOfEachScreen() {
        fun check(what: String, w: Int, h: Int, ui: Float, tabs: Float) {
            val screen = Configuration().apply {
                screenWidthDp = w
                screenHeightDp = h
                smallestScreenWidthDp = minOf(w, h)
            }
            assertEquals(what, ui, uiScale(screen), 1e-4f)
            assertEquals("$what: its tabs", tabs, tabScale(screen), 1e-4f)
        }
        check("a small phone", 800, 360, 1f, 1f)
        check("a large one", 997, 448, 1f, 1f)
        check("the smallest tablet", 960, 600, 1f, 568f / 470f)
        check("one in between", 1080, 675, 1.125f, 643f / 470f)
        check("a tablet: the tabs by its height", 1280, 800, 1.2f, 768f / 470f)
        check("a 4:3 tablet: by its width", 1024, 768, 1.2f, 1024f / 760f)
        check("a foldable, nearly square: by its width", 883, 851, 1.2f, 883f / 760f)
        check("a television: no more than twice", 1920, 1080, 1.2f, 2f)
    }

    /** But for the hole, which shows what is under it, the rail's panel is drawn as the card's ([rounded]) is. */
    @Test
    fun railPanelIsTheCardsWithAHole() {
        fun drawn(d: Drawable) = Bitmap.createBitmap(200, 100, Bitmap.Config.ARGB_8888).also {
            it.eraseColor(Color.BLUE)
            d.setBounds(0, 0, 200, 100)
            d.draw(Canvas(it))
        }
        val rail = drawn(RailPanel(Skin.PANEL, 22f, Skin.STROKE, 3).apply { hole(Rect(40, 20, 160, 80), 14f) })
        val card = drawn(rounded(Skin.PANEL, 22f, Skin.STROKE, 3))
        val levels = listOf<(Int) -> Int>(Color::red, Color::green, Color::blue, Color::alpha)
        for (y in 0 until 100) for (x in 0 until 200) if (x !in 39..160 || y !in 19..80) {
            // to the level, but on the round of a corner: a ring's is smoothed a little differently from a plain shape's
            val off = if ((x < 24 || x >= 176) && (y < 24 || y >= 76)) 16f else 0f
            for (of in levels) assertEquals("at $x, $y", of(card.getPixel(x, y)).toFloat(), of(rail.getPixel(x, y)).toFloat(), off)
        }
        assertEquals("the hole's top edge", Color.BLUE, rail.getPixel(100, 20))
        assertEquals("the hole's left edge", Color.BLUE, rail.getPixel(40, 50))
        assertEquals("its corner is round", Skin.PANEL, rail.getPixel(40, 20))
    }

    /**
     * Every frame of the menu's slide, open or closed, the listener hears where the preview is on the screen then, not
     * where the layout alone puts it (Piroman1200/Analog-SDR-FPV PR 154): once a frame, and with no layout.
     */
    @Test @Config(qualifiers = PHONE)
    fun previewFollowsTheSlide() {
        ShadowChoreographer.setPaused(true)   // frames come as the clock moves on, so the slide can be stepped through
        ShadowChoreographer.setFrameDelay(FRAME)
        val activity = Robolectric.buildActivity(MenuActivity::class.java).setup().get()
        val told = ArrayList<Int>()
        val menu = MenuView(activity, Settings(activity), object : MenuView.Listener by Quiet() {
            override fun onPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float) { told += top }
        })
        activity.setContentView(menu)
        shadowOf(Looper.getMainLooper()).idleFor(FRAME)
        val open = told.last()
        val closed = open + menu.dpi(MenuView.SLIDE_DP)
        var layouts = 0
        menu.body.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> layouts++ }

        fun slide(ms: Long, start: () -> Unit): List<Int> {
            start()
            shadowOf(Looper.getMainLooper()).idleFor(FRAME)   // what else opening and closing changes is laid out here
            told.clear()
            layouts = 0
            repeat((ms / FRAME.toMillis()).toInt() + 2) {
                val before = told.size
                shadowOf(Looper.getMainLooper()).idleFor(FRAME)
                assertTrue("at most one a frame", told.size - before <= 1)
                assertEquals("where it is drawn", open + menu.body.translationY.roundToInt(), told.last())
            }
            assertEquals("layouts", 0, layouts)
            return told.toList()
        }
        val down = slide(MenuView.CLOSE_MS) { menu.close() }
        assertEquals(closed, down.last())
        assertEquals(down.sorted(), down)
        assertTrue("$down", down.size >= 5)
        val up = slide(MenuView.OPEN_MS) { menu.open() }
        assertEquals(open, up.last())
        assertEquals(up.sortedDescending(), up)
        assertTrue("$up", up.size >= 5)
    }

    /** With a headline over the preview, as without one, a menu nothing happens to is not laid out again. */
    @Test @Config(qualifiers = PHONE)
    fun aMenuLeftAloneIsNotLaidOut() {
        ShadowChoreographer.setPaused(true)
        ShadowChoreographer.setFrameDelay(FRAME)
        val activity = Robolectric.buildActivity(MenuActivity::class.java).setup().get()
        val menu = MenuView(activity, Settings(activity), Quiet())
        activity.setContentView(menu)
        var layouts = 0
        menu.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> layouts++ }
        fun settled(what: String) {
            menu.requestLayout()
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(500))
            layouts = 0
            repeat(20) { shadowOf(Looper.getMainLooper()).idleFor(FRAME) }
            assertEquals(what, 0, layouts)
        }
        menu.render(MenuState(tone = Tone.BUSY, headline = "No signal", detail = "Looking", radioReady = true))
        settled("open, a headline")
        menu.close()
        settled("closed over it")
        menu.render(live)
        settled("closed, then the picture came")
    }

    /** A foldable opened and shut with the menu up: the menu takes each screen's shape, whichever it began with. */
    @Test @Config(qualifiers = PHONE)
    fun aFoldablesMenuTakesTheShapeOfEachScreen() {
        val on = Robolectric.buildActivity(MenuActivity::class.java).setup()
        val menu = MenuView(on.get(), Settings(on.get()), Quiet())
        on.get().setContentView(menu)
        fun rows(v: View): List<View> = if (v is SettingRow) listOf(v)
            else if (v is ViewGroup) (0 until v.childCount).flatMap { rows(v.getChildAt(it)) } else emptyList()
        fun on(screen: String, w: Int, h: Int, shape: MenuShape) {
            RuntimeEnvironment.setQualifiers(screen)
            on.configurationChange()
            layout(menu, w, h)
            val weights = rows(menu).map { (it.layoutParams as LinearLayout.LayoutParams).weight }.distinct()
            assertEquals(screen, listOf(shape.rowWeight), weights)
            assertEquals(screen, shape == MenuShape.TABLET, menu.body.getChildAt(0).width > menu.dpi(MenuView.RAIL_DP))
        }
        on(PHONE, 2400, 1080, MenuShape.PHONE)
        on(FOLD, 2152, 2076, MenuShape.TABLET)
        on(PHONE, 2400, 1080, MenuShape.PHONE)
    }

    companion object {
        const val PHONE = "w914dp-h411dp-land-420dpi"
        const val SMALL = "w800dp-h360dp-land-xhdpi"
        const val TABLET = "w1280dp-h800dp-land-xhdpi"
        const val TABLET_600 = "sw600dp-w800dp-h600dp-land-xhdpi"
        const val SMALL_TABLET = "sw600dp-w960dp-h600dp-land-xhdpi"
        const val FOLD = "w883dp-h851dp-land-390dpi"
        private val FRAME = Duration.ofMillis(16)
    }
}
