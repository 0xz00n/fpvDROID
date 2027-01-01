package com.fpvdroid.app

import android.app.Activity
import android.content.Intent
import android.content.SharedPreferences
import android.graphics.BitmapFactory
import android.hardware.usb.UsbManager
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.Surface
import android.view.WindowManager
import android.widget.Toast
import java.io.IOException
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.roundToInt

/** Migrate older headset preferences before [Settings] reads the pilot's choices. */
internal fun questSettings(prefs: SharedPreferences): Settings {
    // Earlier Quest builds wrote true on every launch. Discard that forced value only once.
    if (!prefs.contains("quest_vsync_selectable"))
        prefs.edit().remove("vsync").putBoolean("quest_vsync_selectable", true).apply()
    return Settings(prefs)
}

/** One writer for all activities. A new activity can start while the last one's timing data is still being saved. */
private object TraceWriter {
    val worker = Executors.newSingleThreadExecutor { r -> Thread(r, "Quest timing") }
    val busy = AtomicBoolean()
    /** Only the worker uses this buffer. Most one-second batches fit even with the picture arriving in strips. */
    var buffer = ByteArray(192 * 1024)
}

/** The channel and the recording time on the UI thread. Keep each label until the channel or the second changes. */
internal class QuestActivityLabels(private val resolveChannel: () -> Channel?) {
    private var frequency = 0
    private var band = ' '
    private var digital = false
    private var channel = ""
    private var second = -1L
    private var elapsed = ""

    fun channel(mhz: Int, preferred: Char, hdzero: Boolean): String {
        if (mhz == 0) return "Auto"
        if (mhz != frequency || preferred != band || hdzero != digital) {
            channel = resolveChannel()?.let { "${it.name}   ${it.mhz}" } ?: "$mhz MHz"
            frequency = mhz
            band = preferred
            digital = hdzero
        }
        return channel
    }

    fun recording(ms: Long, dvrPage: Boolean): String {
        // A steady dot also lets the HUD reuse its surface across elapsed seconds.
        if (!dvrPage && ms >= 3000) return RECORDING_DOT
        val current = ms.coerceAtLeast(0) / 1000
        if (current != second) {
            elapsed = recordingTime(ms)
            second = current
        }
        return elapsed
    }
}

/** What the menu says when the HDZero transmitter reports a mode the decoder cannot show. */
internal class HdZeroWarning(mode: String) {
    val title = "Unsupported $mode"
    val advice = "Set the HDZero VTX to 720p60, 1080p30 or 540p."

    fun signalFigures(figures: String) = "$title. $advice\n$figures"
}

/** A watch can lose lock even in a supported mode. Only the transmitter's mode report warrants a warning. */
internal fun RadioStatus.hdZeroWarning(): HdZeroWarning? {
    if (mode != RadioStatus.Mode.WATCH || !hdzero || video?.locked != false) return null
    return undecodedMode?.takeIf { it.isNotBlank() }?.let(::HdZeroWarning)
}

/** A reopened radio can stay fullscreen only if it can resume the selected watch. */
internal fun FlightRecovery.finishReconnect(hdzero: Boolean, channelMhz: Int, usb2: Boolean): Boolean {
    clear()
    // RUNNING precedes the first tune and status poll. HDZero on USB 2 will stay idle.
    return !hdZeroNeedsUsb3(hdzero, channelMhz, usb2, null)
}

/** Stopping the activity closes the link silently. Discard the same live data as on unplug. */
internal fun QuestOptions.clearLiveRadio() {
    sweep = false
    spectrum = null
    tuning.cancelScan()
}

/** Reject taps on a discarded graph while the HUD repaints. Channel markers work offline. */
internal fun QuestOptions.acceptsSpectrumTap(shown: OptionsPage) = shown.graph == null || spectrum != null

/**
 * Refresh the figures over the full-screen picture once a second. A change in the reported analog search
 * state bypasses the timer on the next poll. The decoder may hold the line grid through a brief dropout.
 */
internal class QuestFlightInfo(private val detail: () -> InfoDetail, private val channel: () -> String) {
    private var next = 0L   // next refresh, in elapsedRealtime milliseconds
    private var snow = false
    private var text = ""

    fun clear() {
        next = 0
        text = ""
    }

    fun update(now: Long, status: RadioStatus?): String {
        if (status?.mode != RadioStatus.Mode.WATCH) {
            clear()
            return ""
        }
        val video = status.video
        val searching = video?.signalAbsent == true
        if (now < next && snow == searching) return text
        snow = searching
        next = now + 1000
        val mode = detail()
        text = if (mode == InfoDetail.NONE) "" else {
            val reception = "${channel()}    ${status.snrDb?.roundToInt() ?: "—"} dB"
            val picture = when {
                searching -> "NO SIGNAL"
                mode == InfoDetail.MINIMAL -> "${video?.fps?.roundToInt() ?: 0} fps"
                else -> "${video?.fps?.roundToInt() ?: 0} fps    ${video?.std.orEmpty()}"
            }
            val basic = "$reception    $picture"
            if (mode == InfoDetail.MINIMAL) basic else
                "$basic    ${status.gainDb.roundToInt()} dB gain    ${status.watchMsps.roundToInt()} MS/s"
        }
        return text
    }
}

// Upper word of frame() in quest.cpp. Publish the gate with the matching panel, even on a menu transition.
private const val FILTER_POINTING = 1 shl 20
private const val HAND_SETUP_VISIBLE = 1 shl 22
private const val NO_PALM = -10000

// Native samples the hand selected by the previous frame. Keep its identity with the
// acquisition time and signed millimetres so a queued reading cannot cross a hand switch.
internal fun palmReading(time: Long, left: Boolean, mm: Int) =
    (time shl 17) or (if (left) 1L shl 16 else 0L) or (mm.toLong() and 0xffff)

internal fun HandActivation.readPalm(now: Long, left: Boolean, reading: Long) {
    val matches = reading != 0L && (reading and (1L shl 16) != 0L) == left
    sample(now, if (matches) reading.toShort().toInt() else NO_PALM, reading ushr 17)
}

