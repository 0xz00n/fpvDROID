package com.fpvdroid.app

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.BitmapFactory
import android.graphics.Color
import android.hardware.display.DisplayManager
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.view.Display
import android.view.Gravity
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.Toast
import com.fpvdroid.app.RadioStatus.Mode
import java.io.File
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.roundToInt

/**
 * fpvDROID: one screen. The picture fills it; the menu ([MenuView]) lies over a black screen with the picture moved
 * into its preview (tapping that closes the menu), and is open when the app starts. With the menu closed there is
 * nothing on screen but the picture, the menu's status line along the top while it has something to say, and in the
 * black beside the picture its info section (the watch's figures and the Record button, [InfoLine]): a tap brings up
 * a MENU button for three seconds. Where there is no picture, full size or small, the screen shows colour bars naming
 * the chosen channel (NO SIGNAL before there is one).
 *
 * USB stream test (for the first hardware check):  adb shell am start -n com.fpvdroid.app/.MainActivity --es mode usbtest
 */
class MainActivity : Activity(), MenuView.Listener, UsbLink.Events {
    private val ui = Handler(Looper.getMainLooper())
    private val engine = Engine.get()
    private lateinit var settings: Settings
    private val words = StatusWords(this)
    private lateinit var dvr: DvrControl
    private lateinit var dev: DevTools
    private lateinit var link: UsbLink
    private lateinit var updates: UpdatePopup
    private lateinit var mic: MicSwitch

    private lateinit var root: FrameLayout
    private lateinit var video: SurfaceView
    private lateinit var menu: MenuView
    private lateinit var hint: PictureButton
    /**
     * The menu opened itself, because there was no picture to show and a reason to give (the adapter gone, a
     * radio being started again): it closes itself when the picture is back, unless it has been touched since.
     */
    private var menuAuto = false
    private var foreground = false
    /** At the link's last change the radio was running, or being opened again at once with its picture kept. */
    private var wasUp = false
    private val surfaceToken = Any()

