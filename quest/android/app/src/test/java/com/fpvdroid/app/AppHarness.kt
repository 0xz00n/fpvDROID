package com.fpvdroid.app

import android.app.Application
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbConfiguration
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import org.junit.After
import org.junit.Assert.fail
import org.junit.Before
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowUsbManager
import java.time.Duration
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.ExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

/** The app's text [id] (strings.xml), with [args] filled in: what the app shows, in the tests' language. */
internal fun str(id: Int): String = RuntimeEnvironment.getApplication().getString(id)
internal fun str(id: Int, vararg args: Any): String = RuntimeEnvironment.getApplication().getString(id, *args)

/**
 * Robolectric's UsbManager shadow, plus a record of permission requests (4.17 has no shadow for
 * requestPermission: the real one would call a null system service). The request's PendingIntent is kept so a
 * test can answer it the way the system does.
 */
@Implements(UsbManager::class)
class RecordingUsbManager : ShadowUsbManager() {
    @Implementation
    protected fun requestPermission(device: UsbDevice, pi: PendingIntent) {
        requests += device to pi
    }

    companion object {
        val requests = CopyOnWriteArrayList<Pair<UsbDevice, PendingIntent>>()
    }
}

/** Real shared components with simulated USB, radio and media storage. No activity or JNI. */
abstract class AppHarness {
    val fake = FakeEngine()
    val folder = FakeDevFolder()
    val app: Application get() = RuntimeEnvironment.getApplication()
    val usb: UsbManager get() = app.getSystemService(Context.USB_SERVICE) as UsbManager
    val usbShadow: RecordingUsbManager get() = Shadow.extract(usb)
    val looper get() = shadowOf(Looper.getMainLooper())

    lateinit var link: UsbLink
        private set
    protected lateinit var settings: Settings
    internal lateinit var tuning: QuestTuning
    internal lateinit var dvr: DvrControl
    protected var counted: DvrClips? = null
    protected var freeBytes: Long? = null
    protected var removed: Pair<DvrClips, Int>? = null
    internal lateinit var dev: DevTools
    internal lateinit var checkUsb: UsbCheck
    private val ui = Handler(Looper.getMainLooper())

    @Before
    fun harnessUp() {
        DevFolder.standIn = folder
        app.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().clear().commit()
        ShadowUsbManager.reset()
        RecordingUsbManager.requests.clear()
    }

    @After
    fun harnessDown() {
        fake.release()
        folder.slow?.countDown()
        folder.slowToCreate?.countDown()
        try {
            if (::link.isInitialized) shutDown()
            drainUsbWorker(5000)
            drainPhoneState()
        } finally {
            DevFolder.standIn = null
        }
    }

    fun launch(holdOpen: Boolean = false) {
        fake.hold()
        settings = Settings(app)
        tuning = QuestTuning(settings)
        fake.setOsd(settings.osd)
        val log = app.receiverLog
        link = UsbLink(app, fake, object : UsbLink.Events {
            override fun onLinkChanged() {
                if (link.state != UsbLink.State.RUNNING) {
                    tuning.cancelScan()
                    checkUsb.linkChanged()
                }
            }
            override fun onRadioUp() = radioUp()
        }, settings = settings)
        dvr = DvrControl(fake, fake, settings, ui, {}, {}, {},
            { clips, free -> counted = clips; freeBytes = free },
            { gone, limit -> removed = gone to limit })
        dev = DevTools(app, fake, settings, ui, log) {
            if (link.usb2) UsbLink.USB2_MSPS else settings.sampleRate.msps
        }
        checkUsb = UsbCheck(app, fake, settings, PhoneState(app, log = {}), { link }, ui, log) {
            if (link.state == UsbLink.State.RUNNING) radioUp()
        }
        link.start()
        resumePolling()
        if (holdOpen) looper.idle() else {
            fake.release()
            settle()
        }
    }

    protected fun radioUp() {
        if (checkUsb.running) return checkUsb.radioUp()
        tuning.applySignal(fake)
        if (settings.channelMhz > 0) tune() else scan()
    }