internal fun HandActivation.flags(menu: Boolean, setup: Boolean): Int {
    val gate = mode == HandMode.ALWAYS || (mode == HandMode.FULLSCREEN && !menu)
    val preview = menu && setup
    return thresholdCm or (delayMs shl 7) or (marginCm shl 16) or
        (if (gate) FILTER_POINTING else 0) or (if (preview && plane && planeAvailable) 1 shl 21 else 0) or
        (if (preview) HAND_SETUP_VISIBLE else 0)
}

// OpenXR sampled against the previous panel. Do not carry an unfiltered ray into fullscreen.
internal fun PanelState.pointerX(x: Int, unfilteredRay: Boolean) =
    if (unfilteredRay && handFlags and FILTER_POINTING != 0) -1 else x

/**
 * Reuse the activity's last full-screen [PanelState] while its contents are unchanged. [QuestHud] adds its
 * own warning when the picture stalls, so the panel it last drew cannot stand in for the activity's copy.
 */
internal fun PanelState.fullscreen(
    size: Int, rateIndex: Int, recording: String, room: RoomView, requestRoom: Boolean,
    wide: Boolean, flight: String, leftHand: Boolean, notice: String, capture: String,
    reconnecting: Boolean, disconnected: Boolean, action: String, handFlags: Int = 0
): PanelState {
    if (!menu && this.size == size && this.rateIndex == rateIndex && this.recording == recording &&
        this.room == room && this.requestRoom == requestRoom && this.wide == wide && this.flight == flight &&
        this.leftHand == leftHand && this.notice == notice && this.capture == capture &&
        this.reconnecting == reconnecting && this.disconnected == disconnected && this.action == action &&
        this.handFlags == handFlags) return this
    return PanelState(
        size = size, rateIndex = rateIndex, recording = recording, room = room,
        requestRoom = requestRoom, wide = wide, flight = flight, leftHand = leftHand, notice = notice,
        capture = capture, reconnecting = reconnecting, disconnected = disconnected, action = action, handFlags = handFlags
    )
}

/** The recorder can stop between polls. A press on Stop must never start another clip. */
internal fun PanelState.canToggleRecorder(state: RecordState) = when (state) {
    is RecordState.Ready -> recording.recorderAction == RecorderAction.RECORD
    is RecordState.Recording -> recording.recorderAction == RecorderAction.STOP
    else -> false
}

/** Recheck the current notice's expiry after each wait. A null deadline means the activity has gone. */
internal fun Handler.afterNotice(until: () -> Long?, show: () -> Unit) {
    val remaining = (until() ?: return) - SystemClock.elapsedRealtime()
    if (remaining > 0) postDelayed({ afterNotice(until, show) }, remaining)
    else show()
}

/**
 * fpvDROID in the headset. The quick controls have a preview. With the menu closed the picture
 * fills the window, with the controls hint when the pilot points at it and the watch's figures if asked for.
 *
 * The UI thread looks after the receiver, the recorder and the menu. It publishes a [PanelState] in [model].
 * On the XR thread [frame] chooses the layers to show. The pilot may still see the previous panel while
 * [QuestHud] draws the new one.
 */
class QuestActivity : Activity(), UsbLink.Events {
    private val engine: Engine = Native
    private val ui = Handler(Looper.getMainLooper())
    private val prefs by lazy { getSharedPreferences("xr", MODE_PRIVATE) }
    private lateinit var settings: Settings
    private lateinit var link: UsbLink
    private lateinit var dvr: DvrControl
    private lateinit var mic: MicSwitch
    private lateinit var options: QuestOptions
    private lateinit var dev: DevTools
    private lateinit var usbCheck: UsbCheck
    private val checkingUsb get() = BuildConfig.QUEST_TOOLS && usbCheck.running

    private var quickRow = 0   // the row to return to on leaving settings
    private val flightInfo = QuestFlightInfo({ settings.infoDetail }, ::channelLabel)
    private val hud = QuestHud<Surface>(QuestPanel()::draw)
    private val focus = QuestFocus()
    private val press = QuestPress()
    private val labels = QuestActivityLabels { channel }
    private val sizes = listOf("Small", "Medium", "Large", "Wide")
    private val statusWords = StatusWords(this)

    @Volatile private var quit = false
    /** The latest state from [update]. [QuestHud.visibleModel] gives the panel last submitted for display. */
    @Volatile private var model = PanelState()
    private val palmSample = AtomicLong()
    private var sampledLeft = false  // XR thread only

    private var nextUsbCheck = 0L
    private var displayHz = 0f   // the rate OpenXR last reported, on the XR thread (0 until known)
    private var rates = listOf(0f)   // Hz, with the headset's own choice at index 0
    private var rateIndex = 0
    private var size = 1
    private var row = 0
    private var menu = true
    private val recovery = FlightRecovery()
    private var room = RoomView.OFF   // what the headset reports
    private var requestRoom = false   // what the pilot asked for, even while passthrough recovers
    private var testing = false   // the test pattern with no adapter
    private var active = false
    private var status: RadioStatus? = null
    private val scanning get() = options.tuning.scanning
    private var notice = ""
    private var until = 0L   // when the notice expires, in elapsedRealtime milliseconds
    private val ready get() = link.state == UsbLink.State.RUNNING
    private val channel get() = options.bandChannel
        ?: Channels.nearest(settings.channelMhz.toDouble(), settings.band, Channels.SAME_CHANNEL_MHZ)
    private val fitted get() = settings.fit == Settings.FIT && settings.aspect < 1.5f

    private external fun setVideoBrightness(level: Float)
    private external fun runViewer(): String?
    private external fun takeTrace(buffer: ByteArray): Int

    // ---------------------------------------------------------------------------------------- timing
    private var nextDrain = 0L