    /**
     * What the radio is doing, as far as this screen knows: what its status last said ([RadioStatus.mode]), or
     * what it has been told to do since (a mode call takes effect in the radio before it returns). null: no radio
     * is running, or its status did not say.
     */
    private var mode: Mode? = null
    // what the radio last said
    private var found: List<Found> = emptyList()
    private var noVideoFound = false       // the last scan came back empty
    private val keepingUp = KeepingUp(engine::log)
    private val figures = WatchFigures()   // the info section's, from poll to poll
    private lateinit var phone: PhoneState
    /** Which refresh rate the display is asked for ([matchDisplay]). [word]: its name in the "refresh" debug extra. */
    private enum class RefreshAsk(val word: String) {
        FIELD("field"),   // the camera's field rate, so that frames do not beat against the refresh
        MAX("max"),       // the fastest the display has
        NONE("none"),     // none of its own: whatever the display runs at
    }
    private var asked: Pair<RefreshAsk, Float>? = null   // what the display was last asked for, and FIELD's rate (Hz)
    private var displayFor: RadioStatus.Video? = null   // the last picture watched, which the display fits (null: none)
    private var viewGiven: ViewOpts? = null              // the view the engine was last given
    /** Debug ("refresh" extra: "field", "max" or "none"): in place of what [matchDisplay] would ask for. */
    private var refreshOverride: RefreshAsk? = null
    private var toldRefresh = 0f           // the display's refresh rate as last told to the engine ([tellRefresh])
    private var flyingHz = 0f              // ... and as it was with the menu closed, the picture alone (0: not seen yet)
    private val displayWatch = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) {}
        override fun onDisplayRemoved(displayId: Int) {}
        override fun onDisplayChanged(displayId: Int) {
            if (displayId == shownOn()?.displayId) tellRefresh()
        }
    }
    private var scanOnReturn = false       // a scan is owed: the first one, or one the background cut short
    private var scanStartedAt = 0L         // when the last scan began (elapsedRealtime); 0: none this session
    private var statusBroken = false
    /**
     * The Spectrum tab wants the radio sweeping: from when it is opened (or Sweep is pressed) until a channel is
     * picked, another tab is opened or the menu is closed. Opening the menu again does not start it by itself.
     */
    private var sweepOn = false

    private lateinit var usbCheck: UsbCheck
    /** Debug: the [soak] test is under way, which goes on with the app away. */
    private var soaking = false
    /** The radio is on a stream test, or would be if it were there: no channel meanwhile. */
    private val testing get() = usbCheck.running || soaking
    /** Debug ("mode" extra: "usbtest"): the check is to begin as soon as the radio is up. */
    private var testRequested = false

    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        drawLargerOnATablet()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        settings = Settings(this)
        dvr = DvrControl(engine, Recorder.get(this), settings, ui, finished = { result ->
            if (foreground) {
                toast(result)
                refresh()
            }
        }, refused = { why -> toast(why ?: getString(R.string.dvr_cannot_start)) },
            encodersFound = { menu.setDvrFormats(it) }, clipsCounted = { clips, free -> menu.setDvrClips(clips, free) },
            oldestDeleted = { gone, keepGb ->
                val said = resources.getQuantityString(R.plurals.dvr_deleted_oldest, gone.count, gone.count,
                    sizeWords(resources, gone.bytes), getString(R.string.dvr_keep_gb, keepGb))
                engine.log("DVR: $said")
                if (foreground) toast(said)
            })
        val logFile = File(dataDir(), "fpvdroid.log")
        engine.init(logFile.absolutePath)
        engine.log("start, fpvDROID ${BuildConfig.VERSION_NAME} ${BuildConfig.GIT_COMMIT}, ${Build.MANUFACTURER} ${Build.MODEL} Android ${Build.VERSION.RELEASE}")
        dev = DevTools(this, engine, settings, ui, logFile) { if (link.usb2) UsbLink.USB2_MSPS else settings.sampleRate.msps }
        phone = PhoneState(this, engine::log)
        usbCheck = UsbCheck(this, engine, settings, phone, { link }, ui, logFile, ::testOver)
        phone.say(android.os.SystemClock.elapsedRealtime())
        applyPicture()
        applySignal()
        applyView()
        showChannel()
        loadOsdFont()
        engine.setBackdrop(true, true)
        buildUi()
        mic = MicSwitch(this, settings, engine::log) { menu.syncDvr() }
        updates = UpdatePopup(this, settings, ui, engine::log)
        updates.check { !menu.pictureFull }   // (as it is behind an open menu while a View slider is held)
        dvr.findEncoders()
        matchDisplay()   // Max screen Hz holds the display's fastest mode with or without a picture
        link = UsbLink(this, engine, settings, this)
        handleIntent(intent)
        link.start()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIntent(intent)
        if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) link.onAttachedIntent()
    }

    /**
     * adb shell am start -n com.fpvdroid.app/.MainActivity [--es mode usbtest] [--ef gain 30] [--ef record 3] [--ez testcard true]
     * Picture delay: [--ez vsync true] (the Picture tab's Vsync), [--es refresh field|max|none] (the display rate
     * asked for, in place of what Max screen Hz says: the field rate, the display's fastest, or none),
     * [--ez menu false] (the menu closed, the picture full size, as when flying; true opens it).
     * USB debugging: [--es env WSDR_URB_DEPTH=64,OTHER=1] (wifi-sdr / devourer switches, in place from the next
     * open; KEY= removes one), [--ez soak true] (a 40 MS/s stream test after every open instead of watching: how long
     * the link holds up, open after open).
     */
    private fun handleIntent(i: Intent?) {
        i ?: return
        if (i.hasExtra("testcard")) engine.testCard(i.getBooleanExtra("testcard", false))
        i.getStringExtra("env")?.split(',')?.forEach { kv ->
            val k = kv.substringBefore('=').trim()
            if (k.isNotEmpty()) engine.setDebugEnv(k, kv.substringAfter('=', "").trim())
        }
        if (i.hasExtra("soak")) {
            soak = i.getBooleanExtra("soak", false)
            engine.log("debug: soak $soak")
        }
        if (i.getStringExtra("mode") == "usbtest") {
            testRequested = true
            if (::link.isInitialized && link.state == UsbLink.State.RUNNING) startUsbCheck()
        }
        if (i.hasExtra("gain")) {   // the same as the menu's Gain: below 0 automatic, else that many dB
            val g = i.getFloatExtra("gain", -1f)
            settings.gainAuto = g < 0
            if (g >= 0) settings.gainDb = g.coerceAtMost(Settings.GAIN_MAX)
            engine.log("debug: gain ${if (g < 0) "automatic" else "$g dB"}")
            if (::menu.isInitialized) menu.syncGain()
            onSignal()
        }
        if (i.hasExtra("vsync")) {   // the same as the Picture tab's Vsync
            settings.vsync = i.getBooleanExtra("vsync", false)
            engine.log("debug: vsync ${settings.vsync}")
            if (::menu.isInitialized) menu.syncVsync()
            applyPicture()
        }
        if (i.hasExtra("menu") && ::menu.isInitialized) {
            val open = i.getBooleanExtra("menu", true)
            engine.log("debug: menu ${if (open) "open" else "closed"}")
            if (open) openMenu() else closeMenu()
        }
        i.getStringExtra("refresh")?.let {
            refreshOverride = RefreshAsk.entries.firstOrNull { ask -> ask.word == it }
            engine.log("debug: display refresh ${refreshOverride?.word ?: "as the settings say"}")
            asked = null
            if (::video.isInitialized) matchDisplay()
        }
        if (i.hasExtra("record")) {
            val secs = i.getFloatExtra("record", 3f).toDouble()
            val name = "rec-" + java.text.SimpleDateFormat("HHmmss", java.util.Locale.US).format(java.util.Date())
            engine.record(secs, dataDir().absolutePath + "/" + name)
        }
    }

    override fun onStart() {
        super.onStart()
        foreground = true
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)   // cleared in onStop: why there
        ui.removeCallbacks(closeInBackground)
        ui.removeCallbacks(poll)
        ui.post(poll)
        getSystemService(DisplayManager::class.java)?.registerDisplayListener(displayWatch, ui)
        tellRefresh()   // it may have changed while the app was away
        dvr.keepAndCountClips()
        mic.check()
        if (!link.started) {
            // the adapter was let go in the background: it takes a few seconds to come back (onRadioUp then
            // tunes), and until then the menu says so instead of a black screen saying nothing
            link.start()
            showMenuForTrouble()
        }
        // back from the background, where decoding was stopped
        if (link.state == UsbLink.State.RUNNING) {
            if (scanOnReturn || mode == Mode.IDLE) resume()
        } else {
            showMenuForTrouble()   // the adapter went, or the radio died, while nobody was looking
        }
    }

    override fun onResume() {
        super.onResume()
        hideSystemBars()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemBars()
    }

    override fun onStop() {
        foreground = false
        // the screen is held on only while the app is on it: on a phone with no lock screen the window counts as
        // shown while the display sleeps, and the window manager kept its wake lock in the app's name all that time
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        ui.removeCallbacks(poll)
        usbCheck.left()
        getSystemService(DisplayManager::class.java)?.unregisterDisplayListener(displayWatch)
        // nobody is watching: no reason to keep two cores decoding
        if (link.state == UsbLink.State.RUNNING && !soaking) {
            if (mode == Mode.SCAN) scanOnReturn = true   // cut short: start it over when the app is back
            engine.idle()
            mode = Mode.IDLE
        }
        // ... nor to keep the adapter streaming and warm: it is opened again on return. With the screen off at once,
        // since nobody comes back to it in a moment; from another app after a while, so that a quick look elsewhere
        // comes back to the picture without the adapter's few seconds of bring-up.
        if (!soaking) {
            if (getSystemService(PowerManager::class.java)?.isInteractive == false) closeAdapter("the screen is off")
            else ui.postDelayed(closeInBackground, BACKGROUND_CLOSE_MS)
        }
        super.onStop()
    }

    private val closeInBackground = Runnable { closeAdapter("in the background for ${BACKGROUND_CLOSE_MS / 1000} s") }

    private fun closeAdapter(why: String) {
        engine.log("$why: closing the adapter")
        link.stop()
        mode = null
        wasUp = false
    }

    override fun onDestroy() {
        dvr.close()
        dev.close()
        usbCheck.close()
        updates.close()
        ui.removeCallbacksAndMessages(null)
        link.stop()
        super.onDestroy()
    }

    /** Back goes up: from the picture to the menu, from the menu out of the app. */
    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        if (menu.isOpen) {
            @Suppress("DEPRECATION") super.onBackPressed()
        } else openMenu()
    }

    // ---------------------------------------------------------------------------------------- settings -> native
    private fun applyPicture() {
        engine.setPicture(settings.picture)
        engine.setOsd(settings.osd)
        engine.setHdzHide(settings.hdzHide)
        // Max screen Hz asks the display for another refresh rate
        if (::video.isInitialized) matchDisplay()
    }

    /**
     * True when something changed that a watch only takes when it starts: the native side knows which of its
     * settings those are, and whether this is a change (Engine).
     */
    private fun applySignal(): Boolean {
        val rate = settings.sampleRate.let { engine.setWatchRate(it.rateSel, it.fallsBack) }
        val gain = engine.setGain(if (settings.gainAuto) -1.0 else settings.gainDb.toDouble())
        engine.setDiversity(settings.diversity.code)
        engine.setBlindSpotRepair(settings.blindSpotRepair)
        return engine.setOffsetTuning(settings.offsetTune) || rate || gain
    }

    /**
     * The engine has the view the settings make ([Settings.view]): given when it is another than the last. So this is
     * also asked at every status ([refresh]), for what changes the view from outside the View tab: an HDZero VTX said
     * its shape, or the channel's system changed.
     */
    private fun applyView() {
        val view = settings.view
        if (view == viewGiven) return
        engine.setView(view)
        if (view.aspect != viewGiven?.aspect && ::menu.isInitialized) menu.requestLayout()   // the preview takes its shape
        viewGiven = view
    }

    /** The picture fills the screen ([MenuView.pictureFull]), or sits in the menu's preview over the black backdrop. */
    private fun showPicture() {
        engine.setBackdrop(!menu.pictureFull, false)
        applyBrightness()
    }

    /** The picture's own brightness while it fills the screen ([Settings.pictureBrightness]); the phone's in the menu. */
    private fun applyBrightness() {
        val to = if (menu.pictureFull) settings.pictureBrightness else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        val lp = window.attributes
        if (lp.screenBrightness == to) return
        lp.screenBrightness = to
        window.attributes = lp
    }

    /**
     * Where there is no picture, the screen's card names the chosen channel ("R8"; a frequency off every channel by
     * its MHz), or says NO SIGNAL when none has been chosen yet.
     */
    private fun showChannel() {
        val mhz = settings.channelMhz
        val name = if (mhz <= 0) "" else channelAt(mhz.toDouble())?.name ?: "$mhz"
        engine.setCardLabel(if (name.isNotEmpty() && settings.hdzero) "HDZero $name" else name)
    }

    /**
     * HDZero's OSD font, the goggles' (assets/osd/BTFL_000.bmp, from hdzero-goggle: MIT), to the radio, which draws the
     * flight controller's characters with it over the picture. Off the main thread: it is a 1.3 MB bitmap.
     */
    private fun loadOsdFont() {
        Thread {
            try {
                val b = assets.open("osd/BTFL_000.bmp").use { BitmapFactory.decodeStream(it) } ?: return@Thread
                val px = IntArray(b.width * b.height)
                b.getPixels(px, 0, b.width, 0, 0, b.width, b.height)
                if (!engine.setOsdFont(px, b.width, b.height)) engine.log("osd: font not taken (${b.width} x ${b.height})")
                b.recycle()
            } catch (e: Exception) {
                engine.log("osd: no font ($e)")
            }
        }.start()
    }

    /** The channel [mhz] is on, the chosen band's if two share it; null: on none (a transmitter off every channel). */
    private fun channelAt(mhz: Double) = Channels.nearest(mhz, settings.band, Channels.SAME_CHANNEL_MHZ)

    /** The frequency for the chosen channel: where a scan measured its transmitter, if it found one, else the nominal one. */
    private fun channelHz(): Double {
        val mhz = settings.channelMhz
        if (mhz <= 0) return 0.0
        val seen = found.filter { it.hdz == settings.hdzero && abs(it.mhz - mhz) < Channels.SAME_CHANNEL_MHZ }
            .maxByOrNull { it.snrDb }
        return (seen?.mhz ?: mhz.toDouble()) * 1e6
    }

    private fun tune(fresh: Boolean) {
        if (link.state != UsbLink.State.RUNNING || testing) return
        val hz = channelHz()
        if (hz <= 0) return
        dvr.tuned(newFeed = fresh)
        noVideoFound = false
        scanOnReturn = false   // a channel has been chosen since: no scan is owed any more
        engine.watch(hz, fresh, settings.hdzero)
        mode = Mode.WATCH
    }

    /** A stream test is over: the radio is the app's again. */
    private fun testOver() {
        applySignal()
        resume(firstRun = true)
    }

    /** The same channel again, for a setting that only takes effect on a tune. */
    private fun retune() {
        if (mode == Mode.WATCH) tune(fresh = false)
    }

    private fun sweepWanted() = sweepOn && foreground

    /** The Spectrum tab's sweep, over the span of the channels it shows. */
    private fun startSweep() {
        if (link.state != UsbLink.State.RUNNING || testing) return
        val (lo, hi) = Plans.of(settings).span
        engine.sweep(lo * 1e6, hi * 1e6)
        mode = Mode.SWEEP
    }

    /**
     * The radio does what this screen wants of it now: a scan that is owed, else the Spectrum tab's sweep, else the
     * chosen channel; with none chosen, a scan to find one when [firstRun] (the radio has just come up), else nothing.
     */
    private fun resume(firstRun: Boolean = false) {
        if (link.state != UsbLink.State.RUNNING || testing) return
        when {
            scanOnReturn -> onScan()
            sweepWanted() -> startSweep()
            settings.channelMhz > 0 -> tune(fresh = true)
            firstRun -> onScan()
            mode != Mode.IDLE -> { engine.idle(); mode = Mode.IDLE }
        }
    }

    /**
     * The radio sweeps while the Spectrum tab wants it to (a scan under way keeps the radio until it ends, and then
     * hands over: [radioState]); a sweep it no longer wants gives way to the channel.
     */
    private fun syncSweep() {
        when {
            !sweepWanted() -> if (mode == Mode.SWEEP) resume()
            mode != Mode.SCAN && mode != Mode.SWEEP -> startSweep()
        }
    }

    // ---------------------------------------------------------------------------------------- MenuView.Listener
    override fun onTune() {
        sweepOn = false   // a channel picked on the Spectrum tab: the picture it was looking for
        showChannel()
        tune(fresh = true)
    }

    override fun onSweep(on: Boolean) {
        sweepOn = on && menu.isOpen
        syncSweep()
        refresh()
    }

    override fun onSpectrumSpan() {
        if (mode == Mode.SWEEP) startSweep()   // the sweep moves to the new span
    }

    override fun onDvrCount() = dvr.keepAndCountClips()

    override fun onDvrMic() = mic.turnOn()

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) =
        mic.answered(requestCode)

    // ---------------------------------------------------------------------------------------- developer options
    override fun onCapture(seconds: Double, again: Boolean) {
        if (!testing) dev.startCapture(seconds, again)
        refresh()
    }

    override fun onStopCapture() {
        dev.stopCapture()
        refresh()
    }

    override fun onSaveLogs() {
        dev.saveLogs()
        refresh()
    }

    override fun onUsbCheck() {
        if (usbCheck.running) usbCheck.stop() else if (!dev.state.capturing) startUsbCheck()
        refresh()
    }

    private fun startUsbCheck(): Boolean {
        testRequested = false
        soaking = false   // (the check takes the radio)
        return usbCheck.start()
    }

    override fun onOpenDevFolder() = dev.anySaved { any ->
        // the folder is made with the first file saved there: before that, Download
        if (!DevFolder.SHARED.open(this, made = any))
            toast(getString(R.string.dev_no_folder_app, DevFolder.PATH))
    }

    override fun onScan() {
        if (link.state != UsbLink.State.RUNNING || testing) return
        scanOnReturn = false
        noVideoFound = false
        scanStartedAt = android.os.SystemClock.elapsedRealtime()
        found = emptyList()   // what earlier scans saw is history: this one starts from nothing
        engine.scan(channelHz(), settings.hdzero)
        mode = Mode.SCAN
        refresh()
    }

    override fun onView() {
        applyView()
        applyBrightness()
    }

    override fun onRecord() {
        dvr.toggle(watchingOnScreen())
        refresh()
    }

    private fun watchingOnScreen() = foreground && mode == Mode.WATCH

    /** What the DVR has to say ([dvr]). */
    private fun toast(text: String) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    override fun onPicture() = applyPicture()

    override fun onSignal() {
        if (applySignal()) retune()
    }

    override fun onUsbMode() = link.usbModeChanged()

    /** On a USB 2 link: [set] where USB mode asks for it, which plugging in again does not change, else [found]. */
    private fun usb2Words(set: Int, found: Int) = getString(if (settings.usbMode == UsbMode.USB2) set else found)

    /** A view slider is being dragged, or was let go: while it is, the picture fills the screen, so the change can be judged. */
    override fun onPeek(on: Boolean) = showPicture()

    /** The menu and the video fill the same screen: the preview's place in the menu is its place on the Surface. */
    override fun onPreview(left: Int, top: Int, right: Int, bottom: Int, radius: Float) =
        engine.setPreview(left, top, right, bottom, radius)

    /** A finger on the menu: whoever opened it, it now stays until it is closed. */
    override fun onTouched() {
        menuAuto = false
    }

    override fun onStatusAction() = link.retryNow()

    override fun onClose() = closeMenu()

    // ---------------------------------------------------------------------------------------- UsbLink.Events
    override fun onLinkChanged() {
        val running = link.state == UsbLink.State.RUNNING
        val reopening = link.state == UsbLink.State.REOPENING
        if (!running) {
            mode = null
            soaking = false
            usbCheck.linkChanged()
            // the picture has just gone, with nothing on screen to say why: the menu does (and steps aside
            // again by itself once the radio is back, see onRadioUp). Not for the few seconds of a reopen after the
            // USB data path wedged: on some phones that comes every minute or so, and fixes itself. A reopen that
            // ends without a running radio (its open failed, the adapter was unplugged meanwhile) has not.
            if (wasUp && foreground && !reopening) showMenuForTrouble()
        }
        wasUp = running || reopening
        refresh()
    }

    private fun showMenuForTrouble() {
        if (!::menu.isInitialized || menu.isOpen) return
        openMenu()
        menuAuto = true
    }

    override fun onRadioUp() {
        applyPicture()
        applySignal()
        keepingUp.radioUp()
        if (menuAuto) closeMenu()   // it only came up to say the picture was away
        when {
            usbCheck.running -> usbCheck.radioUp()
            testRequested && startUsbCheck() -> {}
            soak -> {
                engine.streamTest(1, SOAK_S)
                soaking = true
            }
            !foreground -> {   // it came up with nobody watching: wait, and on return tune, or scan if this is the first run
                engine.idle()
                mode = Mode.IDLE
                scanOnReturn = settings.channelMhz <= 0
            }
            // a scan cut short before the adapter was let go, the Spectrum tab waiting for the radio, the channel;
            // on the first run, a scan to find something to show
            else -> resume(firstRun = true)
        }
        refresh()
    }

    // ---------------------------------------------------------------------------------------- status
    private val poll = object : Runnable {
        override fun run() {
            refresh()
            ui.postDelayed(this, 250)
        }
    }

    private fun refresh() {
        if (!::menu.isInitialized) return
        val running = link.state == UsbLink.State.RUNNING
        if (!running) usbCheck.poll()
        val base = if (running) radioState() else linkState()
        dvr.update(base.videoStd, watchingOnScreen())
        dev.poll()   // whatever the adapter is doing: a capture is cut short by its closing
        val st = base.copy(record = dvr.state, dev = dev.state, usbCheck = usbCheck.state)
        applyView()   // the picture's shape, as the status just said it, on the system picked
        // closed, the menu still shows its status line over the picture
        menu.render(if (running && menu.showsSpectrum) st.copy(spectrum = spectrum()) else st)
    }

    /** What the radio has seen of the span the Spectrum tab shows. */
    private fun spectrum(): Spectrum? {
        val (lo, hi) = Plans.of(settings).span
        return Spectrum.parse(engine.spectrum(lo * 1e6, hi * 1e6))
    }

    private fun linkState(): MenuState = words.link(link).let { st ->
        // trouble: the Signal tab says it again, with the radio's own words for what went wrong (the status line
        // keeps to plain words, and a small screen may cut even those short)
        if (st.tone == Tone.WARN || st.tone == Tone.ERROR)
            st.copy(stats = listOf(st.detail, link.cause).filter { it.isNotEmpty() }.joinToString("\n"))
        else st
    }.copy(tunesBeside = settings.tunesBeside)

    private fun radioState(): MenuState {
        // a status that is not JSON at all (cut short, or something else) must not take the app down with it
        val st = try {
            RadioStatus.parse(engine.status())
        } catch (e: org.json.JSONException) {
            if (!statusBroken) engine.log("status: unreadable ($e)")
            statusBroken = true
            return MenuState(Tone.BUSY, getString(R.string.status_working), radioReady = !testing, found = found)
        }
        statusBroken = false
        usbCheck.note(st)
        link.check(st)
        if (link.state != UsbLink.State.RUNNING) return linkState()
        val before = mode
        mode = st.mode   // what the radio says it is doing; `mode` may move on below (the end of a stream test tunes)
        val v = st.video
        val locked = v?.locked ?: false
        val watchHz = st.watchHz

        // What the menu shows as found is what the last scan saw (a transmitter that has since landed is not
        // "found", and its old frequency is no guide to tuning). The radio lists only its last scan's pilots too, but
        // it empties the list when its own thread takes a scan up, and before this activity's first scan the list
        // may be one from before.
        val sinceScan = android.os.SystemClock.elapsedRealtime() - scanStartedAt
        found = if (scanStartedAt == 0L) emptyList() else st.pilots
            .filter { it.mhz > 0 && it.ageS * 1000 <= sinceScan + 1500 }   // seen in this scan
            .map { Found(it.mhz, it.name, it.snrDb, it.std, it.hdz) }
        // a scan has just ended: it left the radio on the channel it judged best, and the picker follows; a sweep
        // the Spectrum tab was waiting for starts now
        if (before == Mode.SCAN && st.mode != Mode.SCAN) {
            noVideoFound = found.isEmpty()
            if (st.mode == Mode.WATCH) adoptChannel(watchHz / 1e6, st.hdzero)
            if (sweepWanted()) startSweep()
        }
        usbCheck.poll()
        if (soaking && st.mode == Mode.IDLE) {   // (its result is in the log)
            soaking = false
            testOver()
        }
        if (testing) mode = Mode.TEST   // (the next rate's may have begun just now)
        if (mode == Mode.WATCH && locked) {
            displayFor = v
            matchDisplay()
            noVideoFound = false   // there is a picture after all: what the scan missed no longer matters
            // an HDZero VTX says what shape its picture is: kept for its next watch too, and the view follows (refresh)
            v?.wide?.let { if (it != settings.hdzWide) settings.hdzWide = it }
        }

        val now = android.os.SystemClock.elapsedRealtime()
        val overloaded = keepingUp.update(st, mode == Mode.WATCH, now)
        // in the log beside the radio's own status line of a watch or a stream test
        if (mode == Mode.WATCH || testing) phone.watching(now)

        val undecoded = st.undecodedMode?.let { getString(R.string.undecoded_mode_advice, it) }
        val on = channelAt(watchHz / 1e6)
        val name = on?.name
        val where = words.channel(name, watchHz / 1e6, st.hdzero)
        // (on USB 2 with what that leaves out, and how to get USB 3)
        val stats = listOfNotNull(if (st.usb3) null else usb2Words(R.string.usb2_set_advice, R.string.usb2_advice),
            words.figures(st, if (mode == Mode.WATCH && locked) pictureDelay() else null)).joinToString("\n")
        // (only a watch has figures: what a scan or a sweep counts on its way is no measure of a channel)
        // its frequency: the channel's own, else the one chosen (the radio may be tuned to where a scan measured it)
        val mhz = on?.mhz ?: settings.channelMhz.takeIf { it > 0 } ?: (watchHz / 1e6).roundToInt()
        val info = if (mode == Mode.WATCH) figures.update(st, name, mhz, phone.reading(now), now) else null
        if (info == null) figures.clear()
        val base = MenuState(radioReady = !testing, scanning = mode == Mode.SCAN, scanStep = st.scanStep,
            scanSteps = st.scanSteps, found = found, scanFoundNothing = noVideoFound, stats = stats,
            locked = mode == Mode.WATCH && locked, sweeping = mode == Mode.SWEEP,
            videoStd = if (mode == Mode.WATCH && locked) v?.videoStd else null, info = info, tunesBeside = st.tunesBeside)
        return when (mode) {
            Mode.SCAN -> base.copy(tone = Tone.BUSY, headline = getString(R.string.status_scanning),
                detail = getString(R.string.status_scanning_detail))
            Mode.SWEEP -> base.copy(tone = Tone.BUSY, headline = getString(R.string.status_sweeping),
                detail = getString(R.string.status_sweeping_detail))
            Mode.TEST -> base.copy(tone = Tone.BUSY, headline = getString(R.string.status_usb_test), detail = st.test?.let {
                getString(R.string.status_usb_test_detail, it.rateMsps, floor(it.seconds), it.banks, it.expected, it.seqGaps, it.restarts)
            } ?: getString(R.string.status_starting))
            Mode.WATCH -> when {
                // the VTX says it is in a mode the decoder does not take: no picture will come, whatever else is so
                undecoded != null -> base.copy(tone = Tone.WARN, headline = where, detail = undecoded,
                    stats = "$undecoded\n$stats")
                // again on the Signal tab (a small screen may cut the status line short), with analog's sample rate
                // there too (HDZero is at 40 MS/s whatever, USB 2 at 5, and Weak signal recovery takes as long at 20)
                overloaded -> getString(overloadAdvice(st)).let { advice ->
                    val rateHelps = !st.hdzero && st.usb3 && !weakSignalFillsIt(st)
                    val signalTab = if (rateHelps) "$advice ${getString(R.string.overload_rate_advice)}" else advice
                    base.copy(tone = Tone.WARN, headline = where, detail = advice, stats = "$signalTab\n$stats")
                }
                v != null && locked -> base.copy(tone = Tone.LIVE, headline = where, detail = words.picture(v, st.snrDb, !st.usb3))
                noVideoFound -> base.copy(tone = Tone.BUSY, headline = where, detail = getString(R.string.status_still_looking))
                else -> base.copy(tone = Tone.BUSY, headline = where, detail = getString(R.string.status_looking))
            }
            Mode.IDLE, null ->
                // an HDZero channel on USB 2: the radio waits, with nothing to watch there
                if (settings.hdzero && settings.channelMhz > 0 && !st.usb3) base.copy(tone = Tone.WARN,
                    headline = settings.channelMhz.toDouble().let { words.channel(channelAt(it)?.name, it, true) },
                    detail = usb2Words(R.string.hdzero_usb2_set, R.string.hdzero_needs_usb3))
                else base.copy(tone = Tone.IDLE, headline = getString(R.string.status_ready),
                    detail = getString(if (noVideoFound) R.string.status_ready_nothing_found else R.string.status_ready_detail))
        }
    }

    /**
     * What a phone that can't keep up is told, for an HDZero watch or an analog one: Diversity to Best only from
     * Combine (on Best, HDZero has nothing left to suggest), and Weak signal recovery where that is what fills it.
     */
    private fun overloadAdvice(st: RadioStatus): Int = when {
        weakSignalFillsIt(st) -> R.string.overload_advice_weak_signal
        settings.diversity == Diversity.COMBINE ->
            if (st.hdzero) R.string.hdzero_overload_advice else R.string.overload_advice
        else -> if (st.hdzero) R.string.hdzero_overload_advice_on_best else R.string.overload_advice_on_best
    }

    /** The fullest thread is the one Weak signal recovery works on: no other switch makes that one's work less. */
    private fun weakSignalFillsIt(st: RadioStatus) = !st.hdzero && keepingUp.demodFilled && settings.weakSignal

    /** The radio is on [mhz] by its own choice (after a scan), as HDZero or not: the picker and the saved channel follow. */
    private fun adoptChannel(mhz: Double, hdz: Boolean) {
        if (!mhz.isFinite() || mhz <= 0) return
        // a transmitter further than that from a channel is not on it: it is kept by its own frequency
        val ch = channelAt(mhz)
        val to = ch?.mhz ?: mhz.roundToInt()
        if (to == settings.channelMhz && (ch == null || ch.band == settings.band) && hdz == settings.hdzero) return
        settings.choose(ch, mhz, hdz)
        menu.syncChannel()
        showChannel()
    }

    /**
     * Ask for a display mode that suits the picture ([displayFor]). Max screen Hz: the fastest the display has, at its
     * resolution, which shows each picture, or each strip of it, sooner. That one is held ([holdMode]) from the
     * start, with or without a picture. Without Max screen Hz: the camera's field rate once there is a picture, so
     * that frames do not beat against the refresh. That only works on a display with such a mode: a panel with only
     * 60 and 120 Hz asked for 59.94 goes to 60, which neither matches nor is fast.
     */
    private fun matchDisplay() {
        val ask = refreshOverride ?: if (settings.maxScreenHz) RefreshAsk.MAX else RefreshAsk.FIELD
        holdMode(if (ask == RefreshAsk.MAX) fastestMode() else null)
        if (Build.VERSION.SDK_INT < 30) return
        // the picture's rate as the radio says it, to the hundredth as a display's modes go: an NTSC camera's 59.94
        // fields a second, an HDZero 720p60 VTX's 59.9991 frames a second as 60
        val field = ((displayFor?.rate ?: 0.0) * 100).roundToInt() / 100f
        if (ask == RefreshAsk.FIELD && field == 0f) return   // no picture yet whose rate to match
        val key = ask to if (ask == RefreshAsk.FIELD) field else 0f
        if (key == asked) return
        val surface = video.holder.surface ?: return
        if (!surface.isValid) return
        asked = key
        val (hz, how) = when (ask) {
            RefreshAsk.FIELD -> field to Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE
            RefreshAsk.MAX -> fastestRefresh() to Surface.FRAME_RATE_COMPATIBILITY_DEFAULT
            RefreshAsk.NONE -> 0f to Surface.FRAME_RATE_COMPATIBILITY_DEFAULT
        }
        try {
            surface.setFrameRate(hz, how)
            val picture = displayFor?.std.orEmpty().ifEmpty { "no" }
            engine.log("display: asked for ${if (ask == RefreshAsk.NONE) "no rate" else "$hz Hz"} ($picture picture)")
        } catch (e: Exception) {
            engine.log("setFrameRate: $e")
        }
        flyingHz = 0f   // that was with the request before
        tellRefresh()
    }

    /** The display's fastest mode at the resolution it is in (null: not known). */
    private fun fastestMode(): Display.Mode? {
        val d = shownOn() ?: return null
        val now = d.mode
        return d.supportedModes.filter { it.physicalWidth == now.physicalWidth && it.physicalHeight == now.physicalHeight }
            .maxByOrNull { it.refreshRate }
    }

    /** The fastest refresh rate the display has at the resolution it is in (0: not known). */
    private fun fastestRefresh(): Float = fastestMode()?.refreshRate ?: 0f

    /**
     * Max screen Hz: the window asks for the display mode itself ([m]; null: none). That is firmer than the
     * Surface's rate alone (setFrameRate), which the system weighs against what else is on screen, and it holds
     * whether or not the picture is coming. Battery Saver, heat and the phone's own refresh-rate setting still
     * come first.
     */
    private fun holdMode(m: Display.Mode?) {
        val id = m?.modeId ?: 0
        val lp = window.attributes
        if (lp.preferredDisplayModeId == id) return
        lp.preferredDisplayModeId = id
        window.attributes = lp
        engine.log(if (m == null) "display: no mode held" else "display: holding mode $id (${m.refreshRate} Hz)")
    }

    /** The display the activity is on. */
    private fun shownOn(): Display? {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                return display
            } catch (e: UnsupportedOperationException) {
                // not tied to a display yet (seen under Robolectric in onStart): the window manager's is the same
            }
        }
        @Suppress("DEPRECATION")
        return windowManager.defaultDisplay
    }

    /**
     * The display's refresh rate as it is now (what [matchDisplay] asked for is not always what the display does).
     * To the engine when it changed: the picture-delay readout needs it where the display's own timing is out of
     * date (front-buffer drawing). And to the menu, under Max screen Hz, with the rate the screen had while the menu
     * was closed: an open menu can hold it at a faster one.
     */
    private fun tellRefresh() {
        val hz = shownOn()?.mode?.refreshRate ?: return
        if (hz != toldRefresh) {
            toldRefresh = hz
            engine.setDisplayRefresh(hz)
            engine.log("display: now $hz Hz")
        }
        if (!::menu.isInitialized) return
        if (!menu.isOpen) flyingHz = hz
        menu.showScreenHz(hz, flyingHz)
    }

    /**
     * How old the picture is on screen, for the Signal tab: from the adapter taking its top and bottom lines to the
     * display showing them, or, where the display does not say when it shows a frame, to the frame being handed
     * to it. null: the radio does not say.
     */
    private fun pictureDelay(): PictureDelay? =
        try { PictureDelay.parse(engine.latency()) } catch (e: org.json.JSONException) { null }

    // ---------------------------------------------------------------------------------------- UI
    private fun dp(v: Float) = v * resources.displayMetrics.density

    @SuppressLint("ClickableViewAccessibility")
    private fun buildUi() {
        root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }
        video = SurfaceView(this)
        video.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(h: SurfaceHolder) {
                asked = null
                surfaceOwner = surfaceToken
                engine.setSurface(h.surface)
                matchDisplay()   // a new Surface has no rate of its own yet
            }
            override fun surfaceChanged(h: SurfaceHolder, f: Int, w: Int, ht: Int) = engine.redraw()
            override fun surfaceDestroyed(h: SurfaceHolder) {
                // the native screen is one for the process: an earlier activity, going away late, must not take
                // the Surface of the one that has replaced it
                if (surfaceOwner !== surfaceToken) return
                surfaceOwner = null
                engine.setSurface(null)
            }
        })
        root.addView(video, FrameLayout.LayoutParams(-1, -1))

        hint = PictureButton(this, getString(R.string.menu_button)).apply {
            alpha = 0f
            visibility = View.GONE
            setOnClickListener { openMenu() }
        }
        // (above the menu's info section, where that is a line along the foot of the screen)
        root.addView(hint, FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL)
            .apply { bottomMargin = dp(InfoLine.ROW_DP + 8f).roundToInt() })

        menu = MenuView(this, settings, this)
        root.addView(menu, FrameLayout.LayoutParams(-1, -1))

        // a tap on the picture: the MENU button, for three seconds
        var downX = 0f
        var downY = 0f
        root.setOnTouchListener { _, e ->
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> { downX = e.x; downY = e.y }
                MotionEvent.ACTION_UP -> if (!menu.isOpen && abs(e.x - downX) < dp(16f) && abs(e.y - downY) < dp(16f)) showHint()
            }
            true
        }
        setContentView(root)
    }

    private val hideHint = Runnable {
        hint.animate().alpha(0f).setDuration(450).withEndAction { hint.visibility = View.GONE }.start()
    }

    private fun showHint() {
        ui.removeCallbacks(hideHint)
        hint.animate().cancel()
        hint.visibility = View.VISIBLE
        hint.animate().alpha(1f).setDuration(140).start()
        ui.postDelayed(hideHint, HINT_MS)
    }

    private fun openMenu() {
        if (menu.isOpen) return
        menuAuto = false
        ui.removeCallbacks(hideHint)
        hint.animate().cancel()
        hint.alpha = 0f
        hint.visibility = View.GONE
        menu.open()
        showPicture()
        refresh()
    }

    private fun closeMenu() {
        if (!menu.isOpen) return
        updates.close()   // it comes up over the menu the app starts with, never over the picture
        menu.close()   // all but its status line, which stays over the picture while it has something to say
        tellRefresh()   // from here on the screen's rate is the one it flies at
        menuAuto = false
        sweepOn = false
        syncSweep()   // a sweep under way gives way to the picture
        showPicture()
    }

    /**
     * The whole display, bars hidden, and laid out under a camera cutout too: the picture and the MENU button
     * are centred on the screen itself (goggles need the two pictures either side of its middle), and the menu
     * keeps clear of the cutout by its own padding.
     */
    private fun hideSystemBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.let {
                it.hide(WindowInsets.Type.systemBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {   // Android 10: the flags that came before the insets controller
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
        }
    }

    companion object {
        const val HINT_MS = 3000L
        const val BACKGROUND_CLOSE_MS = 30000L

        /** The activity whose SurfaceView the native screen is drawing on, by its token (main thread only). */
        private var surfaceOwner: Any? = null
        /** Debug ("soak" extra): after every open, a 40 MS/s stream test of [SOAK_S] instead of a watch or scan. */
        private var soak = false
        const val SOAK_S = 600.0
    }
}