    protected fun scan() {
        check(tuning.beginScan(dvr.state))
        dvr.tuned(newFeed = true)
        fake.scan(settings.channelMhz * 1e6, settings.hdzero)
    }

    protected fun tune() {
        fake.setView(settings.view)
        tuning.tune(fake, force = true) { dvr.tuned(newFeed = true) }
    }

    protected fun pickRate(rate: SampleRate) {
        settings.sampleRate = rate
        tuning.applySignal(fake) { dvr.tuned(newFeed = false) }
    }

    protected fun toggleRecording() = dvr.toggle(fake.mode == "watch")

    // Model the 250 ms status tick. Tests control inventory reads separately
    // to distinguish broadcasts, missing devices and stale permission replies.
    protected var status: RadioStatus? = null
        private set

    private val poll = object : Runnable {
        override fun run() {
            val current = if (link.state == UsbLink.State.RUNNING) try {
                RadioStatus.parse(fake.status())
            } catch (_: org.json.JSONException) { null } else null
            if (current != null) {
                if (checkUsb.running) checkUsb.note(current)
                link.check(current)
            }
            status = current.takeIf { link.state == UsbLink.State.RUNNING }
            dev.poll()
            if (checkUsb.running) {
                checkUsb.poll()
            } else {
                val watching = status?.mode == RadioStatus.Mode.WATCH
                status?.let { tuning.finishScan(it) }
                val video = status?.video
                video?.wide?.let {
                    if (settings.hdzWide != it) {
                        settings.hdzWide = it
                        fake.setView(settings.view)
                    }
                }
                dvr.update(video, watching)
            }
            ui.postDelayed(this, 250)
        }
    }

    protected fun pausePolling() = ui.removeCallbacks(poll)
    protected fun resumePolling() { ui.postDelayed(poll, 250) }

    protected fun shutDown() {
        pausePolling()
        link.stop()
        checkUsb.close()
        dev.close()
        dvr.close()
    }

    fun saveChannel(mhz: Int, band: Char) {
        val s = Settings(app)
        s.channelMhz = mhz
        s.band = band
    }

    fun savedSettings() = Settings(app)

    // ------------------------------------------------------------------------------------------ time
    /** One worker serves every UsbLink, including any left over from an earlier launch. */
    private val usbWorker by lazy {
        UsbLink::class.java.getDeclaredField("worker").apply { isAccessible = true }.get(null) as ExecutorService
    }

    private fun drainUsbWorker(timeoutMs: Long) {
        if (!::link.isInitialized) return
        try {
            usbWorker.submit {}.get(timeoutMs, TimeUnit.MILLISECONDS)
        } catch (e: TimeoutException) {
            fail("UsbLink's worker is still busy after $timeoutMs ms (a held FakeEngine.open?). " +
                "state=${link.state}, calls=${fake.radioCalls()}")
        }
    }

    /** Run the worker and the main looper until neither has anything to do at the current (fake) time. */
    fun settle(timeoutMs: Long = 5000) {
        val end = System.nanoTime() + timeoutMs * 1_000_000
        while (true) {
            drainUsbWorker(timeoutMs)
            if (looper.isIdle) return
            looper.idle()
            if (System.nanoTime() > end) fail("settle: still busy after $timeoutMs ms; calls=${fake.radioCalls()}")
        }
    }

    /** Poll [cond], idling the looper each time; fail with [what] after [timeoutMs] of real time. */
    fun waitUntil(what: String, timeoutMs: Long = 5000, cond: () -> Boolean) {
        val end = System.nanoTime() + timeoutMs * 1_000_000
        while (true) {
            looper.idle()
            if (cond()) return
            if (System.nanoTime() > end)
                fail("Timed out after $timeoutMs ms waiting for: $what. state=${runCatching { link.state }.getOrNull()}, " +
                    "calls=${fake.radioCalls()}")
            Thread.sleep(1)
        }
    }