    /** Skip a drain while the writer is busy. On leaving the app, queue one last drain behind any in progress. */
    private fun drainTrace(final: Boolean = false) {
        if (!BuildConfig.QUEST_TIMING) return
        if (!final && !TraceWriter.busy.compareAndSet(false, true)) return
        TraceWriter.worker.execute {
            try {
                android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND)
                var size = takeTrace(TraceWriter.buffer)
                if (size < 0) {
                    // A negative result gives the size needed for this same batch, in bytes.
                    TraceWriter.buffer = ByteArray(-size)
                    size = takeTrace(TraceWriter.buffer)
                }
                if (size == 0) return@execute
                if (size < 0) throw IOException("Trace batch changed during retry")
                val file = filesDir.resolve("quest-trace.csv")
                if (file.length() >= 64L * 1024 * 1024 &&
                    !file.renameTo(filesDir.resolve("quest-trace.previous.csv")))
                    throw IOException("Trace rotation failed")
                // Pair the monotonic times in the trace with the wall clock once per batch.
                val stamp = "T,2,${System.nanoTime()},${System.currentTimeMillis()}\n"
                java.io.FileOutputStream(file, true).use {
                    it.write(stamp.toByteArray())
                    it.write(TraceWriter.buffer, 0, size)
                }
            } catch (e: IOException) {
                Log.w("fpvXR", "Trace write failed", e)
            } finally {
                if (!final) TraceWriter.busy.set(false)
            }
        }
    }

    // ---------------------------------------------------------------------------------------- activity
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        settings = questSettings(getSharedPreferences("settings", MODE_PRIVATE))
        options = QuestOptions(settings, prefs)
        model = PanelState(leftHand = options.leftHand, handFlags = options.activation.flags(menu, setup = false))
        size = prefs.getInt("size", 1).coerceIn(0, 3)
        requestRoom = prefs.getBoolean("passthrough", false)

        engine.init()
        setVideoBrightness(if (settings.brightnessSet) settings.brightness else 1f)
        applyPicture()
        engine.setOsd(settings.osd)
        engine.setHdzHide(settings.hdzHide)
        engine.setView(settings.view)
        engine.setPreview(816, 156, 1848, 736, 18f)
        engine.setBackdrop(true, true)

        link = UsbLink(this, engine, this, settings)
        if (BuildConfig.QUEST_TOOLS) {
            val logFile = receiverLog
            dev = DevTools(this, engine, settings, ui, logFile) {
                if (link.usb2) UsbLink.USB2_MSPS else settings.sampleRate.msps
            }
            usbCheck = UsbCheck(this, engine, settings, PhoneState(this, log = {}), { link }, ui, logFile) {
                if (active && ready) onRadioUp()
            }
        }
        mic = MicSwitch(this, settings, ::update)
        dvr = DvrControl(
            engine, AndroidRecorder(applicationContext), settings, ui, ::message,
            { message(it ?: "Could not record") }, { options.formats = it },
            { clips, free -> options.clips = clips; options.free = free; update() },
            { gone, keep ->
                ui.afterNotice({ if (quit) null else until }) {
                    message("Removed ${gone.count} older clips to stay within $keep GB")
                }
            }
        )
        dvr.findEncoders()

        Thread({
            assets.open("osd/BTFL_000.bmp").use { stream ->
                BitmapFactory.decodeStream(stream)?.let { bitmap ->
                    val data = IntArray(bitmap.width * bitmap.height)
                    bitmap.getPixels(data, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
                    engine.setOsdFont(data, bitmap.width, bitmap.height)
                    bitmap.recycle()
                }
            }
        }, "OSD").start()
        Thread({
            val error = try {
                runViewer()
            } finally {
                hud.close()
            }
            ui.post {
                if (!quit) {
                    if (error != null) Toast.makeText(this, error, Toast.LENGTH_LONG).show()
                    finish()
                }
            }
        }, "OpenXR").start()
    }

    override fun onStart() {
        super.onStart()
        active = true
        options.tuning.applyFramePacing(engine)
        mic.check()
        dvr.keepAndCountClips()
        nextUsbCheck = 0L
        link.start()
        if (link.state == UsbLink.State.NO_ADAPTER && !menu) showMenu(true)
        ui.post(poll)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        if (intent.action == UsbManager.ACTION_USB_DEVICE_ATTACHED) {
            nextUsbCheck = 0L
            link.onAttachedIntent()
        }
    }

    override fun onRequestPermissionsResult(
        requestCode: Int, permissions: Array<out String>, grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        mic.answered(requestCode)
    }

    override fun onStop() {
        active = false
        if (options.section == Section.HAND_TRACKING) openPage(null)
        recovery.clear()
        ui.removeCallbacks(poll)
        if (BuildConfig.QUEST_TOOLS) {
            usbCheck.left()
            dev.stopCapture()
            test(false)
        }
        link.stop()
        drainTrace(final = true)
        status = null
        options.clearLiveRadio()
        super.onStop()
    }

    override fun onDestroy() {
        quit = true
        if (BuildConfig.QUEST_TOOLS) {
            usbCheck.close()
            dev.close()
        }
        dvr.close()
        super.onDestroy()
    }

    // ---------------------------------------------------------------------------------------- OpenXR
    /** The runtime owns the surfaces. Let the HUD finish painting before the runtime releases them. */
    private fun attachVideo(surface: Surface?) {
        engine.setSurface(surface)
        if (surface == null) hud.detach()
    }

    /** The menu's rate index goes back to OpenXR. Zero leaves the choice of refresh rate to the headset. */
    private fun displayRates(values: FloatArray) {
        ui.post {
            if (quit) return@post
            rates = listOf(0f) + values.toList()
            rateIndex = rates.indexOf(prefs.getFloat("rate", 0f)).coerceAtLeast(0)
            update()
        }
    }

    private fun handTrackers(right: Boolean, left: Boolean) {
        ui.post {
            if (quit) return@post
            val reason = options.handTrackers(right, left)
            if (reason != null) message(reason) else update()
        }
    }

    private fun passthroughStatus(code: Int) {
        ui.post {
            if (quit) return@post
            room = RoomView.entries[code]
            if (room == RoomView.UNAVAILABLE || room == RoomView.FAILED) {
                requestRoom = false
                if (room == RoomView.FAILED) {
                    prefs.edit().putBoolean("passthrough", false).apply()
                    message("Could not start passthrough. Tap the switch to retry.")
                }
            }
            update()
        }
    }

    private fun toggleRoom() {
        if (room == RoomView.UNAVAILABLE) return message("Passthrough is unavailable on this headset")
        requestRoom = !requestRoom
        prefs.edit().putBoolean("passthrough", requestRoom).apply()
        update()
    }

    private fun drawActivationPlane(surface: Surface?) {
        if (surface == null) {
            ui.post {
                options.activation.planeAvailable = false
                if (active && options.section == Section.HAND_TRACKING) update()
            }
            return
        }
        val c = surface.lockCanvas(null)
        try {
            drawActivationPlane(c)
        } finally {
            surface.unlockCanvasAndPost(c)
        }
    }

    private fun drawHandle(surface: Surface) {
        val c = surface.lockCanvas(null)
        try {
            QuestPanel().drawHandles(c)
        } finally {
            surface.unlockCanvasAndPost(c)
        }
    }

    private fun drawPointer(surface: Surface) {
        val c = surface.lockCanvas(null)
        try {
            c.drawColor(android.graphics.Color.TRANSPARENT, android.graphics.PorterDuff.Mode.CLEAR)
            val ink = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
            ink.color = 0xff071b21.toInt()
            c.drawCircle(32f, 32f, 25f, ink)
            ink.color = 0xff62edd0.toInt()
            c.drawCircle(32f, 32f, 20f, ink)
            ink.color = android.graphics.Color.WHITE
            c.drawCircle(32f, 32f, 11f, ink)
        } finally {
            surface.unlockCanvasAndPost(c)
        }
    }

    /**
     * Called on the XR thread. A handle grab pins the panel coordinates until release.
     * When [pointerX] is -1 the pointer is off the panel and [pointerY] is ignored.
     * Check a press against the panel last submitted before choosing this frame's layers. By the time the UI
     * thread acts on it, a previous press may have changed the control again.
     *
     * The return value packs the window and layer choices for quest.cpp.
     */
    private fun frame(
        surface: Surface, buttons: Int, hz: Float, pointerX: Int, pointerY: Int,
        trigger: Boolean, holding: Boolean, stalled: Boolean, heightMm: Int, unfilteredRay: Boolean
    ): Long {
        val snapshot = model
        val liveX = snapshot.pointerX(pointerX, unfilteredRay)
        if (snapshot.handFlags and HAND_SETUP_VISIBLE != 0)
            palmSample.set(palmReading(SystemClock.elapsedRealtime(), sampledLeft, heightMm))
        sampledLeft = snapshot.leftHand
        val visible = if (buttons != 0 || trigger || holding) hud.visibleModel else null
        val pressedPage = if (trigger) press.pressedPage(visible) else null
        val activate = press.update(holding, trigger, liveX, pointerY, snapshot, visible)
        if (buttons != 0) {
            val submittedHover = hud.visibleHover
            ui.post {
                if (active && snapshot.controllerAccepts(buttons, visible, submittedHover, model))
                    controls(buttons)
            }
        }

        val page = snapshot.page
        val hover = focus.target(snapshot.menu, snapshot.row, liveX, pointerY, buttons, page)
        val showHint = snapshot.controlsHintAt(liveX, pointerY)
        if (hz > 0 && displayHz != hz) {
            displayHz = hz
            engine.setDisplayRefresh(hz)
            ui.post {
                if (quit) return@post
                options.tuning.displayHz = hz
                if (active) options.tuning.applyFramePacing(engine)
                if (active && options.section == Section.PICTURE) update()
            }
        }

        val staticHint = snapshot.hintOnHandle(showHint, stalled)
        val showPanel = hud.update(surface, snapshot, hz, hover, showHint && !staticHint, stalled)
        val traceFlags = if (BuildConfig.QUEST_TIMING && snapshot.recording.recorderAction == RecorderAction.STOP)
            1 shl 24 else 0
        val layerFlags = (snapshot.handFlags.toLong() shl 32) or traceFlags.toLong() or
            (if (staticHint) 1L shl 25 else 0L)
        if (!activate)
            return snapshot.options(recenter = false, showPanel = showPanel).toLong() or layerFlags

        // The XR thread can start another press before the UI handles this one.
        val x = press.startX
        val y = press.startY
        val target = if (page == null) pinchTarget(snapshot.menu, x, y) else -1
        ui.post {
            if (!active || menu != snapshot.menu || !snapshot.sameControl(model, x, y)) return@post
            if (page != null) {
                val shown = pressedPage ?: return@post
                val tile = shown.tiles.getOrNull(shown.target(x, y)) ?: return@post
                select(tile, if (x < tile.left + tile.width / 2) -1 else 1, shown, x)
            } else if (BuildConfig.QUEST_TOOLS && snapshot.captureAt(x, y)) {
                if (captureOverlay() == snapshot.capture) capture()
            } else if (target >= 0 && options.section == null) {
                when (target) {
                    in 0..7 -> {
                        change(target, if (x < 342) -1 else 1)
                        update()
                    }
                    8 -> controls(4)
                    9 -> controls(8)
                    11 -> if (snapshot.menu) toggleRoom() else controls(2)
                    12 -> toggleVsync()
                    13 -> openPage(Section.CHANNEL)
                }
            }
        }
        return snapshot.options(recenter = target == 10, showPanel = showPanel).toLong() or layerFlags
    }

    // ---------------------------------------------------------------------------------------- picture
    private fun applyPicture() = engine.setPicture(options.tuning.picture)

    private fun toggleVsync() {
        settings.vsync = !settings.vsync
        // Disable pacing before showing strips. Only whole pictures can be paced.
        if (!settings.vsync) options.tuning.applyFramePacing(engine)
        applyPicture()
        if (settings.vsync) options.tuning.applyFramePacing(engine)
        message(if (settings.vsync) "Vsync on  /  Whole pictures" else "Vsync off  /  Low latency")
    }

    private fun message(value: String) {
        notice = value
        until = SystemClock.elapsedRealtime() + 3500
        update()
    }

    private fun test(on: Boolean) {
        if (testing == on) return
        testing = on
        engine.testCard(on)
    }

    // ---------------------------------------------------------------------------------------- UsbLink.Events
    override fun onLinkChanged() {
        if (BuildConfig.QUEST_TOOLS && !ready) usbCheck.linkChanged()
        if (BuildConfig.QUEST_TOOLS && link.state != UsbLink.State.NO_ADAPTER) test(false)
        if (ready) {
            val canResume = recovery.finishReconnect(settings.hdzero, settings.channelMhz, link.usb2)
            if (!menu && !canResume) showMenu(true)
        } else {
            // A brief interruption of a watch can leave the picture full size while the adapter comes back.
            val watching = status?.mode == RadioStatus.Mode.WATCH
            flightInfo.clear()
            status = null
            options.clearLiveRadio()
            if (!menu && !recovery.keepFullscreen(link.state, watching, SystemClock.elapsedRealtime()))
                showMenu(true)
        }
        update()
    }

    override fun onRadioUp() {
        if (checkingUsb) return usbCheck.radioUp()
        options.tuning.applySignal(engine)
        if (settings.channelMhz > 0) tune(force = true) else scan()
    }

    /** Apply the view even with the adapter away. [force] tunes again even on the same channel. */
    private fun tune(force: Boolean = false) {
        options.sweep = false
        flightInfo.clear()
        engine.setCardLabel(channel?.name ?: settings.channelMhz.toString())
        engine.setView(settings.view)
        if (!ready) return
        options.tuning.tune(engine, force) { dvr.tuned(newFeed = true) }
    }

    /** Scan retries a lost connection. Developer builds can show a test pattern with no adapter. */
    private fun scan(showResults: Boolean = false) {
        if (!ready) {
            if (BuildConfig.QUEST_TOOLS && link.state == UsbLink.State.NO_ADAPTER) {
                test(!testing)
                message(if (testing) "Test pattern on" else "Test pattern off")
            } else link.retryNow()
            return
        }
        if (scanning) return
        if (!options.tuning.beginScan(dvr.state))
            return message("Finish recording and saving the clip before scanning")
        // The radio may pick a different video system before the next status poll.
        applyPicture()
        options.tuning.applyFramePacing(engine)
        options.results = showResults
        options.resultOffset = 0
        options.sweep = false
        dvr.tuned(newFeed = true)
        engine.scan(settings.channelMhz * 1e6, settings.hdzero)
    }

    // ---------------------------------------------------------------------------------------- status
    /** On the UI thread. Schedule the next poll 250 ms after this one. The USB check has the radio to itself. */
    private val poll = object : Runnable {
        override fun run() {
            val now = SystemClock.elapsedRealtime()
            if (BuildConfig.QUEST_TIMING && now >= nextDrain) {
                nextDrain = now + 1000
                drainTrace()
            }
            // USB enumeration can wait longer while the adapter is running.
            if (now >= nextUsbCheck) {
                link.reconcileDevices()
                nextUsbCheck = now + if (ready) 1500 else 500
            }
            if (!menu && recovery.expired(now)) showMenu(true)

            val current = if (ready) try {
                RadioStatus.parse(engine.status())
            } catch (_: org.json.JSONException) {
                null
            } else null
            if (checkingUsb) current?.let { usbCheck.note(it) }
            current?.let { link.check(it) }
            // The link check may have closed the radio since we read its status.
            status = if (ready) current else null
            if (BuildConfig.QUEST_TOOLS) dev.poll()
            if (checkingUsb) {
                usbCheck.poll()
                update()
                if (active) ui.postDelayed(this, 250)
                return
            }

            if (ready && options.section == Section.SPECTRUM) {
                val (lo, hi) = options.plan.span
                options.spectrum = Spectrum.parse(engine.spectrum(lo * 1e6, hi * 1e6))
                if (options.sweep) options.spectrum?.let { options.lastSweep.note(it, now) }
            }
            val watching = status?.mode == RadioStatus.Mode.WATCH
            if (scanning && ready && current != null && options.tuning.finishScan(current)) {
                if (watching) {
                    applyPicture()
                    options.tuning.applyFramePacing(engine)
                    engine.setCardLabel(channel?.name ?: settings.channelMhz.toString())
                    engine.setView(settings.view)
                }
                if (options.tuning.pilots.isEmpty()) message("No video found")
            }

            val video = status?.video
            video?.wide?.let {
                if (settings.hdzWide != it) {
                    settings.hdzWide = it
                    engine.setView(settings.view)
                }
            }
            dvr.update(video, watching)
            update()
            if (active) ui.postDelayed(this, 250)
        }
    }

    // ---------------------------------------------------------------------------------------- menu
    private fun showMenu(open: Boolean) {
        if (open) recovery.clear()
        if (!open && options.section != null) openPage(null)
        if (menu != open) {
            until = 0
            flightInfo.clear()
        }
        menu = open
        // A moving inset would be partly outside the new 4:3 image rectangle.
        engine.setBackdrop(open, fitted)
    }

    /** Controller buttons from OpenXR. When editing a number, Back leaves the editor first. */
    private fun controls(keys: Int) {
        if (checkingUsb && keys and (4 or 8) != 0) return
        val page = model.page
        if (page != null && keys and (2 or 128 or 256 or 97) != 0) {
            when {
                keys and 2 != 0 -> if (page.editing) options.edit(null) else openPage(null)
                keys and 128 != 0 -> row = Math.floorMod(row - 1, page.tiles.size)
                keys and 256 != 0 -> row = (row + 1) % page.tiles.size
                else -> page.tiles.getOrNull(row)?.let { select(it, if (keys and 64 != 0) -1 else 1, page) }
            }
            update()
            return
        }
        when {
            keys and 2 != 0 -> showMenu(!menu)
            keys and 4 != 0 -> scan()
            keys and 8 != 0 -> {
                val state = dvr.state
                if (state == RecordState.Off) message("Wait for video lock")
                else if (model.canToggleRecorder(state)) dvr.toggle(status?.mode == RadioStatus.Mode.WATCH)
            }
            keys and 16 != 0 -> message("Screen centered")
            !menu -> if (keys and 1 != 0) showMenu(true)
            keys and 128 != 0 -> row = (row + 10) % 11
            keys and 256 != 0 -> row = (row + 1) % 11
            keys and 97 != 0 -> change(row, if (keys and 64 != 0) -1 else 1)
        }
        update()
    }

    /** One step in a quick menu row. The settings pages share the same switches. */
    private fun change(row: Int, step: Int) {
        when (row) {
            0, 1, 2 -> {
                options.quickChannel(row, step)
                tune()
            }
            3 -> {
                if (settings.hdzero) return message("Aspect comes from the transmitter")
                settings.wide = !settings.wide
                engine.setView(settings.view)
            }
            4 -> {
                size = (size + step + 4) % 4
                prefs.edit().putInt("size", size).apply()
            }
            5 -> {
                rateIndex = (rateIndex + step + rates.size) % rates.size
                prefs.edit().putFloat("rate", rates[rateIndex]).apply()
            }
            6 -> {
                settings.diversity =
                    if (settings.diversity == Diversity.BEST) Diversity.COMBINE else Diversity.BEST
                engine.setDiversity(settings.diversity.code)
            }
            7 -> showMenu(false)
            8 -> toggleRoom()
            9 -> toggleVsync()
            10 -> openPage(Section.CHANNEL)
        }
    }

    // Only the Hand tracking tab needs live readings. Never reuse observations when XR stops delivering frames.
    private val handPoll = object : Runnable {
        override fun run() {
            if (!active || options.section != Section.HAND_TRACKING) return
            val reading = palmSample.getAndSet(0)
            options.activation.readPalm(SystemClock.elapsedRealtime(), options.leftHand, reading)
            update()
            ui.postDelayed(this, 100)
        }
    }

    /** A settings page, or the quick menu again ([next] null), with its old row selected. */
    private fun openPage(next: Section?) {
        if (options.section == Section.HAND_TRACKING && next != Section.HAND_TRACKING) {
            ui.removeCallbacks(handPoll)
            options.activation.cancel()
        } else if (next == Section.HAND_TRACKING && options.section != Section.HAND_TRACKING) {
            palmSample.set(0)
            ui.postDelayed(handPoll, 100)
        }
        if (checkingUsb) usbCheck.stop()
        if (BuildConfig.QUEST_TOOLS) options.developer = false
        if (options.sweep && next != Section.SPECTRUM) stopSweep()
        if (options.section == null) quickRow = row
        options.section = next
        options.edit(null)
        options.results = false
        options.resultOffset = 0
        row = if (next == null) quickRow else next.ordinal + 1
        until = 0
        if (next == Section.DVR) dvr.keepAndCountClips()
        update()
    }

    /** Leaving a sweep restores the chosen channel. With none chosen the radio waits for one. */
    private fun stopSweep() {
        options.sweep = false
        if (!ready) return
        if (settings.channelMhz > 0) tune(force = true) else engine.idle()
    }

    private fun startSweep() {
        if (!ready) return message("Connect a receiver to sweep the band")
        if (scanning) return message("Wait for the channel scan to finish")
        if (dvr.state is RecordState.Recording || dvr.state is RecordState.Saving)
            return message("Finish recording and saving the clip before sweeping")
        val (lo, hi) = options.plan.span
        options.sweep = true
        dvr.tuned(newFeed = true)
        engine.sweep(lo * 1e6, hi * 1e6)
    }

    /** A nonzero space limit can delete older clips. Ask for confirmation before applying it. */
    private fun saveNumber() {
        val o = options
        if (o.editing == Option.BITRATE) {
            val bps = parseBitrateMbps(o.digits) ?: return message("Enter a valid bitrate in Mbps")
            if (!o.supports(DvrBitrate(DvrQuality.CUSTOM, bps), dvr.state.std))
                return message("Bitrate unavailable for this video format")
            settings.dvrBitrate = bps
            settings.dvrQuality = DvrQuality.CUSTOM
        } else if (o.editing == Option.KEEP) {
            val gb = o.digits.toIntOrNull()?.takeIf { it in Settings.DVR_LIMIT_GB }
                ?: return message("Enter 0 to ${Settings.DVR_LIMIT_GB.last} GB")
            if (gb > 0 && !o.confirming) {
                o.confirming = true
                row = 0
                until = 0
                return
            }
            settings.dvrKeepGb = gb
            dvr.keepAndCountClips()
        }
        o.edit(null)
        row = 0
        until = 0
    }

    private fun captureOverlay(): String {
        if (!settings.captureButton && !options.repeatCapture) return ""
        val state = dev.state
        return if (settings.captureButton || state.more) state.captureLabel() else ""
    }

    private fun capture() {
        val state = dev.state
        if (state.capturing) dev.stopCapture()
        else if (!ready || checkingUsb || status?.mode != RadioStatus.Mode.WATCH)
            return message("Tune a live channel before capturing IQ")
        else dev.startCapture(options.seconds.toDouble(), options.repeatCapture)
        update()
    }

    private fun selectTool(t: Tile, step: Int) {
        val o = options
        val s = settings
        when (t.action) {
            Option.DEVELOPER -> {
                if (checkingUsb) usbCheck.stop()
                o.developer = !o.developer
                row = Section.entries.size + 1
            }
            Option.USB_CHECK -> when {
                checkingUsb -> usbCheck.stop()
                !ready -> return message("Connect a receiver to check USB")
                scanning || dev.state.capturing || dvr.state is RecordState.Recording ->
                    return message("Finish scanning or recording first")
                usbCheck.state != UsbCheckState.Saving -> {
                    dvr.tuned(newFeed = true)
                    usbCheck.start()
                }
            }
            Option.LENGTH -> o.stepLength(step)
            Option.REPEAT ->
                if (dev.state.capturing) message("Finish this capture first")
                else o.repeatCapture = !o.repeatCapture
            Option.OVERLAY -> s.captureButton = !s.captureButton
            Option.CAPTURE -> if (dev.state.captureLabel() == t.value) capture()
            Option.LOGS -> dev.saveLogs()
            Option.FILES -> dev.anySaved { any ->
                if (active && !DevFolder.SHARED.open(this, made = any))
                    message("Developer files are in ${DevFolder.PATH}")
            }
            else -> return
        }
    }

    /** Act on the tile as shown. A point on the graph gives a frequency, so it needs the original [page] and [x]. */
    private fun select(t: Tile, step: Int, page: OptionsPage, x: Int? = null) {
        val o = options
        val s = settings
        val key = t.action
        until = 0
        if (checkingUsb && key !in listOf(Option.USB_CHECK, Option.TAB, Option.BACK, Option.DEVELOPER))
            return message("Stop the USB check first")
        when (key) {
            Option.DEVELOPER, Option.USB_CHECK, Option.LENGTH, Option.REPEAT,
            Option.OVERLAY, Option.CAPTURE, Option.LOGS, Option.FILES ->
                if (BuildConfig.QUEST_TOOLS) selectTool(t, step)
            Option.BACK -> openPage(null)
            Option.TAB -> openPage(Section.entries[t.index])
            Option.BAND, Option.SYSTEM -> o.browse(key, step)
            Option.SCAN -> {
                if (!ready) return message("Connect a receiver to scan")
                scan(showResults = true)
            }
            Option.RESULTS -> {
                val count = o.tuning.pilots.size
                if (count == 0) return message("No results yet. Run a scan first.")
                if (o.results && o.resultOffset + 12 < count) o.resultOffset += 12
                else { o.results = !o.results; o.resultOffset = 0 }
            }
            Option.CHANNEL -> {
                if (!o.selectChannel(t.index)) return
                tune()
                o.results = false
            }
            Option.RESULT -> {
                if (!o.tuning.selectResult(t.index)) return
                tune()
            }

            Option.PLAN, Option.SPAN -> {
                val was = o.plan.span
                o.stepPlan(key, step)
                if (o.plan.span != was) {
                    o.spectrum = null
                    if (o.sweep) startSweep()
                }
            }
            Option.SWEEP -> if (o.sweep) stopSweep() else startSweep()
            Option.GRAPH, Option.PEAK -> {
                if (!o.acceptsSpectrumTap(page)) return
                val spot = if (key == Option.PEAK) page.peaks[t.index] else {
                    if (x == null) return message("Point at a frequency or select a signal below the graph")
                    o.graphSpot(x, t, page)
                }
                if (!o.selectSpot(spot)) return message("This signal can be marked but cannot be watched")
                tune()
                openPage(null)
            }

            Option.ASPECT -> change(3, step)
            Option.SIZE -> change(4, step)
            Option.RATE -> change(5, step)
            Option.ROOM -> change(8, step)
            Option.HAND -> return message(o.switchHand())
            Option.HAND_DISCARD -> o.activation.cancel()
            Option.HAND_MODE -> o.activation.stepMode(step)
            Option.HAND_HEIGHT -> o.activation.stepHeight(step)
            Option.HAND_DELAY -> o.activation.stepDelay(step)
            Option.HAND_MARGIN -> o.activation.stepMargin(step)
            Option.HAND_PLANE -> o.activation.plane = !o.activation.plane
            Option.HAND_CALIBRATE -> with(o.activation) {
                when {
                    calibrating -> cancel()
                    suggestionCm != null -> applySuggestion()
                    else -> start(SystemClock.elapsedRealtime())
                }
            }
            Option.HAND_RESET -> o.activation.reset()
            Option.VSYNC -> change(9, step)
            Option.FRAME_PACING -> o.tuning.toggleFramePacing(engine)
            Option.FIT, Option.ZOOM -> {
                if (key == Option.FIT) s.fit = Math.floorMod(s.fit + step, 3)
                else s.scale = (((s.scale * 20).roundToInt() + step) / 20f)
                    .coerceIn(Settings.SCALE_MIN, Settings.SCALE_MAX)
                engine.setView(s.view)
            }
            Option.INFO -> { s.infoDetail = s.infoDetail.next(step); flightInfo.clear() }
            Option.BRIGHTNESS -> {
                // Twenty steps of 5% for the video, then Default (no dimming).
                val current = if (s.brightnessSet) (s.brightness * 20).roundToInt() else 21
                val value = Math.floorMod(current - 1 + step, 21) + 1
                s.brightnessSet = value <= 20
                s.brightness = value.coerceAtMost(20) / 20f
                setVideoBrightness(s.brightness)
            }

            Option.COMB, Option.SMOOTH, Option.HOLD, Option.LEVELS, Option.NOISE, Option.WEAK -> {
                when (key) {
                    Option.COMB -> s.comb = !s.comb
                    Option.SMOOTH -> s.smoothLines = !s.smoothLines
                    Option.HOLD -> s.holdFrames = Math.floorMod(s.holdFrames + step, 3)
                    Option.LEVELS -> s.autoLevels = !s.autoLevels
                    Option.NOISE -> s.noiseFilter = !s.noiseFilter
                    else -> s.weakSignal = !s.weakSignal
                }
                applyPicture()
            }
            Option.OSD -> { s.osd = !s.osd; engine.setOsd(s.osd) }
            Option.HIDE -> { s.hdzHide = !s.hdzHide; engine.setHdzHide(s.hdzHide) }
            Option.DIVERSITY -> change(6, step)

            Option.USB_MODE -> {
                s.usbMode = s.usbMode.next(step)
                link.usbModeChanged()
                message("USB mode applies on the next connection")
            }
            Option.SAMPLE, Option.OFFSET, Option.REPAIR, Option.GAIN, Option.DB -> {
                when (key) {
                    Option.SAMPLE -> s.sampleRate = s.sampleRate.next(step)
                    Option.OFFSET -> if (!o.toggleOffset(status)) return message(t.help)
                    Option.REPAIR -> s.blindSpotRepair = !s.blindSpotRepair
                    Option.GAIN -> s.gainAuto = !s.gainAuto
                    else -> {
                        s.gainAuto = false
                        s.gainDb = (s.gainDb + step).coerceIn(0f, Settings.GAIN_MAX)
                    }
                }
                if (ready) o.tuning.applySignal(engine) { dvr.tuned(newFeed = false) }
            }

            Option.RECORD -> controls(8)
            Option.AUTO -> s.autoRecord = !s.autoRecord
            Option.RECORD_OSD -> s.dvrOsd = !s.dvrOsd
            Option.MIC -> if (s.dvrMic) s.dvrMic = false else mic.turnOn()
            Option.QUALITY -> {
                val next = (1..DvrQuality.entries.size).map { s.dvrQuality.next(step * it) }
                    .firstOrNull { o.supports(DvrBitrate(it, s.dvrBitrate), dvr.state.std) }
                    ?: return message("No compatible encoder for this format")
                s.dvrQuality = next
            }
            Option.FOLDER -> {
                if (dvr.state is RecordState.Recording)
                    return message("Stop recording before opening the folder")
                if (!DvrFolder.shared.open(this, made = (o.clips?.count ?: 0) > 0))
                    message("Clips are in ${DvrFolder.PATH}. Connect a computer to browse them.")
            }
            Option.BITRATE, Option.KEEP -> { o.edit(key); row = 0 }
            Option.CANCEL -> { o.edit(null); row = 0 }
            Option.ACCEPT -> saveNumber()
            Option.ERASE -> o.digits = o.digits.dropLast(1)
            Option.DIGIT ->
                if (o.digits.length < 11 && (t.title != "." || '.' !in o.digits)) o.digits += t.title
        }
        update()
    }

    // ---------------------------------------------------------------------------------------- panel
    private fun channelLabel() = labels.channel(settings.channelMhz, settings.band, settings.hdzero)

    /** Publish the panel for [frame]. With the menu closed we can skip the settings pages and the preview. */
    private fun update() {
        val st = status
        val v = st?.video
        val now = SystemClock.elapsedRealtime()
        val panelNotice = when {
            now < until -> notice
            requestRoom && room == RoomView.RECOVERING -> "Passthrough interrupted. Waiting for the headset."
            else -> ""
        }
        val recording = when (val rec = dvr.state) {
            is RecordState.Recording -> labels.recording(now - rec.since, menu && options.section == Section.DVR)
            is RecordState.Saving -> "Saving clip"
            else -> ""
        }
        val action = when (link.state) {
            UsbLink.State.RUNNING -> "Scan"
            UsbLink.State.NO_ADAPTER -> when {
                !BuildConfig.QUEST_TOOLS -> "Retry"
                testing -> "Stop pattern"
                else -> "Test pattern"
            }
            UsbLink.State.DENIED, UsbLink.State.WAITING, UsbLink.State.FAILED -> "Retry"
            else -> ""
        }
        val handFlags = options.activation.flags(menu, options.section == Section.HAND_TRACKING)
        if (!menu) {
            val flight = flightInfo.update(now, if (ready) st else null)
            val previous = model
            val next = previous.fullscreen(
                size = size, rateIndex = rateIndex, recording = recording, room = room,
                requestRoom = requestRoom, wide = !fitted, flight = flight, leftHand = options.leftHand,
                notice = panelNotice, capture = if (BuildConfig.QUEST_TOOLS && ready) captureOverlay() else "",
                reconnecting = link.state == UsbLink.State.REOPENING || link.state == UsbLink.State.OPENING ||
                    link.state == UsbLink.State.SWITCHING,
                disconnected = !testing && link.state == UsbLink.State.NO_ADAPTER, action = action, handFlags = handFlags
            )
            if (next !== previous) model = next
            return
        }

        val showReceiverStatus = ready && !checkingUsb && !testing && !scanning && !options.sweep
        val needsUsb3 = showReceiverStatus &&
            hdZeroNeedsUsb3(settings.hdzero, settings.channelMhz, link.usb2, st?.mode)
        val warning = if (showReceiverStatus && settings.hdzero) st?.hdZeroWarning() else null
        val locked = showReceiverStatus && st?.mode == RadioStatus.Mode.WATCH && v?.locked == true
        val state = when {
            checkingUsb -> "USB CHECK"
            BuildConfig.QUEST_TOOLS && testing -> "TEST PATTERN"
            !ready -> when (link.state) {
                UsbLink.State.NO_ADAPTER -> "RECEIVER OFFLINE"
                UsbLink.State.DENIED -> "USB ACCESS DENIED"
                UsbLink.State.PERMISSION -> "ALLOW USB ACCESS"
                UsbLink.State.SWITCHING -> "SWITCHING TO USB 3"
                UsbLink.State.OPENING -> "CONNECTING"
                UsbLink.State.REOPENING -> "RECONNECTING"
                UsbLink.State.WAITING -> "RETRYING CONNECTION"
                else -> "CONNECTION FAILED"
            }
            scanning -> "SCANNING  ${st?.scanStep ?: 0} / ${st?.scanSteps ?: 0}"
            options.sweep -> "SWEEPING"
            needsUsb3 -> "HDZero needs USB 3"
            warning != null -> warning.title
            locked -> "LOCKED   ${v?.std}"
            else -> "NO SIGNAL"
        }

        val quick = listOf(
            options.bandName,
            channelLabel(),
            if (settings.hdzero) "HDZero" else "Analog",
            if (settings.aspect > 1.5f) "16:9" else "4:3",
            sizes[size],
            if (rateIndex == 0) "Default" else rateLabel(rates[rateIndex]),
            if (settings.diversity == Diversity.BEST) "Best" else "Combine",
            room.label(requestRoom)
        )
        if (BuildConfig.QUEST_TOOLS && options.developer) {
            options.dev = dev.state
            options.usb = usbCheck.state
        }
        val stats = if (options.section == Section.SIGNAL && !options.developer && st != null) {
            val delay = if (locked) try {
                PictureDelay.parse(engine.latency())
            } catch (_: org.json.JSONException) {
                null
            } else null
            val figures = statusWords.figures(st, delay)
            warning?.signalFigures(figures) ?: figures
        } else link.message.ifEmpty { link.cause }
        val storage = if (options.section == Section.DVR) {
            DvrFolder.PATH + (options.clips?.let { "    /    " + it.summary(resources) } ?: "") +
                (options.free?.let { "    /    " + sizeWords(resources, it) + " free" } ?: "")
        } else ""

        val page = options.page(st, now, quick, recording, stats, storage)
        if (page != null && row !in page.tiles.indices) row = 0
        model = PanelState(
            menu, row, size, rateIndex, quick, state, locked, recording,
            when {
                now < until -> notice
                !ready && link.state == UsbLink.State.NO_ADAPTER -> "Connect an RTL8812BU receiver via USB-C"
                !ready -> link.message
                needsUsb3 && settings.usbMode != UsbMode.USB3 -> "Choose USB 3 in Signal and reconnect."
                needsUsb3 -> "Reconnect with a USB 3 cable or adapter."
                warning != null -> warning.advice
                else -> receiverLine(link.usb2, if (showReceiverStatus) st else null)
            },
            st?.snrDb?.let { "${it.roundToInt()} dB" } ?: "—",
            if (locked) "${v?.fps?.roundToInt()} fps" else "—",
            action,
            room, requestRoom, settings.vsync, !fitted, page, "",
            panelNotice, leftHand = options.leftHand, checkingUsb = checkingUsb, handFlags = handFlags
        )
    }
}