    /**
     * Let [ms] of fake time pass, in small steps, settling the worker after each (so a retry's open completes when
     * due). Runs to an absolute time: settling can itself move the clock on by a few ms (Robolectric's frame
     * callbacks), so counting steps would come up short.
     */
    fun advance(ms: Long, step: Long = 50) {
        val target = SystemClock.uptimeMillis() + ms
        while (true) {
            val left = target - SystemClock.uptimeMillis()
            if (left <= 0) return
            looper.idleFor(Duration.ofMillis(minOf(step, left)))
            settle()
        }
    }

    /** Advance until [cond] holds, at most [maxMs] of fake time; returns how long it took. */
    fun advanceUntil(what: String, maxMs: Long, step: Long = 50, cond: () -> Boolean): Long {
        val t0 = SystemClock.elapsedRealtime()
        while (!cond()) {
            if (SystemClock.elapsedRealtime() - t0 > maxMs)
                fail("Not within $maxMs ms: $what. state=${link.state} '${link.message}', calls=${fake.radioCalls()}")
            looper.idleFor(Duration.ofMillis(step))
            settle()
        }
        return SystemClock.elapsedRealtime() - t0
    }

    // ------------------------------------------------------------------------------------------ USB
    private var nextAddress = 2

    /** An adapter the app knows: TP-Link Archer T4U v3 (2357:0115), at a new bus address each time. */
    fun adapter(vid: Int = 0x2357, pid: Int = 0x0115): UsbDevice = newUsbDevice("/dev/bus/usb/001/%03d".format(nextAddress++), vid, pid)

    /** Put [d] on the bus; [broadcast]: and tell the app (ACTION_USB_DEVICE_ATTACHED). */
    fun plug(d: UsbDevice, permission: Boolean = true, broadcast: Boolean = true) {
        usbShadow.addOrUpdateUsbDevice(d, permission)
        if (broadcast) {
            app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_ATTACHED).putExtra(UsbManager.EXTRA_DEVICE, d))
            settle()
        }
    }

    fun unplug(d: UsbDevice, broadcast: Boolean = true) {
        usbShadow.removeUsbDevice(d)
        if (broadcast) {
            app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_DETACHED).putExtra(UsbManager.EXTRA_DEVICE, d))
            looper.idle()
        }
    }

    val permissionRequests get() = RecordingUsbManager.requests.toList()

    /** Answer the last permission request as the system does: grant (or not), then fire the app's PendingIntent. */
    fun answerPermission(granted: Boolean) {
        val (d, pi) = permissionRequests.lastOrNull() ?: run { fail("no permission request was made"); return }
        if (granted) usbShadow.addOrUpdateUsbDevice(d, true)
        pi.send(app, 0, Intent().putExtra(UsbManager.EXTRA_DEVICE, d).putExtra(UsbManager.EXTRA_PERMISSION_GRANTED, granted))
        looper.idle()
        settle()
    }

    companion object {
        const val PHONE = "w914dp-h411dp-land-420dpi"

        /** UsbDevice's constructor is hidden; its (hidden) Builder is the way the system makes one. */
        fun newUsbDevice(name: String, vid: Int, pid: Int): UsbDevice {
            val builder = Class.forName("android.hardware.usb.UsbDevice\$Builder")
            val b = builder.getConstructor(
                String::class.java, Int::class.java, Int::class.java, Int::class.java, Int::class.java, Int::class.java,
                String::class.java, String::class.java, String::class.java, Array<UsbConfiguration>::class.java,
                String::class.java, Boolean::class.java, Boolean::class.java, Boolean::class.java, Boolean::class.java,
                Boolean::class.java,
            ).newInstance(name, vid, pid, 0, 0, 0, "TP-Link", "802.11ac NIC", "2.10", arrayOf<UsbConfiguration>(),
                "123456", false, false, false, false, false)
            val reader = Class.forName("android.hardware.usb.IUsbSerialReader")
            val proxy = java.lang.reflect.Proxy.newProxyInstance(reader.classLoader, arrayOf(reader)) { _, m, _ ->
                if (m.returnType == String::class.java) "123456" else null
            }
            return builder.getMethod("build", reader).invoke(b, proxy) as UsbDevice
        }
    }
}
